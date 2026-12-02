// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_LAYER_TEXTRA_TEXTRA_HANDLE_H_
#define ANIMAX_SRC_LAYER_TEXTRA_TEXTRA_HANDLE_H_

#include <textra/textra.h>

#include <memory>
#include <type_traits>
#include <utility>

namespace lynx::animax::textra_capi {

// The host owns C handles explicitly. This helper never exposes or converts a
// Textra C++ object, and does not extend the lifetime of borrowed layout input.
// A standard-library deleter keeps these aliases identical across host
// libraries.
template <typename T, void(TEXTRA_CALL* Destroy)(T*)>
using HandleDeleter = std::integral_constant<decltype(Destroy), Destroy>;

template <typename T, void(TEXTRA_CALL* Destroy)(T*)>
using Handle = std::unique_ptr<T, HandleDeleter<T, Destroy>>;

using FontDescriptor =
    Handle<textra_font_descriptor_t, textra_font_descriptor_destroy>;
using Font = Handle<textra_font_t, textra_font_unref>;
using Typeface = Handle<textra_typeface_t, textra_typeface_unref>;
using Paint = Handle<textra_paint_t, textra_paint_destroy>;
using Style = Handle<textra_style_t, textra_style_destroy>;
using HostPaint = Handle<textra_host_paint_t, textra_host_paint_destroy>;
using ParagraphStyle =
    Handle<textra_paragraph_style_t, textra_paragraph_style_destroy>;
using Paragraph = Handle<textra_paragraph_t, textra_paragraph_destroy>;
using Context = Handle<textra_text_context_t, textra_text_context_destroy>;
using Position =
    Handle<textra_layout_position_t, textra_layout_position_destroy>;
using Layout = Handle<textra_text_layout_t, textra_text_layout_destroy>;
using Region = Handle<textra_layout_region_t, textra_layout_region_destroy>;
using Drawer = Handle<textra_layout_drawer_t, textra_layout_drawer_destroy>;
using RunDelegate = Handle<textra_run_delegate_t, textra_run_delegate_destroy>;
using Gradient =
    Handle<textra_resolved_gradient_t, textra_resolved_gradient_destroy>;

// C creation functions publish an owned handle only on success. The caller
// checks the returned status and keeps error handling at the operation
// boundary.
template <typename Owner, typename Create, typename... Args>
textra_status_t CreateHandle(Owner& owner, Create create, Args&&... args) {
  typename Owner::pointer result = nullptr;
  auto status = create(std::forward<Args>(args)..., &result);
  if (status == TEXTRA_STATUS_OK) {
    owner.reset(result);
  }
  return status;
}

}  // namespace lynx::animax::textra_capi

#endif  // ANIMAX_SRC_LAYER_TEXTRA_TEXTRA_HANDLE_H_
