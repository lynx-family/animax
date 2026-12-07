// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/resource/resource_loader/android/transform_loaders_util.h"

#include <cstdlib>

#include "src/base/log/log.h"

namespace lynx {
namespace animax {
std::unique_ptr<lynx::animax::RawData> JavaByteArrayToRawData(JNIEnv* env,
                                                              jbyteArray data) {
  if (!data) {
    return nullptr;
  }
  const jsize length = env->GetArrayLength(data);
  if (length <= 0) {
    return lynx::animax::RawData::MakeRawData(nullptr, 0, nullptr, nullptr);
  }
  // A large contiguous buffer may be unavailable in a 32-bit process, so report
  // the failure to the caller instead of throwing std::bad_alloc.
  void* bytes = std::malloc(static_cast<size_t>(length));
  if (bytes == nullptr) {
    ANIMAX_LOGE("Failed to allocate " << length << " bytes for raw data.");
    return nullptr;
  }
  env->GetByteArrayRegion(data, 0, length, static_cast<jbyte*>(bytes));
  return lynx::animax::RawData::MakeRawData(
      bytes, static_cast<size_t>(length),
      [](const void* ptr) { std::free(const_cast<void*>(ptr)); }, bytes);
}
}  // namespace animax
}  // namespace lynx
