// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/layer/textra/text_content_layout_context.h"

#include <algorithm>
#include <cmath>

#include "base/include/string/string_utils.h"
#include "src/content/path/path_util.h"
#include "src/layer/text_content_data_source.h"
#include "src/layer/text_layer.h"
#include "src/layer/textra/font_asset_manager_textra.h"
#include "src/model/value/document_data.h"
#include "src/resource/asset/font_asset.h"

namespace lynx {
namespace animax {
namespace {
using TTHorizontalAlignment = textra_horizontal_alignment_t;
TTHorizontalAlignment ToHorizontalAlignment(
    DocumentJustification justification) {
  switch (justification) {
    case DocumentJustification::kLeftAlign:
      return TEXTRA_HORIZONTAL_ALIGNMENT_LEFT;
    case DocumentJustification::kRightAlign:
      return TEXTRA_HORIZONTAL_ALIGNMENT_RIGHT;
    case DocumentJustification::kCenter:
      return TEXTRA_HORIZONTAL_ALIGNMENT_CENTER;
    case DocumentJustification::kJustifyWithLastLineLeft:
    case DocumentJustification::kJustifyWithLastLineRight:
    case DocumentJustification::kJustifyWithLastLineCenter:
    case DocumentJustification::kJustifyWithLastLineFull:
      return TEXTRA_HORIZONTAL_ALIGNMENT_JUSTIFY;
    default:
      return TEXTRA_HORIZONTAL_ALIGNMENT_LEFT;
  }
}

bool ConfigureRangeStyle(const TextContentDataSource::RangeStyle& range_style,
                         const DocumentData& document_data,
                         const skity::Paint& paint, int32_t layer_alpha,
                         textra_style_t* style_for_range) {
  if (!range_style.HasStyle()) {
    return false;
  }

  if (range_style.skew != 0.f) {
    if (!CheckTextra(textra_style_set_text_skew(
            style_for_range,
            -std::tan(PathUtil::ToRadians(range_style.skew))))) {
      return false;
    }
  }

  if (range_style.color.IsEmpty() && range_style.stroke_color.IsEmpty() &&
      range_style.stroke_width == 0.f) {
    // Skew-only ranges still need ApplyStyleInRange, but do not need a painter.
    return true;
  }

  auto range_paint = std::make_unique<skity::Paint>(paint);
  auto layer_alpha_factor = std::clamp(layer_alpha / 255.f, 0.f, 1.f);
  const bool range_has_fill = !range_style.color.IsEmpty();
  const bool range_has_stroke =
      !range_style.stroke_color.IsEmpty() || range_style.stroke_width != 0.f;
  if (range_has_fill) {
    auto alpha =
        std::clamp(range_style.color.GetA() * layer_alpha_factor, 0.f, 255.f);
    range_paint->SetFillColor(skity::ColorSetARGB(
        alpha, range_style.color.GetR(), range_style.color.GetG(),
        range_style.color.GetB()));
  }

  if (range_has_stroke) {
    auto stroke_color = !range_style.stroke_color.IsEmpty()
                            ? range_style.stroke_color
                            : Color(document_data.GetStrokeColor());
    const float requested_width = range_style.stroke_width != 0.f
                                      ? range_style.stroke_width
                                      : document_data.GetStrokeWidth();
    // Match the legacy stroke setter's nonnegative width before calling Textra.
    const float stroke_width =
        std::isfinite(requested_width) ? std::max(0.f, requested_width) : 0.f;
    auto stroke_alpha =
        std::clamp(stroke_color.GetA() * layer_alpha_factor, 0.f, 255.f);
    range_paint->SetStrokeColor(
        skity::ColorSetARGB(stroke_alpha, stroke_color.GetR(),
                            stroke_color.GetG(), stroke_color.GetB()));
    range_paint->SetStrokeWidth(stroke_width);
    if (!CheckTextra(textra_style_set_text_stroke(
            style_for_range, stroke_color.GetInt(), stroke_width))) {
      return false;
    }
  }

  const auto base_style = range_paint->GetStyle();
  const bool base_has_fill = base_style != skity::Paint::kStroke_Style;
  const bool base_has_stroke = base_style != skity::Paint::kFill_Style;
  const bool should_draw_fill = base_has_fill || range_has_fill;
  const bool should_draw_stroke = base_has_stroke || range_has_stroke;
  if (should_draw_fill && should_draw_stroke) {
    range_paint->SetStyle(document_data.GetStrokeOverfill()
                              ? skity::Paint::kStrokeAndFill_Style
                              : skity::Paint::kStrokeThenFill_Style);
  } else if (should_draw_stroke) {
    range_paint->SetStyle(skity::Paint::kStroke_Style);
  } else {
    range_paint->SetStyle(skity::Paint::kFill_Style);
  }

  return CheckTextra(lynx::animax::textra_capi::SetSkityForegroundPaint(
      style_for_range, *range_paint));
}
}  // namespace

textra_capi::Layout TextContentLayoutContext::CreateLayoutEngine(
    TextraFontCollection& font_collection) {
  auto system = font_collection.CreateSystemFontSource();
  if (!system.Get()) return {};
  auto asset_options = font_collection.AssetFontOptions();
  textra_text_layout_options_t options{};
  options.struct_size = sizeof(options);
  options.backend =
      textra_get_self_rendering_backend(TEXTRA_RENDERING_BACKEND_SKITY);
  options.default_font_manager = system.Get();
  options.asset_font_manager = &asset_options;
  const auto default_family = font_collection.DefaultSystemFontFamily();
  options.default_font_family = default_family.data();
  options.default_font_family_length = default_family.size();
  textra_capi::Layout engine;
  if (CheckTextra(textra_capi::CreateHandle(engine, textra_text_layout_create,
                                            &options))) {
    system.Adopt();
  }
  return engine;
}

bool TextContentLayoutContext::Layout(const TextContentDataSource& data_source,
                                      const skity::Paint& paint,
                                      int32_t layer_alpha) {
  auto& document_data = data_source.GetDocumentData();
  auto* box_size = document_data.GetBoxSize();
  const auto box_width =
      (box_size && !box_size->IsEmpty()) ? box_size->GetX() : 0.f;
  const auto box_height =
      (box_size && !box_size->IsEmpty()) ? box_size->GetY() : 0.f;
  const bool is_box_mode = box_width > 0 && box_height > 0;

  if (!engine_) {
    auto* fonts =
        static_cast<TextraFontCollection*>(data_source.GetFontMgrCollection());
    if (!fonts) return false;
    engine_ = CreateLayoutEngine(*fonts);
    if (!engine_) return false;
  }

  lynx::animax::textra_capi::Paragraph paragraph;
  lynx::animax::textra_capi::ParagraphStyle paragraph_style;
  lynx::animax::textra_capi::Style style;
  lynx::animax::textra_capi::FontDescriptor descriptor;
  lynx::animax::textra_capi::Context context;
  lynx::animax::textra_capi::Region region;
  textra_paragraph_options_t paragraph_options{};
  paragraph_options.struct_size = sizeof(paragraph_options);
  auto name = data_source.GetFontName();
  textra_font_style_t font_style{400, 5, TEXTRA_FONT_SLANT_UPRIGHT};
  auto* font_asset = data_source.GetFontAsset();
  if (font_asset && font_asset->GetFont()) {
    const auto& native_style = font_asset->GetFont()->GetFontStyle();
    font_style = {native_style.weight(),
                  static_cast<uint32_t>(native_style.width()),
                  static_cast<textra_font_slant_t>(native_style.slant())};
  }
  const float line_height = document_data.GetLineHeight();
  // A negative line height cannot be represented by Textra's C API. Leave
  // the paragraph's default line spacing so the text remains readable.
  const bool has_exact_line_height =
      std::isfinite(line_height) && line_height >= 0.f;
  const float text_size = data_source.GetTextSize();
  constexpr float kTrackingScale = 100.f;
  const auto& text = document_data.GetText();
  if (!CheckTextra(lynx::animax::textra_capi::CreateHandle(
          paragraph, textra_paragraph_create, &paragraph_options)) ||
      !CheckTextra(lynx::animax::textra_capi::CreateHandle(
          paragraph_style, textra_paragraph_style_create)) ||
      !CheckTextra(textra_paragraph_style_set_horizontal_alignment(
          paragraph_style.get(),
          ToHorizontalAlignment(document_data.GetJustification()))) ||
      (has_exact_line_height &&
       !CheckTextra(textra_paragraph_style_set_line_height(
           paragraph_style.get(), line_height,
           TEXTRA_LINE_HEIGHT_RULE_EXACT))) ||
      !CheckTextra(textra_paragraph_style_set_vertical_alignment(
          paragraph_style.get(), TEXTRA_VERTICAL_ALIGNMENT_TOP)) ||
      !CheckTextra(textra_paragraph_style_set_line_height_override(
          paragraph_style.get(), has_exact_line_height)) ||
      !CheckTextra(textra_paragraph_set_paragraph_style(
          paragraph.get(), paragraph_style.get())) ||
      !CheckTextra(lynx::animax::textra_capi::CreateHandle(
          style, textra_style_create)) ||
      !CheckTextra(textra_style_set_letter_spacing(
          style.get(),
          data_source.GetTracking() * text_size / kTrackingScale)) ||
      !CheckTextra(lynx::animax::textra_capi::CreateHandle(
          descriptor, textra_font_descriptor_create)) ||
      (!name.empty() &&
       !CheckTextra(textra_font_descriptor_add_family(
           descriptor.get(), name.data(), name.size(), true))) ||
      !CheckTextra(textra_font_descriptor_set_font_style(descriptor.get(),
                                                         &font_style)) ||
      !CheckTextra(
          textra_style_set_font_descriptor(style.get(), descriptor.get())) ||
      !CheckTextra(textra_style_set_text_size(style.get(), text_size)) ||
      !CheckTextra(lynx::animax::textra_capi::SetSkityForegroundPaint(
          style.get(), paint)) ||
      !CheckTextra(textra_paragraph_add_text_run(paragraph.get(), style.get(),
                                                 text.data(), text.size()))) {
    return false;
  }
  uint32_t text_length = 0;
  if (!CheckTextra(
          textra_paragraph_get_char_count(paragraph.get(), &text_length)))
    return false;
  for (const auto& range :
       data_source.GetRangeAnimatorPropertyList(text_length)) {
    if (!range.HasStyle()) continue;
    lynx::animax::textra_capi::Style range_style;
    textra_text_range_t characters{static_cast<uint32_t>(range.segment_start),
                                   static_cast<uint32_t>(range.segment_end)};
    if (!CheckTextra(lynx::animax::textra_capi::CreateHandle(
            range_style, textra_style_create)) ||
        !ConfigureRangeStyle(range, document_data, paint, layer_alpha,
                             range_style.get()) ||
        !CheckTextra(textra_paragraph_apply_style(
            paragraph.get(), range_style.get(), &characters))) {
      return false;
    }
  }
  textra_layout_region_options_t options{};
  options.struct_size = sizeof(options);
  options.width = is_box_mode ? std::min(box_width, TEXTRA_LAYOUT_MAX_EXTENT)
                              : TEXTRA_LAYOUT_MAX_EXTENT;
  options.height = is_box_mode ? std::min(box_height, TEXTRA_LAYOUT_MAX_EXTENT)
                               : TEXTRA_LAYOUT_MAX_EXTENT;
  options.width_mode = options.height_mode =
      is_box_mode ? TEXTRA_LAYOUT_MODE_DEFINITE : TEXTRA_LAYOUT_MODE_AT_MOST;
  if (!CheckTextra(lynx::animax::textra_capi::CreateHandle(
          context, textra_text_context_create)) ||
      !CheckTextra(lynx::animax::textra_capi::CreateHandle(
          region, textra_layout_region_create, &options)))
    return false;
  textra_layout_flow_t flow{};
  if (!CheckTextra(textra_text_layout_layout(
          engine_.get(), paragraph.get(), region.get(), context.get(), &flow)))
    return false;
  // Keep the last successful layout until the replacement is ready.
  layout_region_ = std::move(region);
  paragraph_ = std::move(paragraph);
  is_box_mode_ = is_box_mode;
  glyph_bounds_.reset();
  return true;
}

bool TextContentLayoutContext::GetRawGlyphBounds(RectF& out_bounds) {
  if (glyph_bounds_) {
    out_bounds = *glyph_bounds_;
    return true;
  }
  auto* region = GetLayoutRegion();
  if (!region) {
    return false;
  }
  RectF glyphs;
  textra_layout_region_metrics_t metrics{};
  metrics.struct_size = sizeof(metrics);
  if (!CheckTextra(textra_layout_region_get_metrics(region, &metrics))) {
    return false;
  }
  for (uint32_t i = 0; i < metrics.line_count; ++i) {
    // The C API already reports tight bounds relative to the region.
    textra_rect_t rect{};
    if (!CheckTextra(textra_text_line_get_bounds(region, i, nullptr,
                                                 TEXTRA_TRUE, &rect))) {
      return false;
    }
    glyphs.Union(rect.left, rect.top, rect.right, rect.bottom);
  }
  if (glyphs.IsEmpty() && metrics.line_count != 0) {
    return false;
  }
  glyph_bounds_ = glyphs;
  out_bounds = glyphs;
  return true;
}

}  // namespace animax
}  // namespace lynx
