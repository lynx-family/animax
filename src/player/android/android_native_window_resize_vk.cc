// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "skity/gpu/gpu_context_vk.hpp"
#include "src/player/android/android_native_window.h"

namespace lynx {
namespace animax {

std::unique_ptr<skity::GPUNativeWindowVK>
AndroidNativeWindow::CreateVulkanSwapchain(
    skity::GPUContext* context,
    const skity::GPUNativeWindowInfoVK& info) const {
  return skity::CreateGPUNativeWindowVK(context, &info);
}

bool AndroidNativeWindow::ResizeVulkanSwapchain(
    skity::GPUNativeWindowVK& gpu_window, uint32_t width,
    uint32_t height) const {
  return gpu_window.Resize(width, height);
}

}  // namespace animax
}  // namespace lynx
