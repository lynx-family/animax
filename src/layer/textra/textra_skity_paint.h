// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_LAYER_TEXTRA_TEXTRA_SKITY_PAINT_H_
#define ANIMAX_SRC_LAYER_TEXTRA_TEXTRA_SKITY_PAINT_H_

#include <memory>
#include <new>
#include <skity/graphic/paint.hpp>

#include "src/layer/textra/textra_handle.h"

namespace lynx::animax::textra_capi {

// Textra retains this C++ paint copy through its opaque HostPaint handle.
// Copying keeps the shader and effects alive through layout and drawing.
inline textra_status_t CreateSkityHostPaint(const skity::Paint &paint,
                                            HostPaint &host) {
  auto native =
      std::unique_ptr<skity::Paint>(new (std::nothrow) skity::Paint(paint));
  if (!native) return TEXTRA_STATUS_OUT_OF_MEMORY;
  textra_host_paint_options_t options{};
  options.struct_size = sizeof(options);
  options.paint = native.get();
  options.destroy = [](void *, void *object) {
    delete static_cast<skity::Paint *>(object);
  };
  auto status = CreateHandle(host, textra_host_paint_create, &options);
  if (status == TEXTRA_STATUS_OK) native.release();
  return status;
}

inline textra_status_t SetSkityForegroundPaint(textra_style_t *style,
                                               const skity::Paint &paint) {
  HostPaint host;
  auto status = CreateSkityHostPaint(paint, host);
  return status == TEXTRA_STATUS_OK
             ? textra_style_set_foreground_paint(style, host.get())
             : status;
}

}  // namespace lynx::animax::textra_capi
#endif  // ANIMAX_SRC_LAYER_TEXTRA_TEXTRA_SKITY_PAINT_H_
