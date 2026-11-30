// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/base/log/log.h"
#include "src/render/vk/context_vk.h"

namespace lynx {
namespace animax {

std::shared_ptr<skity::GPUContext> ContextVk::GetGPUContext(bool retry_failed) {
  if (state_ == State::kBusy || (state_ == State::kFailed && !retry_failed)) {
    return nullptr;
  }
  if (!context_) {
    const auto on_success = retry_failed ? State::kReady : state_;
    state_ = State::kBusy;
    ++generation_;
    context_ = factory_();
    state_ = context_ ? on_success : State::kFailed;
  }
  return context_;
}

bool ContextVk::IsCurrent(skity::GPUContext* context,
                          uint64_t generation) const {
  return state_ != State::kBusy && context && context_.get() == context &&
         generation_ == generation;
}

void ContextVk::Invalidate(skity::GPUContext* context, uint64_t generation) {
  if (!IsCurrent(context, generation)) {
    return;
  }
  ANIMAX_LOGE("Invalidating shared Vulkan GPU context");
  // A replacement lost before its first present needs an explicit retry.
  const auto next =
      state_ == State::kReplacing ? State::kFailed : State::kReplacing;
  state_ = State::kBusy;
  Notify(windows_);
  images_.Invalidate();
  Notify(resources_);
  context_.reset();
  state_ = next;
}

void ContextVk::Notify(Callbacks& owners) {
  while (!owners.empty()) {
    // Detach first: this callback may unregister itself or another owner.
    auto owner = owners.extract(owners.begin());
    owner.mapped()();
  }
}

void ContextVk::OnFramePresented(skity::GPUContext* context,
                                 uint64_t generation) {
  if (IsCurrent(context, generation)) {
    state_ = State::kReady;
  }
}

uint64_t ContextVk::AddInvalidationCallback(skity::GPUContext* context,
                                            uint64_t generation,
                                            std::function<void()> callback,
                                            InvalidationPhase phase) {
  if (!IsCurrent(context, generation)) {
    return 0;
  }
  auto& owners = phase == InvalidationPhase::kWindow ? windows_ : resources_;
  const auto id = next_id_++;
  owners.emplace(id, std::move(callback));
  return id;
}

void ContextVk::RemoveInvalidationCallback(uint64_t id) {
  windows_.erase(id);
  resources_.erase(id);
}

}  // namespace animax
}  // namespace lynx
