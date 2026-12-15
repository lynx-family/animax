// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_RENDER_VK_CONTEXT_VK_H_
#define ANIMAX_SRC_RENDER_VK_CONTEXT_VK_H_

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <utility>

#include "skity/gpu/gpu_context.hpp"
#include "src/resource/asset/image_asset.h"

namespace lynx {
namespace animax {

// The Android windows on one GPU thread share Current(). A factory lets
// desktop tests exercise the same lifecycle without loading a Vulkan driver.
class ContextVk final {
 public:
  using Factory = std::function<std::shared_ptr<skity::GPUContext>()>;
  enum class InvalidationPhase { kWindow, kResource };

  static ContextVk& Current();
  explicit ContextVk(Factory factory) : factory_(std::move(factory)) {}
  ContextVk(const ContextVk&) = delete;
  ContextVk& operator=(const ContextVk&) = delete;

  // A null result does not mean Vulkan is unsupported. Check NeverEstablished()
  // to tell an unsupported GPU thread from one that is rebuilding its context.
  std::shared_ptr<skity::GPUContext> GetGPUContext(bool retry_failed = false);
  // True when this GPU thread never established Vulkan. The first probe is
  // never repeated, so such a thread stays on the fallback backend. A thread
  // that lost a working context keeps Vulkan and retries instead.
  bool NeverEstablished() const { return state_ == State::kUnavailable; }
  uint64_t Generation() const { return generation_; }
  UploadedImages& Images() { return images_; }
  void Invalidate(skity::GPUContext* context, uint64_t generation);
  void OnFramePresented(skity::GPUContext* context, uint64_t generation);
  uint64_t AddInvalidationCallback(
      skity::GPUContext* context, uint64_t generation,
      std::function<void()> callback,
      InvalidationPhase phase = InvalidationPhase::kResource);
  void RemoveInvalidationCallback(uint64_t id);

 private:
  enum class State {
    kUninitialized,
    kUnavailable,
    kReady,
    kReplacing,
    kBusy,
    kFailed
  };
  using Callbacks = std::map<uint64_t, std::function<void()>>;
  static void Notify(Callbacks& owners);
  bool IsCurrent(skity::GPUContext* context, uint64_t generation) const;

  Factory factory_;
  std::shared_ptr<skity::GPUContext> context_;
  UploadedImages images_;
  State state_ = State::kUninitialized;
  uint64_t generation_ = 0;
  uint64_t next_id_ = 1;
  Callbacks windows_, resources_;
};

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_RENDER_VK_CONTEXT_VK_H_
