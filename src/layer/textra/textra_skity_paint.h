// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_LAYER_TEXTRA_TEXTRA_SKITY_PAINT_H_
#define ANIMAX_SRC_LAYER_TEXTRA_TEXTRA_SKITY_PAINT_H_

#include <skity/graphic/paint.hpp>
#include <skity/hpp/skity_bridge.hpp>

#include "src/layer/textra/textra_handle.h"

namespace lynx::animax::textra_capi {

// The Skity callback backend consumes a C paint handle. Copy the native paint
// with its shader and effects; the paragraph owns the copy through HostPaint.
inline textra_status_t CreateSkityHostPaint(const skity::Paint& paint,
                                            HostPaint& host) {
  auto native = skity_paint_from_native(&paint);
  if (!native) return TEXTRA_STATUS_OUT_OF_MEMORY;
  textra_host_paint_options_t options{};
  options.struct_size = sizeof(options);
  options.paint = native;
  options.destroy = [](void*, void* object) {
    skity_paint_destroy(static_cast<skity_paint>(object));
  };
  auto status = CreateHandle(host, textra_host_paint_create, &options);
  if (status != TEXTRA_STATUS_OK) {
    skity_paint_destroy(native);
    return status;
  }
  return TEXTRA_STATUS_OK;
}

inline textra_status_t SetSkityForegroundPaint(textra_style_t* style,
                                               const skity::Paint& paint) {
  HostPaint host;
  auto status = CreateSkityHostPaint(paint, host);
  return status == TEXTRA_STATUS_OK
             ? textra_style_set_foreground_paint(style, host.get())
             : status;
}

}  // namespace lynx::animax::textra_capi
#endif  // ANIMAX_SRC_LAYER_TEXTRA_TEXTRA_SKITY_PAINT_H_
