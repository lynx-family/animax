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
    if (Valid()) {
      DCHECK(AnimaXEGLContext::Instance().IsCurrent());
    }
  }

  ~AnimaXSurfaceAndroidGL() override {
    ThreadAssert::Assert(ThreadAssert::Type::kGPU);
    if (Valid()) {
      DCHECK(AnimaXEGLContext::Instance().IsCurrent());
    }
  }

  void Flush() override {
    if (!draw_surface_) {
      return;
    }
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

  animax::Canvas* Canvas() override {
    return draw_surface_ ? draw_surface_->GetCanvas() : nullptr;
  }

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
    if (draw_surface_) {
      draw_surface_->Destroy();
    }
    CreateDrawSurface({Width(), Height(), desc.enable_anti_aliasing});
  }

 private:
  void CreateDrawSurface(const SurfaceDrawableDescription& desc) {
    auto& egl_context = AnimaXEGLContext::Instance();
    if (!egl_context.Valid() || !egl_context.IsCurrent()) {
      draw_surface_.reset();
      ANIMAX_LOGE("EGLContext is not current for GL draw surface");
      return;
    }

    egl_surface_ = AnimaXEGLSurface{window_, GetEGLConfigRGBA8()};
    if (!egl_surface_.Valid()) {
      draw_surface_.reset();
      ANIMAX_LOGE("Failed to create EGLSurface for GL draw surface");
      return;
    }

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

class AnimaXSurfaceAndroidVk : public AnimaXSurfaceAndroid {
 public:
  AnimaXSurfaceAndroidVk(
      std::unique_ptr<animax::SurfaceTextureAndroid> surface_texture,
      AndroidNativeWindow window, const SurfaceDrawableDescription& desc)
      : AnimaXSurfaceAndroid(desc.width, desc.height),
        surface_texture_(std::move(surface_texture)),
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
    AnimaXSurface::Resize(desc.width, desc.height);
    enable_anti_aliasing_ = desc.enable_anti_aliasing;

    // Defensive guard: if Vulkan initialization failed earlier (i.e.
    // gpu_native_window_ / draw_surface_ are null), fall back to a fresh
    // CreateDrawSurface() attempt instead of dereferencing null pointers.
    if (!gpu_native_window_ || !draw_surface_) {
      window_.Resize(Width(), Height());
      CreateDrawSurface({Width(), Height(), desc.enable_anti_aliasing});
      return;
    }

    draw_surface_->Destroy();
    window_.Resize(Width(), Height());
    gpu_native_window_->Resize(Width(), Height());
    draw_surface_ = std::make_unique<SurfaceVk>(gpu_native_window_.get(),
                                                desc.enable_anti_aliasing);
  }

 private:
  void CreateDrawSurface(const SurfaceDrawableDescription& desc) {
    enable_anti_aliasing_ = desc.enable_anti_aliasing;
    auto context = ContextVk::GetGPUContext();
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

  std::unique_ptr<animax::SurfaceTextureAndroid> surface_texture_{};
  AndroidNativeWindow window_{};
  std::unique_ptr<skity::GPUNativeWindowVK> gpu_native_window_{};
  std::unique_ptr<Surface> draw_surface_{};
  bool enable_anti_aliasing_ = false;
};

}  // namespace

AnimaXSurfaceAndroid::AnimaXSurfaceAndroid(float width, float height)
    : AnimaXSurface(width, height) {}

std::unique_ptr<AnimaXSurface> AnimaXSurfaceAndroid::Make(
    AnimaXSurfaceDrawableAndroid surface_drawable,
    bool skip_redundant_make_current) {
  if (!surface_drawable.HasValidDrawable()) {
    return nullptr;
  }

  auto width = surface_drawable.GetWidth();
  auto height = surface_drawable.GetHeight();
  // Rendering intent from Java (GL/Vulkan/Software), used directly as the
  // initial backend. A kVulkan intent only means "attempt" -- the Vulkan probe
  // below (ContextVk::GetGPUContext + AnimaXSurfaceAndroidVk::Valid) performs
  // the real capability check and falls back to GL on any failure.
  AnimaXBackend backend =
      static_cast<AnimaXBackend>(surface_drawable.GetRenderIntent());
  JNIEnv* env = base::android::AttachCurrentThread();
  std::unique_ptr<AnimaXSurface> animax_surface{};
  auto desc = SurfaceDrawableDescription{
      width, height, surface_drawable.IsAntiAliasingEnabled()};

  switch (surface_drawable.GetType()) {
    case AnimaXSurfaceDrawableAndroid::Type::kBitmapBufferGroup: {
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
      // native SurfaceTexture is a wrapper of Java_SurfaceTexture
      std::unique_ptr<lynx::animax::SurfaceTextureAndroid> surface_texture{};
      if (surface_drawable.GetType() ==
          AnimaXSurfaceDrawableAndroid::Type::kTextureView) {
        if (surface_drawable.IsTextureFirstFrameAware()) {
          surface_texture = std::make_unique<
              lynx::animax::FirstFrameAwareSurfaceTextureAndroid>(
              env, surface_drawable.GetSurfaceTexture().Get());
        } else {
          surface_texture =
              std::make_unique<lynx::animax::SurfaceTextureAndroid>(
                  env, surface_drawable.GetSurfaceTexture().Get());
        }
      }

      auto android_native_window = AndroidNativeWindow(
          surface_drawable.GetSurface().Get(), width, height);

      if (!android_native_window) {
        ANIMAX_LOGE("native_window is null");
        return nullptr;
      }

      if (backend == AnimaXBackend::kSoftware) {
        animax_surface.reset(
            new AnimaXSurfaceAndroidSW(std::move(surface_texture),
                                       std::move(android_native_window), desc));
      } else {
        // Try Vulkan first: check if the system supports Vulkan and the skity
        // engine can create a Vulkan GPU context
        std::shared_ptr<skity::GPUContext> vk_context =
            backend == AnimaXBackend::kVulkan ? ContextVk::GetGPUContext()
                                              : nullptr;
        if (vk_context) {
          auto vk_surface = std::make_unique<AnimaXSurfaceAndroidVk>(
              std::move(surface_texture), std::move(android_native_window),
              desc);
          if (vk_surface->Valid()) {
            animax_surface = std::move(vk_surface);
            break;
          }
          ANIMAX_LOGE("Vulkan surface invalid, falling back to GL backend");

          // The Vulkan branch already moved surface_texture and
          // android_native_window into the (now invalid) vk_surface, so we
          // must recreate them before falling back to GL to avoid using
          // moved-from objects.
          if (surface_drawable.GetType() ==
              AnimaXSurfaceDrawableAndroid::Type::kTextureView) {
            if (surface_drawable.IsTextureFirstFrameAware()) {
              surface_texture = std::make_unique<
                  lynx::animax::FirstFrameAwareSurfaceTextureAndroid>(
                  env, surface_drawable.GetSurfaceTexture().Get());
            } else {
              surface_texture =
                  std::make_unique<lynx::animax::SurfaceTextureAndroid>(
                      env, surface_drawable.GetSurfaceTexture().Get());
            }
          }

          android_native_window = AndroidNativeWindow(
              surface_drawable.GetSurface().Get(), width, height);
          if (!android_native_window) {
            ANIMAX_LOGE("native_window is null");
            return nullptr;
          }
        } else if (backend == AnimaXBackend::kVulkan) {
          ANIMAX_LOGE(
              "Failed to create Vulkan context, falling back to GL backend");
        }

        // Fall back to GL: ensures the EGLContext is properly initialized and
        // set as current. This is crucial if it's the initial usage of an
        // EGLContext within the AnimaX_GPU thread.
        AnimaXEGLContext::Instance().MakeCurrent();
        animax_surface.reset(new AnimaXSurfaceAndroidGL{
            std::move(surface_texture), std::move(android_native_window), desc,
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
  if (animax_surface && animax_surface->Valid()) {
    surface_drawable.SetActualBackend(animax_surface->Type());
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
