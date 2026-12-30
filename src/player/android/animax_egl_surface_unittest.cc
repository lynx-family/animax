// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/player/android/animax_egl_surface.h"

#include "base/include/platform/android/jni_utils.h"
#include "base/include/platform/android/scoped_java_ref.h"
#include "gtest/gtest.h"
#include "src/base/gl/android/egl_util.h"
#include "src/base/thread/thread_assert.h"
#include "src/player/android/android_native_window.h"
#include "src/player/android/animax_surface_android.h"
#include "src/player/android/animax_surface_drawable_android.h"
using namespace lynx::animax;

namespace {

void CheckAnimaXEGLSurfaceInvalid(AnimaXEGLSurface& surface) {
  EXPECT_FALSE(surface.Valid());
  EXPECT_FALSE(surface);
  EXPECT_EQ(0, surface.Framebuffer());
  // These operations should be noop.
  surface.MakeCurrent();
  EXPECT_FALSE(surface.EnsureCurrent());
  surface.Flush();
  surface.Destroy();
  EXPECT_FALSE(surface.Valid());
  EXPECT_FALSE(surface);
}

// A window whose buffers go to a SurfaceTexture that is never consumed.
class TestWindow {
 public:
  TestWindow() {
    JNIEnv* env = lynx::base::android::AttachCurrentThread();
    LocalRef<jclass> texture_class{
        env, env->FindClass("android/graphics/SurfaceTexture")};
    surface_texture_ = LocalRef<jobject>{
        env, env->NewObject(
                 texture_class.Get(),
                 env->GetMethodID(texture_class.Get(), "<init>", "(I)V"), 0)};
    LocalRef<jclass> surface_class{env, env->FindClass("android/view/Surface")};
    surface_ = LocalRef<jobject>{
        env,
        env->NewObject(surface_class.Get(),
                       env->GetMethodID(surface_class.Get(), "<init>",
                                        "(Landroid/graphics/SurfaceTexture;)V"),
                       surface_texture_.Get())};
    window_ = AndroidNativeWindow{surface_.Get(), 8, 8};
  }

  ANativeWindow* Get() { return window_; }

 private:
  template <typename T>
  using LocalRef = lynx::base::android::ScopedLocalJavaRef<T>;

  LocalRef<jobject> surface_texture_;
  LocalRef<jobject> surface_;
  AndroidNativeWindow window_;
};

class AnimaXEGLSurfaceTest : public ::testing::Test {
 protected:
  void SetUp() override {
    previous_thread_type_ = ThreadAssert::GetCurrent();
    ThreadAssert::Init(ThreadAssert::Type::kGPU);
    ASSERT_TRUE(AnimaXEGLContext::Instance().MakeCurrent());
  }

  void TearDown() override {
    AnimaXEGLContext::Instance().ReleaseCurrent();
    ThreadAssert::Init(previous_thread_type_);
  }

 private:
  ThreadAssert::Type previous_thread_type_ = ThreadAssert::Type::kUnknown;
};

}  // namespace

TEST_F(AnimaXEGLSurfaceTest, DefaultConstructor) {
  auto surface = AnimaXEGLSurface{};
  CheckAnimaXEGLSurfaceInvalid(surface);
}

TEST_F(AnimaXEGLSurfaceTest, MoveOperations) {
  auto surface1 = AnimaXEGLSurface{};
  auto surface2 = AnimaXEGLSurface{};
  surface1 = std::move(surface2);
  auto surface3 = std::move(surface1);
  CheckAnimaXEGLSurfaceInvalid(surface1);
  CheckAnimaXEGLSurfaceInvalid(surface2);
  CheckAnimaXEGLSurfaceInvalid(surface3);
}

TEST_F(AnimaXEGLSurfaceTest, EnsureCurrentSkipsMakeCurrentUntilSwapFails) {
  TestWindow window;
  AnimaXEGLSurface surface{window.Get(), GetEGLConfigRGBA8()};
  ASSERT_TRUE(surface.Valid());
  ASSERT_TRUE(surface.EnsureCurrent());
  const EGLSurface egl_surface = eglGetCurrentSurface(EGL_DRAW);
  ASSERT_NE(egl_surface, EGL_NO_SURFACE);
  surface.Flush();

  // A destroyed surface stays current on this thread, but eglMakeCurrent no
  // longer accepts it. EnsureCurrent() can only succeed without calling it.
  ASSERT_TRUE(eglDestroySurface(GetEGLDefaultDisplay(), egl_surface));
  EXPECT_FALSE(surface.MakeCurrent());
  EXPECT_TRUE(surface.EnsureCurrent());

  // The failed swap brings the full check back.
  surface.Flush();
  EXPECT_FALSE(surface.EnsureCurrent());
}

TEST_F(AnimaXEGLSurfaceTest, EnsureCurrentSwitchesBetweenSurfaces) {
  TestWindow window1;
  TestWindow window2;
  AnimaXEGLSurface surface1{window1.Get(), GetEGLConfigRGBA8()};
  AnimaXEGLSurface surface2{window2.Get(), GetEGLConfigRGBA8()};

  ASSERT_TRUE(surface1.EnsureCurrent());
  const EGLSurface egl_surface1 = eglGetCurrentSurface(EGL_DRAW);
  ASSERT_TRUE(surface2.EnsureCurrent());
  EXPECT_NE(eglGetCurrentSurface(EGL_DRAW), egl_surface1);
  ASSERT_TRUE(surface1.EnsureCurrent());
  EXPECT_EQ(eglGetCurrentSurface(EGL_DRAW), egl_surface1);
  EXPECT_EQ(eglGetCurrentSurface(EGL_READ), egl_surface1);
}

TEST_F(AnimaXEGLSurfaceTest,
       MakeReturnsInvalidSurfaceWhenSurfaceTextureAbandoned) {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  lynx::base::android::ScopedLocalJavaRef<jclass> texture_class{
      env, env->FindClass("android/graphics/SurfaceTexture")};
  lynx::base::android::ScopedLocalJavaRef<jobject> texture{
      env, env->NewObject(
               texture_class.Get(),
               env->GetMethodID(texture_class.Get(), "<init>", "(I)V"), 0)};
  lynx::base::android::ScopedLocalJavaRef<jclass> surface_class{
      env, env->FindClass("android/view/Surface")};
  lynx::base::android::ScopedLocalJavaRef<jobject> surface{
      env,
      env->NewObject(surface_class.Get(),
                     env->GetMethodID(surface_class.Get(), "<init>",
                                      "(Landroid/graphics/SurfaceTexture;)V"),
                     texture.Get())};
  lynx::base::android::ScopedLocalJavaRef<jclass> drawable_class{
      env, env->FindClass("com/lynx/animax/drawable/AnimaXSurfaceDrawable")};
  jmethodID create_from_surface =
      env->GetStaticMethodID(drawable_class.Get(), "createFromSurface",
                             "(Landroid/view/Surface;II)Lcom/lynx/animax/"
                             "drawable/AnimaXSurfaceDrawable;");
  lynx::base::android::ScopedLocalJavaRef<jobject> drawable{
      env, env->CallStaticObjectMethod(
               drawable_class.Get(), create_from_surface, surface.Get(), 8, 8)};

  // Abandon the BufferQueue before EGL surface creation while Surface still
  // produces a non-null ANativeWindow.
  env->CallVoidMethod(texture.Get(),
                      env->GetMethodID(texture_class.Get(), "release", "()V"));

  auto animax_surface = AnimaXSurfaceAndroid::Make(
      AnimaXSurfaceDrawableAndroid{env, drawable.Get()}, true);
  ASSERT_NE(animax_surface, nullptr);
  EXPECT_FALSE(animax_surface->Valid());
  EXPECT_EQ(animax_surface->Canvas(), nullptr);
  jmethodID get_backend_name = env->GetMethodID(
      drawable_class.Get(), "getActualBackendName", "()Ljava/lang/String;");
  lynx::base::android::ScopedLocalJavaRef<jstring> backend_name{
      env, static_cast<jstring>(
               env->CallObjectMethod(drawable.Get(), get_backend_name))};
  EXPECT_EQ(lynx::base::android::JNIConvertHelper::ConvertToString(
                env, backend_name.Get()),
            "unknown");

  env->CallVoidMethod(surface.Get(),
                      env->GetMethodID(surface_class.Get(), "release", "()V"));
}
