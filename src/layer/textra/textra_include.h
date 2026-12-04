// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_LAYER_TEXTRA_TEXTRA_INCLUDE_H_
#define ANIMAX_SRC_LAYER_TEXTRA_TEXTRA_INCLUDE_H_

#include <textra/capi/host/capi_handle.h>
#include <textra/capi/host/skity_canvas_callbacks.h>

#include "src/base/log/log.h"

namespace lynx {
namespace animax {

inline bool CheckTextra(textra_status_t status) {
  if (status == TEXTRA_STATUS_OK) return true;
  ANIMAX_LOGE("Text C API failed, status=" << status);
  return false;
}

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_LAYER_TEXTRA_TEXTRA_INCLUDE_H_
