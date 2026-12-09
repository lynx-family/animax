// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/layer/textra/text_gradient_skity_canvas_helper.h"

#include <skity/c/skity_glyph.h>
#include <skity/c/skity_mask_filter.h>

#include <memory>
#include <skity/effect/shader.hpp>
#include <vector>

namespace lynx::animax {
namespace {
using Paint =
    lynx::animax::textra_capi::Handle<skity_paint_s, skity_paint_destroy>;
using Font =
    lynx::animax::textra_capi::Handle<skity_font_s, skity_font_destroy>;
using Blob = lynx::animax::textra_capi::Handle<skity_text_blob_s,
                                               skity_text_blob_destroy>;
using Shader =
    lynx::animax::textra_capi::Handle<skity_shader_s, skity_shader_destroy>;

bool HasColorGlyphs(skity_font font, uint32_t count, const uint16_t* glyphs) {
  auto face = skity_font_get_typeface(font);
  const bool color = skity_typeface_contains_color_table(face);
  skity_typeface_destroy(face);
  if (color) return true;
  std::vector<skity_glyph_data> data(count);
  skity_font_load_glyph_metrics(font, glyphs, count, data.data());
  for (auto glyph : data) {
    skity_glyph_format format;
    if (skity_glyph_data_get_format(glyph, &format) &&
        format != SKITY_GLYPH_FORMAT_A8)
      return true;
  }
  return false;
}

void DrawTextBlobPass(skity_canvas canvas, skity_text_blob blob, float x,
                      float y, skity_paint paint, const textra_paint_t* source,
                      bool shadows) {
  if (shadows) {
    uint32_t count = 0;
    const auto* values = textra_paint_get_shadows(source, &count);
    Paint shadow(skity_paint_clone(paint));
    for (uint32_t index = 0; index < count; ++index) {
      const auto& value = values[index];
      skity_paint_set_color(shadow.get(), value.argb);
      if (value.blur_radius != 0) {
        auto filter = skity_mask_filter_create_blur(SKITY_BLUR_STYLE_NORMAL,
                                                    value.blur_radius);
        skity_paint_set_mask_filter(shadow.get(), filter);
        skity_mask_filter_destroy(filter);
      }
      skity_canvas_draw_text_blob(canvas, blob, x + value.offset_x,
                                  y + value.offset_y, shadow.get());
    }
  }
  skity_canvas_draw_text_blob(canvas, blob, x, y, paint);
}
}  // namespace

TextGradientSkityCanvasHelper::TextGradientSkityCanvasHelper(
    skity::Canvas* canvas,
    const std::vector<std::shared_ptr<skity::Shader>>& shaders,
    uint8_t gradient_alpha)
    : bridge_(skity_canvas_from_native(canvas)),
      gradient_alpha_(gradient_alpha) {
  textra_canvas_options_t options{};
  options.struct_size = sizeof(options);
  options.native_canvas = bridge_;
  if (CheckTextra(textra_skity_canvas_callbacks_initialize(&options)))
    native_ = options.callbacks;
  callbacks_.struct_size = sizeof(callbacks_);
  callbacks_.version = TEXTRA_ABI_VERSION;
  callbacks_.start_paint = &Forward<&textra_backend_canvas_api_t::start_paint>;
  callbacks_.end_paint = &Forward<&textra_backend_canvas_api_t::end_paint>;
  callbacks_.save = &Forward<&textra_backend_canvas_api_t::save>;
  callbacks_.restore = &Forward<&textra_backend_canvas_api_t::restore>;
  callbacks_.translate = &Forward<&textra_backend_canvas_api_t::translate>;
  callbacks_.scale = &Forward<&textra_backend_canvas_api_t::scale>;
  callbacks_.rotate = &Forward<&textra_backend_canvas_api_t::rotate>;
  callbacks_.skew = &Forward<&textra_backend_canvas_api_t::skew>;
  callbacks_.clip_rect = &Forward<&textra_backend_canvas_api_t::clip_rect>;
  callbacks_.clear = &Forward<&textra_backend_canvas_api_t::clear>;
  callbacks_.clear_rect = &Forward<&textra_backend_canvas_api_t::clear_rect>;
  callbacks_.fill_rect = &Forward<&textra_backend_canvas_api_t::fill_rect>;
  callbacks_.draw_color = &Forward<&textra_backend_canvas_api_t::draw_color>;
  callbacks_.draw_line = &Forward<&textra_backend_canvas_api_t::draw_line>;
  callbacks_.draw_rect = &Forward<&textra_backend_canvas_api_t::draw_rect>;
  callbacks_.draw_oval = &Forward<&textra_backend_canvas_api_t::draw_oval>;
  callbacks_.draw_circle = &Forward<&textra_backend_canvas_api_t::draw_circle>;
  callbacks_.draw_arc = &Forward<&textra_backend_canvas_api_t::draw_arc>;
  callbacks_.draw_path = &Forward<&textra_backend_canvas_api_t::draw_path>;
  callbacks_.draw_arc_to = &Forward<&textra_backend_canvas_api_t::draw_arc_to>;
  callbacks_.draw_text = &Forward<&textra_backend_canvas_api_t::draw_text>;
  callbacks_.draw_image = &Forward<&textra_backend_canvas_api_t::draw_image>;
  callbacks_.draw_image_rect =
      &Forward<&textra_backend_canvas_api_t::draw_image_rect>;
  callbacks_.draw_round_rect =
      &Forward<&textra_backend_canvas_api_t::draw_round_rect>;
  callbacks_.draw_glyphs = [](void* value, const textra_font_t* font,
                              uint32_t count, const uint16_t* glyphs,
                              textra_write_direction_t direction, float x,
                              float y, const float* px, const float* py,
                              const textra_paint_t* paint) {
    return static_cast<TextGradientSkityCanvasHelper*>(value)->DrawGlyphs(
        font, count, glyphs, direction, x, y, px, py, paint);
  };
  for (const auto& shader : shaders) {
    if (shader) shaders_.push_back(shader);
  }
}

TextGradientSkityCanvasHelper::~TextGradientSkityCanvasHelper() {
  skity_canvas_destroy(bridge_);
}

textra_canvas_options_t TextGradientSkityCanvasHelper::GetCanvasOptions() {
  textra_canvas_options_t options{};
  options.struct_size = sizeof(options);
  options.backend =
      textra_get_self_rendering_backend(TEXTRA_RENDERING_BACKEND_SKITY);
  options.native_canvas = native_ ? this : nullptr;
  options.callbacks = &callbacks_;
  return options;
}

textra_status_t TextGradientSkityCanvasHelper::DrawGlyphs(
    const textra_font_t* font, uint32_t count, const uint16_t* glyphs,
    textra_write_direction_t direction, float origin_x, float origin_y,
    const float* x, const float* y, const textra_paint_t* painter) {
  if (!native_) return TEXTRA_STATUS_INVALID_ARGUMENT;
  void* host = nullptr;
  auto status = textra_paint_get_host_object(painter, &host);
  if (status != TEXTRA_STATUS_OK) return status;
  // AnimaX supplies its full native material through HostPaint. Other draws
  // keep the platform adapter's standard color/gradient handling.
  if (!host || shaders_.empty() || count == 0)
    return native_->draw_glyphs(bridge_, font, count, glyphs, direction,
                                origin_x, origin_y, x, y, painter);
  Paint source(skity_paint_clone(static_cast<skity_paint>(host)));
  if (!source) return TEXTRA_STATUS_OUT_OF_MEMORY;
  const auto style = skity_paint_get_style(source.get());
  if (style != SKITY_PAINT_STYLE_FILL &&
      style != SKITY_PAINT_STYLE_STROKE_AND_FILL &&
      style != SKITY_PAINT_STYLE_STROKE_THEN_FILL)
    return native_->draw_glyphs(bridge_, font, count, glyphs, direction,
                                origin_x, origin_y, x, y, painter);
  Font drawing_font(skity_font_clone(static_cast<skity_font>(
      const_cast<void*>(textra_font_get_native_font(font)))));
  if (!drawing_font) return TEXTRA_STATUS_OUT_OF_MEMORY;
  if (HasColorGlyphs(drawing_font.get(), count, glyphs))
    return native_->draw_glyphs(bridge_, font, count, glyphs, direction,
                                origin_x, origin_y, x, y, painter);
  textra_bool_t bold = TEXTRA_FALSE, italic = TEXTRA_FALSE;
  float skew = 0;
  textra_paint_get_fake_bold(painter, &bold);
  textra_paint_get_fake_italic(painter, &italic);
  textra_paint_get_text_skew(painter, &skew);
  skity_font_set_hinting(drawing_font.get(), SKITY_FONT_HINTING_SLIGHT);
  skity_font_set_embolden(drawing_font.get(), bold);
  skity_font_set_skew_x(drawing_font.get(), (italic ? -0.25f : 0.f) + skew);
  std::vector<float> position_y(count);
  for (uint32_t i = 0; i < count; ++i) position_y[i] = -y[i];
  Blob blob(skity_text_blob_create_from_glyphs(drawing_font.get(), glyphs, x,
                                               position_y.data(), count));
  if (!blob) return TEXTRA_STATUS_OUT_OF_MEMORY;
  skity_paint_set_text_size(source.get(), textra_font_get_size(font));
  Paint base(skity_paint_clone(source.get()));
  skity_paint_set_shader(base.get(), nullptr);
  if (style == SKITY_PAINT_STYLE_STROKE_AND_FILL)
    skity_paint_set_style(base.get(), SKITY_PAINT_STYLE_FILL);
  DrawTextBlobPass(bridge_, blob.get(), origin_x, origin_y, base.get(), painter,
                   true);
  for (auto it = shaders_.rbegin(); it != shaders_.rend(); ++it) {
    skity::Paint material;
    material.SetShader(*it);
    Paint bridge(skity_paint_from_native(&material));
    Shader shader(skity_paint_get_shader(bridge.get()));
    Paint gradient(skity_paint_clone(source.get()));
    skity_paint_set_style(gradient.get(), SKITY_PAINT_STYLE_FILL);
    skity_paint_set_alpha(gradient.get(), gradient_alpha_);
    skity_paint_set_shader(gradient.get(), shader.get());
    DrawTextBlobPass(bridge_, blob.get(), origin_x, origin_y, gradient.get(),
                     painter, false);
  }
  if (style == SKITY_PAINT_STYLE_STROKE_AND_FILL) {
    Paint stroke(skity_paint_clone(source.get()));
    skity_paint_set_style(stroke.get(), SKITY_PAINT_STYLE_STROKE);
    skity_paint_set_shader(stroke.get(), nullptr);
    DrawTextBlobPass(bridge_, blob.get(), origin_x, origin_y, stroke.get(),
                     painter, false);
  }
  return TEXTRA_STATUS_OK;
}

}  // namespace lynx::animax
