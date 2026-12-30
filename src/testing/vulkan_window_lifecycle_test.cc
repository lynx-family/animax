// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <android/native_window_jni.h>

#include <mutex>

#include "skity/gpu/gpu_context_vk.hpp"
#include "src/player/android/android_native_window.h"

namespace lynx {
namespace animax {
namespace {
std::mutex mutex;
ANativeWindow* test_window = nullptr;
int failures = 0;
int attempts = 0;

bool ShouldFail(ANativeWindow* window) {
  std::lock_guard<std::mutex> lock(mutex);
  if (!window || window != test_window) return false;
  return ++attempts <= failures;
}
}  // namespace

extern "C" JNIEXPORT jint JNICALL
Java_com_lynx_animax_drawable_VulkanWindowLifecycleTest_setWindowFailures(
    JNIEnv* env, jclass, jobject surface, jint count) {
  auto* next = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
  std::lock_guard<std::mutex> lock(mutex);
  if (test_window) {
    ANativeWindow_release(test_window);
  }
  test_window = next;
  failures = count;
  int previous_attempts = attempts;
  attempts = 0;
  return previous_attempts;
}

std::unique_ptr<skity::GPUNativeWindowVK>
AndroidNativeWindow::CreateVulkanSwapchain(
    skity::GPUContext* context,
    const skity::GPUNativeWindowInfoVK& info) const {
  return ShouldFail(window_) ? nullptr
                             : skity::CreateGPUNativeWindowVK(context, &info);
}

bool AndroidNativeWindow::ResizeVulkanSwapchain(
    skity::GPUNativeWindowVK& gpu_window, uint32_t width,
    uint32_t height) const {
  if (ShouldFail(window_)) {
    width = 0;  // Skity rejects a zero extent before changing the swapchain.
  }
  return gpu_window.Resize(width, height);
}

}  // namespace animax
}  // namespace lynx
