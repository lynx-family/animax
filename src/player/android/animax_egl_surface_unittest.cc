// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/player/android/animax_egl_surface.h"

#include <chrono>
#include <future>

#include "base/include/platform/android/jni_utils.h"
#include "base/include/platform/android/scoped_java_ref.h"
#include "gtest/gtest.h"
#include "src/base/gl/android/egl_util.h"
#include "src/base/gl/gl_util.h"
#include "src/base/thread/gpu_thread_handler.h"
#include "src/base/thread/thread_assert.h"
#include "src/player/android/android_native_window.h"
#include "src/player/animax_player_context.h"
#include "src/player/animax_renderer.h"
#include "src/render/real_context.h"
#include "src/render/surface_gl.h"
#include "src/resource/asset/image_asset.h"
using namespace lynx::animax;

namespace {

template <typename Test>
void RunOnWorker(GPUThreadHolder& worker, Test test) {
  auto done = std::make_shared<std::promise<void>>();
  auto result = done->get_future();
  worker.PostTask([done, test] {
    test();
    done->set_value();
  });
  ASSERT_EQ(result.wait_for(std::chrono::seconds(10)),
            std::future_status::ready);
}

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

TEST_F(AnimaXEGLSurfaceTest, OnlyLastRendererReleasesExtraWorker) {
  GPUThreadHolder primary(0);
  GPUThreadHolder extra;
  RunOnWorker(primary, [] {
    std::weak_ptr<AnimaXPlaybackEventHandler> handler;
    AnimaXRenderer renderer(handler);
    ASSERT_TRUE(AnimaXEGLContext::Instance().MakeCurrent());
    renderer.Init(std::make_shared<AnimaXPlayerContext>());
    renderer.Destroy();
    EXPECT_TRUE(IsEGLContextCurrent());
  });
  RunOnWorker(extra, [] {
    std::weak_ptr<AnimaXPlaybackEventHandler> handler;
    AnimaXRenderer first(handler), second(handler);
    auto context = std::make_shared<AnimaXPlayerContext>();
    ASSERT_TRUE(AnimaXEGLContext::Instance().MakeCurrent());
    std::weak_ptr<skity::GPUContext> skity_context = GetGPUContext();
    ASSERT_FALSE(skity_context.expired());
    first.Init(context);
    first.Init(context);
    second.Init(context);
    first.Destroy();
    first.Destroy();
    EXPECT_TRUE(IsEGLContextCurrent());
    EXPECT_FALSE(skity_context.expired());
    second.Destroy();
    EXPECT_TRUE(skity_context.expired());
    EXPECT_EQ(EGL_NO_CONTEXT, eglGetCurrentContext());
    EXPECT_FALSE(MakeExistingEGLContextCurrent());

    AnimaXRenderer next(handler);
    ASSERT_TRUE(AnimaXEGLContext::Instance().MakeCurrent());
    next.Init(context);
    EXPECT_NE(GetGPUContext(), nullptr);
    next.Destroy();
    EXPECT_FALSE(MakeExistingEGLContextCurrent());
  });
}

TEST_F(AnimaXEGLSurfaceTest, CachedImageDefersReleaseUntilNextIdle) {
  GPUThreadHolder primary(0);
  GPUThreadHolder extra;
  auto asset = std::make_shared<ImageAsset>(ImageAssetModel{});
  RunOnWorker(extra, [asset] {
    std::weak_ptr<AnimaXPlaybackEventHandler> handler;
    AnimaXRenderer first(handler);
    ASSERT_TRUE(AnimaXEGLContext::Instance().MakeCurrent());
    const auto egl = eglGetCurrentContext();
    ASSERT_NE(GetGPUContext(), nullptr);
    RealContext context(GetGPUContext().get());
    static constexpr uint32_t pixel = 0xffffffff;
    asset->SetBitmap(Bitmap::MakeRGBA(
        1, 1, &pixel, [](const void*) {}, nullptr));
    first.Init(std::make_shared<AnimaXPlayerContext>());
    EXPECT_TRUE(asset->GetImage(&context));
    first.Destroy();
    ASSERT_TRUE(MakeExistingEGLContextCurrent());
    EXPECT_EQ(egl, eglGetCurrentContext());
  });

  // Releasing the cached image off the worker must not tear down its context.
  asset->ResetModel({});
  RunOnWorker(extra, [] {
    EXPECT_TRUE(IsEGLContextCurrent());
    std::weak_ptr<AnimaXPlaybackEventHandler> handler;
    AnimaXRenderer second(handler);
    second.Init(std::make_shared<AnimaXPlayerContext>());
    second.Destroy();
    EXPECT_FALSE(MakeExistingEGLContextCurrent());
  });
}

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
