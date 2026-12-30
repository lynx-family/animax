// Copyright 2024 The Lynx Authors
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/player/android/animax_surface_android.h"

#include <cstring>

#include "base/include/platform/android/jni_utils.h"
#include "src/base/gl/android/egl_util.h"
#include "src/base/log/log.h"
#include "src/base/monitor/trace_event.h"
#include "src/base/thread/thread_assert.h"
#include "src/base/util/buffer_copy_helper.h"
#include "src/player/android/android_native_window.h"
#include "src/player/android/animax_egl_surface.h"
#include "src/player/android/bitmap_buffer_group.h"
#include "src/player/android/first_frame_aware_surface_texture.h"
#include "src/player/android/gl_context_android.h"
#include "src/render/drawable_gl.h"
#include "src/render/drawable_sw.h"
#include "src/render/surface_gl.h"
#include "src/render/surface_sw.h"
#include "src/render/vk/context_vk.h"
#include "src/render/vk/surface_vk.h"

namespace lynx {
namespace animax {

namespace {

class AnimaXSurfaceAndroidGL : public AnimaXSurfaceAndroid {
 public:
  AnimaXSurfaceAndroidGL(
      std::unique_ptr<animax::SurfaceTextureAndroid> surface_texture,
      AndroidNativeWindow window, const SurfaceDrawableDescription& desc,
      bool skip_redundant_make_current)
      : AnimaXSurfaceAndroid(desc.width, desc.height),
        surface_texture_{std::move(surface_texture)},
        window_{std::move(window)},
        skip_redundant_make_current_{skip_redundant_make_current} {
    CreateDrawSurface(desc);
    DCHECK(AnimaXEGLContext::Instance().IsCurrent());
  }

  ~AnimaXSurfaceAndroidGL() override {
    ThreadAssert::Assert(ThreadAssert::Type::kGPU);
    DCHECK(AnimaXEGLContext::Instance().IsCurrent());
  }

  void Flush() override {
    if (skip_redundant_make_current_ ? egl_surface_.EnsureCurrent()
                                     : egl_surface_.MakeCurrent()) {
      ANIMAX_TRACE_EVENT_BEGIN(kFlushFrame);
      draw_surface_->Flush();
      ANIMAX_TRACE_EVENT_END();
      ANIMAX_TRACE_EVENT_BEGIN(kSwapFrame);
      egl_surface_.Flush();
      ANIMAX_TRACE_EVENT_END();
    }
  }

  animax::Canvas* Canvas() override { return draw_surface_->GetCanvas(); }

  AnimaXBackend Type() const override { return AnimaXBackend::kGL; }

  bool Valid() const override {
    return window_ && egl_surface_ && draw_surface_;
  }

  void OnReconfigure(const SurfaceDrawableDescription& desc) override {
    if (desc.width <= 0 || desc.height <= 0) {
      return;
    }
    AnimaXSurface::Resize(desc.width, desc.height);
    egl_surface_.Destroy();
    DCHECK(!egl_surface_.Valid());
    window_.Resize(Width(), Height());
    draw_surface_->Destroy();
    CreateDrawSurface({Width(), Height(), desc.enable_anti_aliasing});
  }

 private:
  void CreateDrawSurface(const SurfaceDrawableDescription& desc) {
    egl_surface_ = AnimaXEGLSurface{window_, GetEGLConfigRGBA8()};

    auto drawable = DrawableGL(egl_surface_.Framebuffer(), desc.width,
                               desc.height, desc.enable_anti_aliasing);
    draw_surface_ = std::make_unique<SurfaceGL>(drawable);
    DCHECK(Valid());
  }
  std::unique_ptr<animax::SurfaceTextureAndroid> surface_texture_{};
  AndroidNativeWindow window_{};
  const bool skip_redundant_make_current_;
  AnimaXEGLSurface egl_surface_{};
  std::unique_ptr<Surface> draw_surface_{};
};

class AnimaXSurfaceAndroidSW : public AnimaXSurfaceAndroid {
 public:
  AnimaXSurfaceAndroidSW(std::unique_ptr<SurfaceTextureAndroid> surface_texture,
                         AndroidNativeWindow window,
                         const SurfaceDrawableDescription& desc)
      : AnimaXSurfaceAndroid(desc.width, desc.height),
        surface_texture_(std::move(surface_texture)),
        window_(std::move(window)) {
    CreateDrawSurface();
  }

  ~AnimaXSurfaceAndroidSW() override {
    if (buffer_) {
      delete[] buffer_;
    }
  }

  void Flush() override {
    ANativeWindow_Buffer a_buffer;
    ANativeWindow_lock(window_, &a_buffer, nullptr);
    if (BufferCopyHelper::IsSizeMatch(Width(), Height(), a_buffer.width,
                                      a_buffer.height)) {
      BufferCopyHelper::CopyBuffer(buffer_,
                                   reinterpret_cast<uint8_t*>(a_buffer.bits),
                                   Height(), 4 * Width(), a_buffer.stride * 4);
    }

    ANativeWindow_unlockAndPost(window_);
    // clear bitmap for next frame
    draw_surface_->Clear();
  }

  animax::Canvas* Canvas() override { return draw_surface_->GetCanvas(); }

  AnimaXBackend Type() const override { return AnimaXBackend::kSoftware; }

  bool Valid() const override { return window_ && draw_surface_; }

 protected:
  void OnReconfigure(const SurfaceDrawableDescription& desc) override {
    if (Width() == desc.width && Height() == desc.height) {
      return;
    }

    AnimaXSurface::Resize(desc.width, desc.height);

    delete[] buffer_;
    window_.Resize(Width(), Height());

    CreateDrawSurface();
  }

 private:
  void CreateDrawSurface() {
    buffer_ = new uint8_t[Width() * Height() * 4];
    DrawableSW drawable{Width(), Height(), buffer_, Width() * 4};
    draw_surface_ = SurfaceSW::Create(drawable);
  }

  std::unique_ptr<animax::SurfaceTextureAndroid> surface_texture_;
  AndroidNativeWindow window_;
  uint8_t* buffer_;
  std::unique_ptr<Surface> draw_surface_;
};

class AnimaXImageSurfaceAndroidSW : public AnimaXSurfaceAndroid {
 public:
  AnimaXImageSurfaceAndroidSW(
      std::unique_ptr<BitmapBufferGroup> bitmap_buffer_group,
      const SurfaceDrawableDescription& desc)
      : AnimaXSurfaceAndroid(desc.width, desc.height),
        bitmap_buffer_group_(std::move(bitmap_buffer_group)) {
    CreateDrawSurface();
  }

  ~AnimaXImageSurfaceAndroidSW() override {
    if (buffer_) {
      delete[] buffer_;
    }
  }

  void Flush() override {
    bitmap_buffer_group_->CopyTo(buffer_, Height(), Width());
    draw_surface_->Clear();
  }

  animax::Canvas* Canvas() override { return draw_surface_->GetCanvas(); }

  AnimaXBackend Type() const override { return AnimaXBackend::kSoftware; }

  bool Valid() const override { return bitmap_buffer_group_ && draw_surface_; }

 protected:
  void OnReconfigure(const SurfaceDrawableDescription& desc) override {
    if (Width() == desc.width && Height() == desc.height) {
      return;
    }

    AnimaXSurface::Resize(desc.width, desc.height);

    delete[] buffer_;

    CreateDrawSurface();
  }

 private:
  void CreateDrawSurface() {
    buffer_ = new uint8_t[Width() * Height() * 4];
    DrawableSW drawable{Width(), Height(), buffer_, Width() * 4};
    draw_surface_ = SurfaceSW::Create(drawable);
  }

  std::unique_ptr<BitmapBufferGroup> bitmap_buffer_group_;
  uint8_t* buffer_;
  std::unique_ptr<Surface> draw_surface_;
};

std::unique_ptr<SurfaceTextureAndroid> MakeSurfaceTexture(
    const AnimaXSurfaceDrawableAndroid& drawable) {
  if (drawable.GetType() != AnimaXSurfaceDrawableAndroid::Type::kTextureView) {
    return nullptr;
  }
  auto* env = base::android::AttachCurrentThread();
  auto texture = drawable.GetSurfaceTexture();
  if (drawable.IsTextureFirstFrameAware()) {
    return std::make_unique<FirstFrameAwareSurfaceTextureAndroid>(
        env, texture.Get());
  }
  return std::make_unique<SurfaceTextureAndroid>(env, texture.Get());
}

void ReleaseFirstFrameAwareTexture(
    const AnimaXSurfaceDrawableAndroid& drawable) {
  if (drawable.IsTextureFirstFrameAware()) {
    FirstFrameAwareSurfaceTextureAndroid::ReleaseJavaTexture(
        base::android::AttachCurrentThread(),
        drawable.GetSurfaceTexture().Get());
  }
}

class AnimaXSurfaceAndroidVk : public AnimaXSurfaceAndroid {
 public:
  AnimaXSurfaceAndroidVk(AndroidNativeWindow window,
                         const SurfaceDrawableDescription& desc)
      : AnimaXSurfaceAndroid(desc.width, desc.height),
        window_{std::move(window)} {
    CreateDrawSurface(desc);
  }

  ~AnimaXSurfaceAndroidVk() override = default;

  void Flush() override {
    if (draw_surface_) {
      ANIMAX_TRACE_EVENT_BEGIN(kFlushFrame);
      draw_surface_->Flush();
      ANIMAX_TRACE_EVENT_END();
    }
  }

  animax::Canvas* Canvas() override { return draw_surface_->GetCanvas(); }

  AnimaXBackend Type() const override { return AnimaXBackend::kVulkan; }

  bool Valid() const override {
    return window_ && gpu_native_window_ && draw_surface_;
  }

 protected:
  void OnReconfigure(const SurfaceDrawableDescription& desc) override {
    if (desc.width <= 0 || desc.height <= 0) {
      return;
    }
    if (Width() == desc.width && Height() == desc.height &&
        enable_anti_aliasing_ == desc.enable_anti_aliasing &&
        gpu_native_window_ && draw_surface_) {
      // Skip the rebuild when nothing relevant changed. Every rebuild tears
      // down and re-creates the Vulkan swapchain, and surface updates arrive
      // in bursts during activity transitions; that churn races the window's
      // BufferQueue teardown and faults some Android Vulkan drivers inside
      // vkQueuePresentKHR.
      return;
    }
    if (draw_surface_) {
      draw_surface_->Destroy();
      draw_surface_.reset();
    }
    window_.Resize(desc.width, desc.height);
    if (!window_ || !gpu_native_window_ ||
        !gpu_native_window_->Resize(desc.width, desc.height)) {
      return;
    }
    AnimaXSurface::Resize(desc.width, desc.height);
    enable_anti_aliasing_ = desc.enable_anti_aliasing;
    draw_surface_ = std::make_unique<SurfaceVk>(gpu_native_window_.get(),
                                                desc.enable_anti_aliasing);
  }

 private:
  void CreateDrawSurface(const SurfaceDrawableDescription& desc) {
    enable_anti_aliasing_ = desc.enable_anti_aliasing;
    auto context = ContextVk::Current().GetGPUContext();
    if (!context) {
      ANIMAX_LOGE("Failed to get Vulkan GPU context");
      return;
    }

    skity::VKNativeWindowInfo native_window_info = {};
    native_window_info.type = skity::VKNativeWindowType::kAndroid;
    native_window_info.handle = static_cast<ANativeWindow*>(window_);

    skity::GPUNativeWindowInfoVK info = {};
    info.native_window = native_window_info;
    info.width = static_cast<uint32_t>(Width());
    info.height = static_cast<uint32_t>(Height());
    info.present_mode = VK_PRESENT_MODE_MAILBOX_KHR;

    gpu_native_window_ = skity::CreateGPUNativeWindowVK(context.get(), &info);
    if (!gpu_native_window_) {
      ANIMAX_LOGE("Failed to create Vulkan native window");
      return;
    }

    draw_surface_ = std::make_unique<SurfaceVk>(gpu_native_window_.get(),
                                                desc.enable_anti_aliasing);
    DCHECK(Valid());
  }

  AndroidNativeWindow window_{};
  std::unique_ptr<skity::GPUNativeWindowVK> gpu_native_window_{};
  std::unique_ptr<Surface> draw_surface_{};
  bool enable_anti_aliasing_ = false;
};

}  // namespace

AnimaXSurfaceAndroid::AnimaXSurfaceAndroid(float width, float height)
    : AnimaXSurface(width, height) {}

void AndroidSurfaceFactory::ReleaseVulkanTexture() {
  if (vulkan_drawable_) {
    ReleaseFirstFrameAwareTexture(*vulkan_drawable_);
    vulkan_drawable_.reset();
  }
}

std::unique_ptr<AnimaXSurface> AndroidSurfaceFactory::Make(
    AnimaXSurfaceDrawableAndroid surface_drawable,
    bool skip_redundant_make_current) {
  if (!surface_drawable.IsValid()) {
    return nullptr;
  }
  if (vulkan_drawable_ && !base::android::AttachCurrentThread()->IsSameObject(
                              vulkan_drawable_->GetSurfaceTexture().Get(),
                              surface_drawable.GetSurfaceTexture().Get())) {
    ReleaseVulkanTexture();
  }
  if (!surface_drawable.HasValidDrawable()) {
    surface_drawable.SetSurfaceCreationResult(nullptr);
    return nullptr;
  }

  auto width = surface_drawable.GetWidth();
  auto height = surface_drawable.GetHeight();
  // Rendering intent from Java (GL/Vulkan/Software), used directly as the
  // initial backend. A kVulkan intent only means "attempt": the Vulkan probe
  // below (ContextVk::GetGPUContext) performs the real capability check. GL
  // is selected only when this GPU thread never established Vulkan; once
  // Vulkan is established the thread keeps it across surface failures.
  AnimaXBackend backend =
      static_cast<AnimaXBackend>(surface_drawable.GetRenderIntent());
  std::unique_ptr<AnimaXSurface> animax_surface{};
  auto desc = AnimaXSurfaceAndroid::SurfaceDrawableDescription{
      width, height, surface_drawable.IsAntiAliasingEnabled()};

  const auto type = surface_drawable.GetType();
  switch (type) {
    case AnimaXSurfaceDrawableAndroid::Type::kBitmapBufferGroup: {
      JNIEnv* env = base::android::AttachCurrentThread();
      auto bitmap_buffer_group =
          std::make_unique<lynx::animax::BitmapBufferGroup>(
              env, surface_drawable.GetBitmapBufferGroup().Get());
      if (backend == AnimaXBackend::kSoftware) {
        animax_surface.reset(new AnimaXImageSurfaceAndroidSW(
            std::move(bitmap_buffer_group), desc));
      }  // backend == AnimaXBackend::kGL
      // TODO(lixianruo) enable AnimaXImageView rendered with GL
      break;
    }
    case AnimaXSurfaceDrawableAndroid::Type::kTextureView:
    case AnimaXSurfaceDrawableAndroid::Type::kSurfaceView: {
      auto android_native_window = AndroidNativeWindow(
          surface_drawable.GetSurface().Get(), width, height);

      if (!android_native_window) {
        ANIMAX_LOGE("native_window is null");
        if (backend != AnimaXBackend::kVulkan) {
          ReleaseFirstFrameAwareTexture(surface_drawable);
        }
        break;
      }

      if (backend == AnimaXBackend::kSoftware) {
        animax_surface.reset(
            new AnimaXSurfaceAndroidSW(MakeSurfaceTexture(surface_drawable),
                                       std::move(android_native_window), desc));
      } else {
        // Try Vulkan first: check if the system supports Vulkan and the skity
        // engine can create a Vulkan GPU context
        auto& context_vk = ContextVk::Current();
        std::shared_ptr<skity::GPUContext> vk_context =
            backend == AnimaXBackend::kVulkan ? context_vk.GetGPUContext()
                                              : nullptr;
        if (vk_context) {
          // A window whose swapchain cannot be created now stays an invalid
          // Vulkan surface. It reports the failure instead of switching this
          // GPU thread to GL; a later surface retries Vulkan.
          animax_surface = std::make_unique<AnimaXSurfaceAndroidVk>(
              std::move(android_native_window), desc);
          break;
        }
        if (backend == AnimaXBackend::kVulkan &&
            !context_vk.NeverEstablished()) {
          // Vulkan was established on this GPU thread and its context is
          // unavailable. Keep the Vulkan intent and wait for a retry instead
          // of mixing GL into a Vulkan thread.
          ANIMAX_LOGE("Vulkan context unavailable, waiting for a retry");
          break;
        }
        if (backend == AnimaXBackend::kVulkan) {
          ANIMAX_LOGE(
              "Failed to create Vulkan context, falling back to GL backend");
        }

        // Fall back to GL: ensures the EGLContext is properly initialized and
        // set as current. This is crucial if it's the initial usage of an
        // EGLContext within the AnimaX_GPU thread.
        AnimaXEGLContext::Instance().MakeCurrent();
        animax_surface.reset(
            new AnimaXSurfaceAndroidGL{MakeSurfaceTexture(surface_drawable),
                                       std::move(android_native_window), desc,
                                       skip_redundant_make_current});
      }
      break;
    }
    default:
      break;
  }

  // Report the backend actually selected back to the Java drawable. This may
  // differ from the Vulkan intent above when skity rejects Vulkan and falls
  // back to GLES.
  surface_drawable.SetSurfaceCreationResult(animax_surface.get());
  if (backend == AnimaXBackend::kVulkan &&
      (!animax_surface || animax_surface->Type() == AnimaXBackend::kVulkan) &&
      type == AnimaXSurfaceDrawableAndroid::Type::kTextureView) {
    vulkan_drawable_.emplace(std::move(surface_drawable));
  } else {
    vulkan_drawable_.reset();
  }
  return animax_surface;
}

std::unique_ptr<AnimaXSurface> AnimaXSurfaceAndroid::Reconfigure(
    std::unique_ptr<AnimaXSurface> old_surface,
    const SurfaceDrawableDescription& desc) {
  auto* old_surface_android =
      static_cast<AnimaXSurfaceAndroid*>(old_surface.get());
  if (old_surface_android) {
    old_surface_android->OnReconfigure(desc);
  }

  return old_surface;
}

}  // namespace animax
}  // namespace lynx
