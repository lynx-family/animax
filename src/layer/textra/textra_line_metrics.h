// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef ANIMAX_SRC_LAYER_TEXTRA_TEXTRA_LINE_METRICS_H_
#define ANIMAX_SRC_LAYER_TEXTRA_TEXTRA_LINE_METRICS_H_

#include <textra/textra.h>

namespace lynx::animax::textra_capi {
// Host snapshot combining geometry and paragraph-relative character positions.
// Bounds and baseline are region-relative; ascent/descent exclude line spacing.
struct LineMetrics {
  float left = 0, top = 0, right = 0, bottom = 0;
  float baseline = 0, ascent = 0, descent = 0;
  uint32_t start_char = 0, end_char = 0;
  textra_bool_t last_line_in_paragraph = TEXTRA_FALSE;
};
inline textra_status_t ReadLineMetrics(const textra_layout_region_t* region,
                                       uint32_t index, LineMetrics* out) {
  if (!region || !out) return TEXTRA_STATUS_INVALID_ARGUMENT;
  textra_text_line_metrics_t metrics{}, content{};
  textra_text_range_t range{};
  auto status = textra_text_line_get_metrics(region, index, &metrics);
  if (status != TEXTRA_STATUS_OK) return status;
  status = textra_text_line_get_content_metrics(region, index, &content);
  if (status != TEXTRA_STATUS_OK) return status;
  status = textra_text_line_get_char_range(region, index, &range);
  if (status != TEXTRA_STATUS_OK) return status;
  LineMetrics line;
  line.left = metrics.bounds.left;
  line.top = metrics.bounds.top;
  line.right = metrics.bounds.right;
  line.bottom = metrics.bounds.bottom;
  line.baseline = metrics.baseline;
  line.ascent = metrics.baseline - content.bounds.top;
  line.descent = content.bounds.bottom - metrics.baseline;
  line.start_char = range.start;
  line.end_char = range.end;
  status = textra_text_line_is_last_line_in_paragraph(
      region, index, &line.last_line_in_paragraph);
  if (status == TEXTRA_STATUS_OK) *out = line;
  return status;
}
}  // namespace lynx::animax::textra_capi
#endif  // ANIMAX_SRC_LAYER_TEXTRA_TEXTRA_LINE_METRICS_H_
