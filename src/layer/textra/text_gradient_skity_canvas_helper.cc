// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/layer/textra/text_gradient_skity_canvas_helper.h"

#include <algorithm>
#include <skity/effect/mask_filter.hpp>
#include <skity/effect/shader.hpp>
#include <skity/graphic/path_builder.hpp>
#include <skity/skity.hpp>
#include <skity/text/glyph.hpp>
#include <skity/text/text_blob.hpp>

namespace lynx::animax {
namespace {

std::shared_ptr<skity::Shader> MakeSkityGradient(
    const textra_resolved_gradient_t &fill) {
  std::vector<skity::Vec4> colors;
  for (uint32_t i = 0; i < fill.stop_count; ++i) {
    auto color = fill.colors[i];
    colors.push_back({((color >> 16) & 255) / 255.f,
                      ((color >> 8) & 255) / 255.f, (color & 255) / 255.f,
                      (color >> 24) / 255.f});
  }
  auto count = static_cast<int>(colors.size());
  switch (fill.type) {
    case TEXTRA_GRADIENT_TYPE_LINEAR: {
      skity::Point points[]{{fill.start.x, fill.start.y, 0, 1},
                            {fill.end.x, fill.end.y, 0, 1}};
      return skity::Shader::MakeLinear(points, colors.data(), fill.positions,
                                       count);
    }
    case TEXTRA_GRADIENT_TYPE_RADIAL: {
      float ratio = fill.radius_x == 0 || fill.radius_y == 0
                        ? 1
                        : fill.radius_x / fill.radius_y;
      auto shader = skity::Shader::MakeRadial(
          {fill.center.x, fill.center.y, 0, 1}, std::max(fill.radius_x, 1.f),
          colors.data(), fill.positions, count);
      if (shader && ratio != 1) {
        shader->SetLocalMatrix(
            skity::Matrix::Translate(fill.center.x, fill.center.y) *
            skity::Matrix::Scale(1, 1 / ratio) *
            skity::Matrix::Translate(-fill.center.x, -fill.center.y));
      }
      return shader;
    }
    case TEXTRA_GRADIENT_TYPE_CONIC: {
      auto shader = skity::Shader::MakeSweep(fill.center.x, fill.center.y, 0,
                                             360, colors.data(), fill.positions,
                                             count, skity::TileMode::kClamp, 0);
      if (shader)
        shader->SetLocalMatrix(skity::Matrix::RotateDeg(
            fill.start_angle - 90, skity::Vec2(fill.center.x, fill.center.y)));
      return shader;
    }
    default:
      return nullptr;
  }
}

const skity::Paint *HostPaint(const textra_paint_t *source) {
  void *object = nullptr;
  textra_paint_get_host_object(source, &object);
  return static_cast<const skity::Paint *>(object);
}

skity::Paint MakePaint(const textra_paint_t *source) {
  const auto *host = HostPaint(source);
  skity::Paint paint = host ? *host : skity::Paint{};
  float size = 0;
  textra_paint_get_text_size(source, &size);
  paint.SetTextSize(size);
  textra_paint_cap_t cap = TEXTRA_PAINT_CAP_BUTT;
  textra_paint_get_cap(source, &cap);
  if (!host || cap) paint.SetStrokeCap(static_cast<skity::Paint::Cap>(cap));
  if (host) return paint;

  float width = 0, miter = 0;
  textra_paint_join_t join = TEXTRA_PAINT_JOIN_MITER;
  textra_paint_get_stroke_width(source, &width);
  textra_paint_get_stroke_miter(source, &miter);
  textra_paint_get_join(source, &join);
  paint.SetStrokeWidth(width);
  if (miter > 0) paint.SetStrokeMiter(miter);
  paint.SetStrokeJoin(static_cast<skity::Paint::Join>(join));
  const bool fill = textra_paint_has_fill_color(source);
  if (fill) {
    uint32_t color = 0;
    textra_paint_get_fill_color(source, &color);
    paint.SetFillColor(color);
    paint.SetStyle(skity::Paint::kFill_Style);
  }
  if (textra_paint_has_stroke_color(source)) {
    uint32_t color = 0;
    textra_paint_get_stroke_color(source, &color);
    paint.SetStrokeColor(color);
    paint.SetStyle(fill ? skity::Paint::kStrokeAndFill_Style
                        : skity::Paint::kStroke_Style);
  }
  if (const auto *gradient = textra_paint_get_gradient(source)) {
    paint.SetColor(0xffffffff);
    paint.SetStyle(skity::Paint::kFill_Style);
    paint.SetShader(MakeSkityGradient(*gradient));
  }
  return paint;
}

template <typename Draw>
void DrawPaint(const textra_paint_t *source, skity::Paint paint, Draw draw) {
  draw(paint);
  if (HostPaint(source) || !textra_paint_get_gradient(source) ||
      !textra_paint_has_stroke_color(source)) {
    return;
  }
  uint32_t color = 0;
  textra_paint_get_stroke_color(source, &color);
  paint.SetShader(nullptr);
  paint.SetStrokeColor(color);
  paint.SetStyle(skity::Paint::kStroke_Style);
  draw(paint);
}

textra_status_t AppendPath(skity::PathBuilder &output,
                           const textra_path_t &path) {
  const auto *p = path.points;
  if (path.point_count && !p) return TEXTRA_STATUS_INVALID_ARGUMENT;
  switch (path.kind) {
    case TEXTRA_PATH_KIND_LINES:
      for (uint32_t i = 0; i < path.point_count; ++i)
        output.LineTo(p[i].x, p[i].y);
      break;
    case TEXTRA_PATH_KIND_MOVE_TO:
      if (path.point_count != 1) return TEXTRA_STATUS_INVALID_ARGUMENT;
      output.MoveTo(p[0].x, p[0].y);
      break;
    case TEXTRA_PATH_KIND_ARC:
      if (path.point_count != 3) return TEXTRA_STATUS_INVALID_ARGUMENT;
      output.LineTo(p[0].x, p[0].y);
      output.ArcTo(p[1].x, p[1].y, p[2].x, p[2].y, path.radius);
      break;
    case TEXTRA_PATH_KIND_BEZIER:
      if (path.point_count != 3 && path.point_count != 4)
        return TEXTRA_STATUS_INVALID_ARGUMENT;
      output.LineTo(p[0].x, p[0].y);
      if (path.point_count == 3)
        output.QuadTo(p[1].x, p[1].y, p[2].x, p[2].y);
      else
        output.CubicTo(p[1].x, p[1].y, p[2].x, p[2].y, p[3].x, p[3].y);
      break;
    case TEXTRA_PATH_KIND_MULTI_PATH:
      if (path.child_count && !path.children)
        return TEXTRA_STATUS_INVALID_ARGUMENT;
      for (uint32_t i = 0; i < path.child_count; ++i) {
        auto status = AppendPath(output, path.children[i]);
        if (status != TEXTRA_STATUS_OK) return status;
      }
      break;
    default:
      return TEXTRA_STATUS_UNSUPPORTED;
  }
  return TEXTRA_STATUS_OK;
}

bool HasColorGlyphs(const skity::Font &font, uint32_t count,
                    const uint16_t *glyphs) {
  const auto face = font.GetTypeface();
  if (face && face->ContainsColorTable()) return true;
  std::vector<const skity::GlyphData *> data(count);
  font.LoadGlyphMetrics(glyphs, count, data.data());
  for (const auto *glyph : data) {
    if (glyph && glyph->GetFormat() &&
        *glyph->GetFormat() != skity::GlyphFormat::A8)
      return true;
  }
  return false;
}

void DrawShadows(skity::Canvas &canvas, const skity::TextBlob &blob, float x,
                 float y, const skity::Paint &paint,
                 const textra_paint_t *source) {
  uint32_t count = 0;
  const auto *shadows = textra_paint_get_shadows(source, &count);
  for (uint32_t i = 0; i < count; ++i) {
    const auto &shadow = shadows[i];
    auto pass = paint;
    pass.SetColor(shadow.argb);
    if (!HostPaint(source) && textra_paint_get_gradient(source))
      pass.SetShader(nullptr);
    pass.SetMaskFilter(shadow.blur_radius != 0
                           ? skity::MaskFilter::MakeBlur(
                                 skity::BlurStyle::kNormal, shadow.blur_radius)
                           : nullptr);
    canvas.DrawTextBlob(&blob, x + shadow.offset_x, y + shadow.offset_y, pass);
  }
}

}  // namespace

TextGradientSkityCanvasHelper::TextGradientSkityCanvasHelper(
    skity::Canvas *canvas,
    const std::vector<std::shared_ptr<skity::Shader>> &shaders,
    uint8_t gradient_alpha)
    : canvas_(canvas), gradient_alpha_(gradient_alpha) {
  for (const auto &shader : shaders) {
    if (shader) shaders_.push_back(shader);
  }
}

textra_canvas_options_t TextGradientSkityCanvasHelper::GetCanvasOptions() {
  textra_canvas_options_t options{};
  options.struct_size = sizeof(options);
  options.backend =
      textra_get_self_rendering_backend(TEXTRA_RENDERING_BACKEND_SKITY);
  options.native_canvas = canvas_ ? this : nullptr;
  options.callbacks = &Callbacks();
  return options;
}

const textra_backend_canvas_api_t &TextGradientSkityCanvasHelper::Callbacks() {
  static const auto callbacks = [] {
    textra_backend_canvas_api_t api{};
    api.struct_size = sizeof(api);
    api.version = TEXTRA_ABI_VERSION;
    api.save = [](void *value) {
      static_cast<TextGradientSkityCanvasHelper *>(value)->canvas_->Save();
      return TEXTRA_STATUS_OK;
    };
    api.restore = [](void *value) {
      static_cast<TextGradientSkityCanvasHelper *>(value)->canvas_->Restore();
      return TEXTRA_STATUS_OK;
    };
    api.translate = [](void *value, float x, float y) {
      static_cast<TextGradientSkityCanvasHelper *>(value)->canvas_->Translate(
          x, y);
      return TEXTRA_STATUS_OK;
    };
    api.scale = [](void *value, float x, float y) {
      static_cast<TextGradientSkityCanvasHelper *>(value)->canvas_->Scale(x, y);
      return TEXTRA_STATUS_OK;
    };
    api.rotate = [](void *value, float angle) {
      static_cast<TextGradientSkityCanvasHelper *>(value)->canvas_->Rotate(
          angle);
      return TEXTRA_STATUS_OK;
    };
    api.skew = [](void *value, float x, float y) {
      static_cast<TextGradientSkityCanvasHelper *>(value)->canvas_->Skew(x, y);
      return TEXTRA_STATUS_OK;
    };
    api.clip_rect = [](void *value, float l, float t, float r, float b,
                       textra_bool_t) {
      auto *canvas =
          static_cast<TextGradientSkityCanvasHelper *>(value)->canvas_;
      canvas->ClipRect(skity::Rect::MakeLTRB(l, t, r, b));
      return TEXTRA_STATUS_OK;
    };
    api.clear = [](void *value) {
      static_cast<TextGradientSkityCanvasHelper *>(value)->canvas_->Clear(0u);
      return TEXTRA_STATUS_OK;
    };
    api.clear_rect = [](void *value, float l, float t, float r, float b) {
      auto *canvas =
          static_cast<TextGradientSkityCanvasHelper *>(value)->canvas_;
      skity::Paint paint;
      paint.SetColor(0);
      paint.SetBlendMode(skity::BlendMode::kSrc);
      canvas->DrawRect(skity::Rect::MakeLTRB(l, t, r, b), paint);
      return TEXTRA_STATUS_OK;
    };
    api.fill_rect = [](void *value, float l, float t, float r, float b,
                       uint32_t color) {
      auto *canvas =
          static_cast<TextGradientSkityCanvasHelper *>(value)->canvas_;
      skity::Paint paint;
      paint.SetColor(color);
      canvas->DrawRect(skity::Rect::MakeLTRB(l, t, r, b), paint);
      return TEXTRA_STATUS_OK;
    };
    api.draw_color = [](void *value, uint32_t color) {
      static_cast<TextGradientSkityCanvasHelper *>(value)->canvas_->DrawColor(
          color);
      return TEXTRA_STATUS_OK;
    };
    api.draw_line = [](void *value, float x1, float y1, float x2, float y2,
                       const textra_paint_t *source) {
      auto *canvas =
          static_cast<TextGradientSkityCanvasHelper *>(value)->canvas_;
      auto paint = MakePaint(source);
      if (!HostPaint(source) && textra_paint_get_gradient(source)) {
        uint32_t color = 0;
        textra_paint_get_stroke_color(source, &color);
        paint.SetShader(nullptr);
        paint.SetColor(color);
      }
      canvas->DrawLine(x1, y1, x2, y2, paint);
      return TEXTRA_STATUS_OK;
    };
    api.draw_rect = [](void *value, float l, float t, float r, float b,
                       const textra_paint_t *source) {
      auto *canvas =
          static_cast<TextGradientSkityCanvasHelper *>(value)->canvas_;
      DrawPaint(source, MakePaint(source), [&](const skity::Paint &paint) {
        canvas->DrawRect(skity::Rect::MakeLTRB(l, t, r, b), paint);
      });
      return TEXTRA_STATUS_OK;
    };
    api.draw_oval = [](void *value, float l, float t, float r, float b,
                       const textra_paint_t *source) {
      auto *canvas =
          static_cast<TextGradientSkityCanvasHelper *>(value)->canvas_;
      DrawPaint(source, MakePaint(source), [&](const skity::Paint &paint) {
        canvas->DrawOval(skity::Rect::MakeLTRB(l, t, r, b), paint);
      });
      return TEXTRA_STATUS_OK;
    };
    api.draw_circle = [](void *value, float x, float y, float radius,
                         const textra_paint_t *source) {
      auto *canvas =
          static_cast<TextGradientSkityCanvasHelper *>(value)->canvas_;
      DrawPaint(source, MakePaint(source), [&](const skity::Paint &paint) {
        canvas->DrawCircle(x, y, radius, paint);
      });
      return TEXTRA_STATUS_OK;
    };
    api.draw_arc = [](void *value, float l, float t, float r, float b,
                      float start, float sweep, textra_bool_t center,
                      const textra_paint_t *source) {
      auto *canvas =
          static_cast<TextGradientSkityCanvasHelper *>(value)->canvas_;
      DrawPaint(source, MakePaint(source), [&](const skity::Paint &paint) {
        canvas->DrawArc(skity::Rect::MakeLTRB(l, t, r, b), start, sweep, center,
                        paint);
      });
      return TEXTRA_STATUS_OK;
    };
    api.draw_path = [](void *value, const textra_path_t *source_path,
                       const textra_paint_t *source) {
      if (!source_path) return TEXTRA_STATUS_INVALID_ARGUMENT;
      skity::PathBuilder builder;
      auto status = AppendPath(builder, *source_path);
      if (status != TEXTRA_STATUS_OK) return status;
      const auto path = builder.Detach();
      auto *canvas =
          static_cast<TextGradientSkityCanvasHelper *>(value)->canvas_;
      DrawPaint(source, MakePaint(source), [&](const skity::Paint &paint) {
        canvas->DrawPath(path, paint);
      });
      return TEXTRA_STATUS_OK;
    };
    api.draw_arc_to = [](void *value, float x1, float y1, float x2, float y2,
                         float x3, float y3, float radius,
                         const textra_paint_t *source) {
      skity::PathBuilder builder;
      builder.MoveTo(x1, y1).ArcTo(x2, y2, x3, y3, radius);
      const auto path = builder.Detach();
      auto *canvas =
          static_cast<TextGradientSkityCanvasHelper *>(value)->canvas_;
      DrawPaint(source, MakePaint(source), [&](const skity::Paint &paint) {
        canvas->DrawPath(path, paint);
      });
      return TEXTRA_STATUS_OK;
    };
    api.draw_round_rect = [](void *value, float l, float t, float r, float b,
                             float radius, const textra_paint_t *source) {
      auto *canvas =
          static_cast<TextGradientSkityCanvasHelper *>(value)->canvas_;
      DrawPaint(source, MakePaint(source), [&](const skity::Paint &paint) {
        canvas->DrawRoundRect(skity::Rect::MakeLTRB(l, t, r, b), radius, radius,
                              paint);
      });
      return TEXTRA_STATUS_OK;
    };
    api.draw_glyphs = [](void *value, const textra_font_t *font, uint32_t count,
                         const uint16_t *glyphs,
                         textra_write_direction_t direction, float x, float y,
                         const float *px, const float *py,
                         const textra_paint_t *paint) {
      return static_cast<TextGradientSkityCanvasHelper *>(value)->DrawGlyphs(
          font, count, glyphs, direction, x, y, px, py, paint);
    };
    return api;
  }();
  return callbacks;
}

textra_status_t TextGradientSkityCanvasHelper::DrawGlyphs(
    const textra_font_t *font, uint32_t count, const uint16_t *glyphs,
    textra_write_direction_t, float origin_x, float origin_y, const float *x,
    const float *y, const textra_paint_t *source) {
  if (!canvas_) return TEXTRA_STATUS_INVALID_ARGUMENT;
  if (!count) return TEXTRA_STATUS_OK;
  const auto *native =
      static_cast<const skity::Font *>(textra_font_get_native_font(font));
  if (!native || !glyphs || !x || !y || !source)
    return TEXTRA_STATUS_INVALID_ARGUMENT;

  auto drawing_font = *native;
  textra_bool_t bold = TEXTRA_FALSE, italic = TEXTRA_FALSE;
  float skew = 0;
  textra_paint_get_fake_bold(source, &bold);
  textra_paint_get_fake_italic(source, &italic);
  textra_paint_get_text_skew(source, &skew);
  drawing_font.SetSubpixel(true);
  drawing_font.SetBaselineSnap(true);
  drawing_font.SetScaleX(textra_font_get_scale_x(font));
  drawing_font.SetEmbolden(bold);
  drawing_font.SetSkewX((italic ? -0.25f : 0.f) + skew);
  std::vector<float> position_y;
  position_y.reserve(count);
  for (uint32_t i = 0; i < count; ++i) position_y.push_back(-y[i]);
  std::vector<skity::TextRun> runs;
  runs.emplace_back(drawing_font,
                    std::vector<skity::GlyphID>(glyphs, glyphs + count),
                    std::vector<float>(x, x + count), std::move(position_y));
  const skity::TextBlob blob(std::move(runs));

  auto paint = MakePaint(source);
  paint.SetTextSize(textra_font_get_size(font));
  auto draw = [&](const skity::Paint &pass) {
    canvas_->DrawTextBlob(&blob, origin_x, origin_y, pass);
  };
  const auto style = paint.GetStyle();
  if (!HostPaint(source) || shaders_.empty() ||
      style == skity::Paint::kStroke_Style ||
      HasColorGlyphs(drawing_font, count, glyphs)) {
    DrawShadows(*canvas_, blob, origin_x, origin_y, paint, source);
    DrawPaint(source, paint, draw);
    return TEXTRA_STATUS_OK;
  }

  auto base = paint;
  base.SetShader(nullptr);
  if (style == skity::Paint::kStrokeAndFill_Style)
    base.SetStyle(skity::Paint::kFill_Style);
  DrawShadows(*canvas_, blob, origin_x, origin_y, base, source);
  draw(base);
  auto gradient = paint;
  gradient.SetStyle(skity::Paint::kFill_Style);
  gradient.SetAlpha(gradient_alpha_);
  for (auto it = shaders_.rbegin(); it != shaders_.rend(); ++it) {
    gradient.SetShader(*it);
    draw(gradient);
  }
  if (style == skity::Paint::kStrokeAndFill_Style) {
    auto stroke = paint;
    stroke.SetStyle(skity::Paint::kStroke_Style);
    stroke.SetShader(nullptr);
    draw(stroke);
  }
  return TEXTRA_STATUS_OK;
}

}  // namespace lynx::animax
