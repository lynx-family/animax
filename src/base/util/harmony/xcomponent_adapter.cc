// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/base/util/harmony/xcomponent_adapter.h"

#include <utility>

#include "src/base/log/log.h"

namespace lynx {
namespace animax {

namespace {
void OnSurfaceCreatedCB(OH_NativeXComponent *component, void *window) {
  XComponentAdapter::GetInstance().OnSurfaceCreated(component, window);
}

void OnSurfaceChangedCB(OH_NativeXComponent *component, void *window) {
  XComponentAdapter::GetInstance().OnSurfaceChanged(component, window);
}

void OnSurfaceDestroyedCB(OH_NativeXComponent *component, void *window) {
  XComponentAdapter::GetInstance().OnSurfaceDestroyed(component, window);
}

void DispatchTouchEventCB(OH_NativeXComponent *component, void *window) {
  // ignore
}
}  // namespace

XComponentAdapter::XComponentAdapter()
    : callback_({
          .OnSurfaceCreated = OnSurfaceCreatedCB,
          .OnSurfaceChanged = OnSurfaceChangedCB,
          .OnSurfaceDestroyed = OnSurfaceDestroyedCB,
          .DispatchTouchEvent = DispatchTouchEventCB,
      }) {}

XComponentAdapter &XComponentAdapter::GetInstance() {
  static XComponentAdapter instance;
  return instance;
}

void XComponentAdapter::RegisterCallback(OH_NativeXComponent *xcomponent,
                                         XComponentCallback *callback) {
  ANIMAX_LOGI("XComponentAdapter::RegisterCallback with component: "
              << xcomponent << " callback: " << callback);
  callback_map_[xcomponent] = callback;
  OH_NativeXComponent_RegisterCallback(xcomponent, &callback_);
}

void XComponentAdapter::UnregisterCallback(OH_NativeXComponent *xcomponent) {
  ANIMAX_LOGI(
      "XComponentAdapter::UnregisterCallback with component: " << xcomponent);
  // Keep the singleton callback registered so OnSurfaceDestroyed still removes
  // and invalidates the window gate after the listener unregisters.
  callback_map_.erase(xcomponent);
}

void XComponentAdapter::OnSurfaceCreated(OH_NativeXComponent *component,
                                         void *window) {
  ANIMAX_LOGI("XComponentAdapter::OnSurfaceCreated with component: "
              << component << " window: " << window)
  auto iter = callback_map_.find(component);
  if (iter != callback_map_.end()) {
    if (window) {
      std::lock_guard<std::mutex> lock(gates_mutex_);
      window_gates_.try_emplace(window, std::make_shared<SurfaceGate>());
    }
    iter->second->OnSurfaceCreated(component, window);
  } else {
    ANIMAX_LOGE("XComponentAdapter::OnSurfaceCreated: listener not found");
  }
}

void XComponentAdapter::OnSurfaceChanged(OH_NativeXComponent *component,
                                         void *window) {
  ANIMAX_LOGI("XComponentAdapter::OnSurfaceChanged with component: "
              << component << " window: " << window)
  auto iter = callback_map_.find(component);
  if (iter != callback_map_.end()) {
    iter->second->OnSurfaceChanged(component, window);
  } else {
    ANIMAX_LOGE("XComponentAdapter::OnSurfaceChanged: listener not found");
  }
}

void XComponentAdapter::OnSurfaceDestroyed(OH_NativeXComponent *component,
                                           void *window) {
  ANIMAX_LOGI("XComponentAdapter::OnSurfaceDestroyed with component: "
              << component << " window: " << window)
  std::shared_ptr<SurfaceGate> gate;
  {
    std::lock_guard<std::mutex> lock(gates_mutex_);
    auto gate_it = window_gates_.find(window);
    if (gate_it != window_gates_.end()) {
      gate = std::move(gate_it->second);
      window_gates_.erase(gate_it);
    }
  }
  if (gate) {
    gate->Invalidate();
  }
  auto iter = callback_map_.find(component);
  if (iter != callback_map_.end()) {
    iter->second->OnSurfaceDestroyed(component, window);
  } else if (!gate) {
    ANIMAX_LOGE("XComponentAdapter::OnSurfaceDestroyed: listener not found");
  }
}

std::shared_ptr<XComponentAdapter::SurfaceGate>
XComponentAdapter::FindSurfaceGate(void *window) {
  std::lock_guard<std::mutex> lock(gates_mutex_);
  auto iter = window_gates_.find(window);
  return iter != window_gates_.end() ? iter->second : nullptr;
}

}  // namespace animax
}  // namespace lynx
