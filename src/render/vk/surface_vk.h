// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_RENDER_VK_SURFACE_VK_H_
#define ANIMAX_SRC_RENDER_VK_SURFACE_VK_H_

#include "skity/gpu/gpu_context_vk.hpp"
#include "src/render/canvas.h"
#include "src/render/surface.h"

namespace lynx {
namespace animax {

class SurfaceVk : public Surface {
 public:
  SurfaceVk(skity::GPUNativeWindowVK* native_window, bool enable_anti_aliasing,
            UploadedImages* uploaded_images = nullptr);

  ~SurfaceVk() override = default;

  Canvas* GetCanvas() override;

  void Flush() override;

  void Clear() override;

  void Destroy() override;

  skity::GPUPresenterStatus GetStatus() const { return status_; }
  void SetAntiAliasing(bool enabled) { enable_anti_aliasing_ = enabled; }

  bool NeedsRecovery() const {
    return status_ == skity::GPUPresenterStatus::kNeedRecreate ||
           status_ == skity::GPUPresenterStatus::kDeviceLost;
  }

  // Discard only when retiring the native window as well. An acquired image
  // cannot be reused without presentation or destruction of its swapchain.
  void Discard();

 private:
  // Submits and presents the pending frame surface, or discards it when it no
  // longer belongs to the active presenter (a resize retired that presenter
  // while the frame was in flight). Returns the active presenter, or nullptr
  // when there is none.
  skity::GPUPresenter* PresentPendingSurface();

  skity::GPUNativeWindowVK* native_window_;

  bool enable_anti_aliasing_;
  UploadedImages* uploaded_images_;

  std::unique_ptr<skity::GPUSurface> frame_surface_ = {};

  // Presenter that frame_surface_ was acquired from; a surface may only be
  // flushed and presented through its owning presenter.
  skity::GPUPresenter* frame_presenter_ = nullptr;

  std::unique_ptr<Canvas> wrap_;

  skity::GPUPresenterStatus status_ = skity::GPUPresenterStatus::kSuccess;
};

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_RENDER_VK_SURFACE_VK_H_
