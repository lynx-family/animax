// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/layer/textra/text_content_textra.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>
#include <vector>

#include "skity/graphic/paint.hpp"
#include "src/base/log/log.h"
#include "src/layer/text_gradient_helper.h"
#include "src/layer/textra/text_content_layout_context.h"
#include "src/layer/textra/text_gradient_skity_canvas_helper.h"
#include "src/model/value/document_data.h"
#include "src/resource/asset/font_asset.h"

namespace lynx {
namespace animax {

TextContentTextra::TextContentTextra(const TextContentDataSource& data_source)
    : data_source_(data_source), paint_(std::make_unique<Paint>()) {}

TextContentTextra::~TextContentTextra() = default;

// Bodymovin exports boxed-text ps.y with the Lottie font ascent removed, then
// restores that ascent when positioning the first baseline. Textra positions
// the first baseline using the runtime typeface ascent instead. Compensate for
// the difference so drawing and bounds preserve the exported Lottie baseline.
float TextContentTextra::GetBoxBaselineOffset() const {
  if (!layout_context_) {
    return 0.f;
  }

  auto* layout_region = layout_context_->GetLayoutRegion();
  lynx::animax::textra_capi::LineMetrics first_line{};

  auto* font_asset = data_source_.GetFontAsset();
  if (!layout_region || !font_asset ||
      lynx::animax::textra_capi::ReadLineMetrics(
          layout_region, 0, &first_line) != TEXTRA_STATUS_OK) {
    return 0.f;
  }

  constexpr float kFontAscentScale = 100.f;
  const float lottie_ascent = font_asset->Model().ascent *
                              data_source_.GetTextSize() / kFontAscentScale;
  if (!std::isfinite(lottie_ascent) || lottie_ascent <= 0.f) {
    return 0.f;
  }

  return lottie_ascent - first_line.ascent;
}

void TextContentTextra::UpdateLayoutIfNeeded(int32_t alpha) {
  if (!layout_context_) {
    layout_context_ = std::make_unique<TextContentLayoutContext>();
  }
  auto font_name = data_source_.GetFontName();
  // Static text can already have a layout made with a fallback font. Its
  // revision-bearing font name changes when the requested data arrives.
  if (!layout_context_->GetLayoutRegion() ||
      !data_source_.GetLayoutOnlyOnce() || font_name != layout_font_name_) {
    ConfigurePlatformPainter(data_source_, alpha);
    if (!layout_context_->Layout(data_source_, paint_->GetPaint(), alpha)) {
      return;
    }
    gradient_shaders_.clear();
    gradient_shaders_initialized_ = false;
    layout_font_name_ = std::move(font_name);
    layout_alpha_ = alpha;
  }
}

void TextContentTextra::Draw(Canvas& canvas, int32_t alpha) {
  UpdateLayoutIfNeeded(alpha);
  auto* layout_region = layout_context_->GetLayoutRegion();
  if (!layout_region) return;

  // Offset by the box position
  auto& document_data = data_source_.GetDocumentData();
  auto* box_position = document_data.GetBoxPosition();
  if (box_position && !box_position->IsEmpty()) {
    canvas.Translate(box_position->GetX(), box_position->GetY());
  }

  // The baseline shift impacts the entire text for now.
  // Therefore, we use the translateY to achieve the same effect.
  auto baseline_shift = document_data.GetBaselineShift();
  if (baseline_shift != 0) {
    canvas.Translate(0, -baseline_shift);
  }

  textra_layout_region_metrics_t metrics{};
  metrics.struct_size = sizeof(metrics);
  if (!CheckTextra(textra_layout_region_get_metrics(layout_region, &metrics))) {
    return;
  }
  float origin_left = 0.f;
  float origin_width = metrics.width;
  float origin_height = metrics.height;
  if (layout_context_->IsBoxMode()) {
    canvas.Translate(0, GetBoxBaselineOffset());

    auto* box_size = document_data.GetBoxSize();
    if (box_size && !box_size->IsEmpty()) {
      origin_width = box_size->GetX();
      origin_height = box_size->GetY();
    }
  } else {
    constexpr float width = TEXTRA_LAYOUT_MAX_EXTENT;
    switch (document_data.GetJustification()) {
      case DocumentJustification::kRightAlign:
        canvas.Translate(-width, 0);
        origin_left = width - origin_width;
        break;
      case DocumentJustification::kCenter:
        canvas.Translate(-width / 2, 0);
        origin_left = (width - origin_width) / 2;
        break;
      default:
        break;
    }
    lynx::animax::textra_capi::LineMetrics first_line{};

    if (lynx::animax::textra_capi::ReadLineMetrics(
            layout_region, 0, &first_line) == TEXTRA_STATUS_OK) {
      canvas.Translate(0, -first_line.ascent);
    }
  }

  const auto* text_gradient_model =
      layer_ ? layer_->GetLayerModel().GetTextGradientModel() : nullptr;
  const bool has_gradient = text_gradient_model != nullptr &&
                            !text_gradient_model->GetItems().empty();

  // A SaveLayer is required to fully preserve complex opacity composition
  // across multiple translucent gradient passes. Avoid it here because Textra
  // bounds can be inaccurate for some exported fonts and synthetic italic or
  // bold styles, and an offscreen layer adds memory and compositing overhead.
  if (has_gradient) {
    if (!gradient_shaders_initialized_) {
      gradient_shaders_.clear();
      for (const auto& item : text_gradient_model->GetItems()) {
        auto shader = MakeTextGradientShader(*item, origin_width, origin_height,
                                             origin_left, 0.f);
        if (shader && shader->GetShader()) {
          gradient_shaders_.push_back(shader->GetShader());
        }
      }
      gradient_shaders_initialized_ = true;
    }
  }

  // An empty shader list follows the ordinary single-pass callback path.
  TextGradientSkityCanvasHelper helper(
      canvas.GetSkityCanvas(), gradient_shaders_,
      static_cast<uint8_t>(std::clamp(alpha, 0, 255)));
  auto canvas_options = helper.GetCanvasOptions();
  textra_layout_drawer_options_t options{};
  options.struct_size = sizeof(options);
  options.canvas = &canvas_options;
  lynx::animax::textra_capi::Drawer drawer;
  if (!CheckTextra(lynx::animax::textra_capi::CreateHandle(
          drawer, textra_layout_drawer_create, &options)))
    return;
  CheckTextra(textra_layout_drawer_draw_region(drawer.get(), layout_region));
}

bool TextContentTextra::GetRect(RectF& out_rect) {
  return GetRectInternal(out_rect, false);
}

bool TextContentTextra::GetRenderBounds(RectF& out_rect) {
  return GetRectInternal(out_rect, true);
}

bool TextContentTextra::GetRectInternal(RectF& out_rect, bool include_glyphs) {
  if (!layout_context_ || !layout_context_->GetLayoutRegion()) {
    return false;
  }

  if (layout_font_name_ != data_source_.GetFontName()) {
    UpdateLayoutIfNeeded(layout_alpha_);
  }

  auto& document_data = data_source_.GetDocumentData();
  double x = 0, y = 0, w = 0, h = 0;
  if (layout_context_->IsBoxMode()) {
    auto* box_position = document_data.GetBoxPosition();
    if (box_position && !box_position->IsEmpty()) {
      x = box_position->GetX();
      y = box_position->GetY();
    }
    y += GetBoxBaselineOffset();
    auto* box_size = document_data.GetBoxSize();
    if (box_size && !box_size->IsEmpty()) {
      w = box_size->GetX();
      h = box_size->GetY();
    }
  } else {
    auto* layout_region = layout_context_->GetLayoutRegion();
    textra_layout_region_metrics_t metrics{};
    metrics.struct_size = sizeof(metrics);
    if (!CheckTextra(
            textra_layout_region_get_metrics(layout_region, &metrics))) {
      return false;
    }
    w = metrics.width;
    h = metrics.height;
    switch (document_data.GetJustification()) {
      case DocumentJustification::kRightAlign:
        x = -w;
        break;
      case DocumentJustification::kCenter:
        x = -w / 2;
        break;
      default:
        break;
    }
    lynx::animax::textra_capi::LineMetrics first_line{};

    if (lynx::animax::textra_capi::ReadLineMetrics(
            layout_region, 0, &first_line) == TEXTRA_STATUS_OK) {
      y = -first_line.ascent;
    }
  }
  y -= document_data.GetBaselineShift();

  out_rect.Set(x, y, x + w, y + h);
  if (include_glyphs) {
    RectF glyph_bounds;
    if (GetGlyphBounds(document_data, out_rect, glyph_bounds)) {
      out_rect.Union(glyph_bounds);
    }
  }
  return true;
}

bool TextContentTextra::GetGlyphBounds(const DocumentData& doc,
                                       const RectF& layout_bounds,
                                       RectF& out_bounds) const {
  RectF glyphs;
  if (!layout_context_->GetRawGlyphBounds(glyphs)) {
    return false;
  }
  if (glyphs.IsEmpty()) {
    out_bounds.Set(glyphs);
    return true;
  }
  // Match Draw's origin. Point text is aligned in the full layout region.
  float x = layout_bounds.GetLeft();
  float y = layout_bounds.GetTop();
  if (!layout_context_->IsBoxMode()) {
    const float max_width = TEXTRA_LAYOUT_MAX_EXTENT;
    const auto* pos = doc.GetBoxPosition();
    x = 0.f;
    if (pos && !pos->IsEmpty()) {
      x = pos->GetX();
      y += pos->GetY();
    }
    if (doc.GetJustification() == DocumentJustification::kRightAlign) {
      x -= max_width;
    } else if (doc.GetJustification() == DocumentJustification::kCenter) {
      x -= max_width / 2;
    }
  }
  // Include miter joins, which can extend beyond half the stroke width.
  const auto ink = paint_->GetPaint().ComputeFastBounds(
      skity::Rect::MakeLTRB(glyphs.GetLeft(), glyphs.GetTop(),
                            glyphs.GetRight(), glyphs.GetBottom()));
  out_bounds.Set(x + ink.Left(), y + ink.Top(), x + ink.Right(),
                 y + ink.Bottom());
  return true;
}

void TextContentTextra::ConfigurePlatformPainter(
    const TextContentDataSource& data_source, int32_t alpha) {
  // anti-aliasing default to true
  paint_->SetAntiAlias(true);

  auto& document_data = data_source.GetDocumentData();
  // fill color
  Color fill_color = Color(document_data.GetColor());
  fill_color.SetA(alpha * fill_color.GetA() / 255);
  paint_->SetFillColor(fill_color);

  float width = document_data.GetStrokeWidth();
  // stroke color and stroke width
  if (width > 0) {
    Color stroke_color = Color(document_data.GetStrokeColor());
    stroke_color.SetA(alpha * stroke_color.GetA() / 255);
    paint_->SetStrokeColor(stroke_color);
    paint_->SetStrokeWidth(width);
    // stroke overfill
    paint_->SetStyle(document_data.GetStrokeOverfill()
                         ? PaintStyle::kFillAddStroke
                         : PaintStyle::kStrokeThenFill);
  } else {
    paint_->SetStyle(PaintStyle::kFill);
  }

  if (layer_) {
    layer_->ApplyEffects(*paint_);
  }
}

}  // namespace animax
}  // namespace lynx
