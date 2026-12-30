// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/resource/resource_loader/android/resource_loader_android.h"

#include <android/bitmap.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <mutex>

#include "base/include/platform/android/jni_convert_helper.h"
#include "base/include/platform/android/jni_utils.h"
#include "include/resource/bitmap.h"
#include "platform/android/animax_android/src/main/jni/gen/AnimaXResourceLoader_jni.h"
#include "platform/android/animax_android/src/main/jni/gen/AnimaXResourceLoader_register_jni.h"
#include "src/base/log/log.h"
#include "src/base/thread/task_runner.h"
#include "src/base/thread/thread_assert.h"
#include "src/base/util/expired_cache.h"
#include "src/resource/resource_loader/android/transform_loaders_util.h"

static std::string ReadCacheDirectory(JNIEnv* env) {
  if (!env) return {};
  auto directory = Java_AnimaXResourceLoader_getCacheDirectory(env);
  return directory.IsNull()
             ? std::string{}
             : lynx::base::android::JNIConvertHelper::ConvertToString(
                   env, directory.Get());
}

static bool LoadExpirationDays(JNIEnv* env) {
  using lynx::base::android::JNIConvertHelper;
  auto key = JNIConvertHelper::ConvertToJNIStringUTF(
      env, "ANIMAX_CACHE_EXPIRATION_DAYS");
  if (key.IsNull()) return false;
  auto value = Java_AnimaXResourceLoader_getSettingValue(env, key.Get());
  if (value.IsNull()) return false;
  auto days = JNIConvertHelper::ConvertToString(env, value.Get());
  // Only a missing setting may fall back to the default retention.
  return lynx::animax::expired_cache::SetExpirationDays(days, days.empty());
}

static std::mutex& CachePackageMutex() {
  static std::mutex mutex;
  return mutex;
}

static jboolean RenewCachePackage(JNIEnv* env, jclass, jstring path,
                                  jboolean allow_missing) {
  auto dir = lynx::base::android::JNIConvertHelper::ConvertToString(env, path);
  std::lock_guard<std::mutex> guard(CachePackageMutex());
  int fd = open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) return allow_missing && errno == ENOENT;
  const timespec times[] = {{0, UTIME_OMIT}, {0, UTIME_NOW}};
  bool renewed = utimensat(fd, ".", times, 0) == 0;  // cspell:ignore utimensat
  close(fd);
  return renewed;
}

static lynx::animax::expired_cache::Request AndroidCacheRequest(bool manual) {
  return {[manual]() -> std::string {
            auto* worker = lynx::base::android::AttachCurrentThread();
            if (!worker || !Java_AnimaXResourceLoader_isCacheCleanupEnabled(
                               worker, manual))
              return {};
            // Sweep opens the SDK child relative to its parent without
            // following links.
            auto path = ReadCacheDirectory(worker);
            const auto slash = path.rfind('/');
            if (slash == std::string::npos ||
                path.compare(slash, std::string::npos, "/animax") != 0)
              return {};
            if (!LoadExpirationDays(worker)) return {};
            return path.substr(0, slash);
          },
          [](const std::function<void()>& mutation, bool try_only) {
            std::unique_lock<std::mutex> guard(CachePackageMutex(),
                                               std::defer_lock);
            if (try_only) {
              if (!guard.try_lock()) return;
            } else {
              guard.lock();
            }
            mutation();
          }};
}

static void OnAppStateChanged(JNIEnv*, jclass, jboolean background,
                              jboolean enabled) {
  if (background) {
    lynx::animax::expired_cache::OnAppBackground(enabled,
                                                 AndroidCacheRequest(false));
  } else {
    lynx::animax::expired_cache::OnAppForeground();
  }
}

static jboolean RequestManualSweep(JNIEnv*, jclass) {
  return lynx::animax::expired_cache::ScheduleManual(AndroidCacheRequest(true));
}

namespace animax {
namespace jni {
bool RegisterJNIForAnimaXResourceLoader(JNIEnv* env) {
  lynx::animax::expired_cache::CacheStartMillis();
  return RegisterNativesImpl(env);
}
}  // namespace jni
}  // namespace animax

namespace lynx {
namespace animax {

std::string GetCacheDirectory() {
  return ReadCacheDirectory(base::android::AttachCurrentThread());
}

std::optional<std::string> CreateTemporaryResourceFile(bool zip) {
  JNIEnv* env = base::android::AttachCurrentThread();
  auto file = Java_AnimaXResourceLoader_createTemporaryResourceFile(env, zip);
  if (file.IsNull()) {
    return std::nullopt;
  }
  return base::android::JNIConvertHelper::ConvertToString(env, file.Get());
}

std::unique_ptr<lynx::animax::Bitmap> JavaBitmapToBitmap(JNIEnv* env,
                                                         jobject java_bitmap) {
  if (!java_bitmap) {
    return nullptr;
  }
  AndroidBitmapInfo info;
  void* java_bitmap_data = nullptr;
  AndroidBitmap_getInfo(env, java_bitmap, &info);
  bool valid_format = info.format == ANDROID_BITMAP_FORMAT_RGBA_8888 ||
                      info.format == ANDROID_BITMAP_FORMAT_RGB_565;
  // Bitmap rows are tightly packed (BytesPerRow is width * bytes per pixel), so
  // any row padding in the Android bitmap is dropped when copying.
  const size_t row_bytes =
      static_cast<size_t>(info.width) *
      (info.format == ANDROID_BITMAP_FORMAT_RGBA_8888 ? 4 : 2);
  if (!valid_format || info.height == 0 || info.width == 0 ||
      info.stride < row_bytes) {
    ANIMAX_LOGE(
        "Failed to convert Android Bitmap to animax::Bitmap. The issue could "
        "be due to invalid dimensions or the bitmap not being in the RGBA8888 "
        "or RGB565"
        "format.");
    return nullptr;
  }
  const size_t bitmap_byte_size = row_bytes * info.height;
  AndroidBitmap_lockPixels(env, java_bitmap, &java_bitmap_data);
  // A call to AndroidBitmap_lockPixels must be balanced by a call to
  // AndroidBitmap_unlockPixels We use a unique_ptr to ensure that the call to
  // AndroidBitmap_unlockPixels is made
  auto android_bitmap_lock_release_deleter = [env](jobject java_bitmap) {
    AndroidBitmap_unlockPixels(env, java_bitmap);
  };
  auto android_bitmap_lock_guard =
      std::unique_ptr<std::remove_pointer_t<jobject>,
                      decltype(android_bitmap_lock_release_deleter)>{
          java_bitmap, android_bitmap_lock_release_deleter};
  if (java_bitmap_data == nullptr) {
    ANIMAX_LOGE("Failed to lock bitmap pixels");
    return nullptr;
  }
  void* bitmap_data = std::malloc(bitmap_byte_size);
  if (bitmap_data == nullptr) {
    ANIMAX_LOGE("Failed to malloc bitmap data");
    return nullptr;
  }
  // java_bitmap_data != nullptr && bitmap_data != nullptr && bitmap_byte_size
  // != 0
  if (info.stride == row_bytes) {
    memcpy(bitmap_data, java_bitmap_data, bitmap_byte_size);
  } else {
    auto* dst = static_cast<uint8_t*>(bitmap_data);
    const auto* src = static_cast<const uint8_t*>(java_bitmap_data);
    for (uint32_t row = 0; row < info.height; ++row) {
      memcpy(dst + row * row_bytes,
             src + static_cast<size_t>(row) * info.stride, row_bytes);
    }
  }
  BitmapFormat format = info.format == ANDROID_BITMAP_FORMAT_RGBA_8888
                            ? BitmapFormat::kRGBA
                            : BitmapFormat::kRGB565;
  auto bitmap = lynx::animax::Bitmap::Make(
      info.width, info.height, bitmap_data,
      [](const void* bitmap_data) {
        std::free(const_cast<void*>(bitmap_data));
      },
      bitmap_data, format);
  return bitmap;
}

bool SaveByteArrayIntoFile(const std::string& dst_file_path, jbyteArray data) {
  if (data == nullptr) {
    return false;
  }
  JNIEnv* env = base::android::AttachCurrentThread();
  auto res = Java_AnimaXResourceLoader_saveByteArrayIntoFile(
      env,
      base::android::JNIConvertHelper::ConvertToJNIStringUTF(env, dst_file_path)
          .Get(),
      data);
  return res == JNI_TRUE;
}

lynx::base::android::ScopedLocalJavaRef<jbyteArray> ReadFile(
    jstring file_path) {
  JNIEnv* env = base::android::AttachCurrentThread();
  return Java_AnimaXResourceLoader_readFile(env, file_path);
}

}  // namespace animax
}  // namespace lynx
