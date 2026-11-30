// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/vk/surface_vk.h"

#include "src/base/log/log.h"

namespace lynx {
namespace animax {

SurfaceVk::SurfaceVk(skity::GPUNativeWindowVK *native_window,
                     bool enable_anti_aliasing, UploadedImages *uploaded_images)
    : native_window_(native_window),
      enable_anti_aliasing_(enable_anti_aliasing),
      uploaded_images_(uploaded_images) {}

skity::GPUPresenter *SurfaceVk::PresentPendingSurface() {
  if (status_ != skity::GPUPresenterStatus::kSuccess) {
    return nullptr;
  }
  if (!native_window_) {
    status_ = skity::GPUPresenterStatus::kError;
    return nullptr;
  }
  auto presenter = native_window_->GetPresenter();
  if (!presenter) {
    Discard();
    return nullptr;
  }

  if (frame_surface_ == nullptr) {
    return presenter;
  }

  if (frame_presenter_ != presenter) {
    // The pending surface belongs to a retired presenter (a resize recreated
    // it while a frame was in flight). Its swapchain resources are already
    // destroyed, so neither Flush() nor Present() may touch it; discarding is
    // safe because the retired swapchain has returned its buffers to the
    // window's BufferQueue.
    wrap_.reset();
    frame_surface_.reset();
    frame_presenter_ = nullptr;
    return presenter;
  }

  // The previous surface was not flushed — submit pending GPU commands
  // before presenting so stale / partial content never reaches the screen.
  if (wrap_) {
    wrap_->GetSkityCanvas()->Flush();
    wrap_.reset();
  }
  frame_surface_->Flush();
  status_ = presenter->Present(std::move(frame_surface_));
  frame_presenter_ = nullptr;
  if (status_ != skity::GPUPresenterStatus::kSuccess) {
    ANIMAX_LOGE(
        "Vulkan presentation failed, status: " << static_cast<int>(status_));
    return nullptr;
  }
  return presenter;
}

Canvas *SurfaceVk::GetCanvas() {
  if (status_ == skity::GPUPresenterStatus::kError) {
    // Generic failures skip only the current frame. Retry the same presenter
    // on the next frame; Skity reports any required rebuild explicitly.
    status_ = skity::GPUPresenterStatus::kSuccess;
  }
  auto presenter = PresentPendingSurface();

  if (presenter == nullptr) {
    return nullptr;
  }

  skity::GPUSurfaceAcquireDescriptor desc{};
  desc.sample_count = enable_anti_aliasing_ ? 4 : 1;
  desc.content_scale = 1.f;

  auto result = presenter->AcquireNextSurface(desc);

  if (result.status != skity::GPUPresenterStatus::kSuccess) {
    status_ = result.status;
    ANIMAX_LOGE("Vulkan surface acquisition failed, status: "
                << static_cast<int>(status_));
    return nullptr;
  }
  if (!result.surface) {
    status_ = skity::GPUPresenterStatus::kError;
    return nullptr;
  }

  frame_surface_ = std::move(result.surface);
  frame_presenter_ = presenter;

  auto canvas = frame_surface_->LockCanvas(true);
  if (!canvas) {
    Discard();
    return nullptr;
  }

  wrap_.reset(new Canvas(
      canvas, frame_surface_->GetWidth(), frame_surface_->GetHeight(),
      native_window_->GetContext(), frame_surface_.get(), uploaded_images_));

  return wrap_.get();
}

void SurfaceVk::Flush() { PresentPendingSurface(); }

void SurfaceVk::Clear() { PresentPendingSurface(); }

void SurfaceVk::Destroy() { PresentPendingSurface(); }

void SurfaceVk::Discard() {
  wrap_.reset();
  frame_surface_.reset();
  frame_presenter_ = nullptr;
  // Dropping an acquired frame leaves its swapchain unusable. Keep it blocked
  // even though generic presenter errors are otherwise retried next frame.
  status_ = skity::GPUPresenterStatus::kNeedRecreate;
}

}  // namespace animax
}  // namespace lynx
