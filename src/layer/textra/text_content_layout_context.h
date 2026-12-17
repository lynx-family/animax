// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_LAYER_TEXTRA_TEXT_CONTENT_LAYOUT_CONTEXT_H_
#define ANIMAX_SRC_LAYER_TEXTRA_TEXT_CONTENT_LAYOUT_CONTEXT_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "src/layer/textra/textra_include.h"
#include "src/model/rect_model.h"

namespace lynx {
namespace animax {
class TextContentDataSource;
class TextraFontCollection;
class TextContentLayoutContext {
 public:
  static textra_capi::Layout CreateLayoutEngine(
      TextraFontCollection& font_collection);

  bool Layout(const TextContentDataSource& data_source,
              const skity::Paint& paint, int32_t layer_alpha = 255);
  textra_layout_region_t* GetLayoutRegion() const {
    return layout_region_.get();
  }
  bool GetRawGlyphBounds(RectF& out_bounds);
  bool IsBoxMode() const { return is_box_mode_; }

 private:
  // Destroy the region and paragraph before the engine they reference.
  textra_capi::Layout engine_;
  lynx::animax::textra_capi::Paragraph paragraph_;
  lynx::animax::textra_capi::Region layout_region_;
  std::optional<RectF> glyph_bounds_;
  bool is_box_mode_ = false;
};

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_LAYER_TEXTRA_TEXT_CONTENT_LAYOUT_CONTEXT_H_
