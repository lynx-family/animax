// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/layer/textra/text_gradient_skity_canvas_helper.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

#include "gtest/gtest.h"
#include "skity/effect/shader.hpp"
#include "skity/graphic/paint.hpp"
#include "skity/io/data.hpp"
#include "skity/render/canvas.hpp"
#include "skity/text/typeface.hpp"
#include "src/layer/textra/textra_font_manager_factory.h"
#include "src/testing/font_test_data.h"

namespace lynx {
namespace animax {
namespace {

class RecordingSkityCanvas final : public skity::Canvas {
 public:
  RecordingSkityCanvas() : skity::Canvas(skity::kMaxCullRect) {}

  const std::vector<skity::Paint>& GetBlobPaints() const {
    return blob_paints_;
  }

  const std::vector<const skity::TextBlob*>& GetBlobs() const { return blobs_; }
  const std::vector<skity::Path>& GetPaths() const { return paths_; }
  const std::vector<skity::Paint>& GetPathPaints() const {
    return path_paints_;
  }

 protected:
  void OnClipPath(const skity::Path&, skity::Canvas::ClipOp) override {}
  void OnDrawPath(const skity::Path& path, const skity::Paint& paint) override {
    paths_.push_back(path);
    path_paints_.push_back(paint);
  }
  void OnSaveLayer(const skity::Rect&, const skity::Paint&) override {}
  void OnDrawBlob(const skity::TextBlob* blob, float, float,
                  const skity::Paint& paint) override {
    blobs_.push_back(blob);
    blob_paints_.push_back(paint);
  }
  void OnDrawImageRect(std::shared_ptr<skity::Image>, const skity::Rect&,
                       const skity::Rect&, const skity::SamplingOptions&,
                       const skity::Paint*) override {}
  void OnDrawGlyphs(uint32_t, const skity::GlyphID[], const float[],
                    const float[], const skity::Font&,
                    const skity::Paint&) override {}
  void OnDrawPaint(const skity::Paint&) override {}
  void OnSave() override {}
  void OnRestore() override {}
  void OnRestoreToCount(int) override {}
  void OnFlush() override {}
  uint32_t OnGetWidth() const override { return 100; }
  uint32_t OnGetHeight() const override { return 100; }

 private:
  std::vector<skity::Paint> blob_paints_;
  std::vector<const skity::TextBlob*> blobs_;
  std::vector<skity::Path> paths_;
  std::vector<skity::Paint> path_paints_;
};

std::shared_ptr<skity::Shader> MakeLinearShader(float end_x) {
  const skity::Point points[] = {
      skity::Point{0.f, 0.f, 0.f, 1.f},
      skity::Point{end_x, 0.f, 0.f, 1.f},
  };
  const skity::Color4f colors[] = {
      skity::Color4f{1.f, 0.f, 0.f, 1.f},
      skity::Color4f{0.f, 0.f, 1.f, 1.f},
  };
  const float positions[] = {0.f, 1.f};
  return skity::Shader::MakeLinear(points, colors, positions, 2);
}

void DrawOneGlyph(TextGradientSkityCanvasHelper& helper,
                  skity::Paint::Style style, uint8_t alpha) {
  auto font_data = MakeTestFontData();
  auto typeface = skity::Typeface::MakeFromData(
      skity::Data::MakeWithCopy(font_data->Data(), font_data->Length()));
  ASSERT_NE(nullptr, typeface);
  auto source = CreateTextraFontManager();
  textra_text_layout_options_t engine_options{};
  engine_options.struct_size = sizeof(engine_options);
  engine_options.backend =
      textra_get_self_rendering_backend(TEXTRA_RENDERING_BACKEND_SKITY);
  engine_options.default_font_manager = source.Get();
  lynx::animax::textra_capi::Layout engine;
  ASSERT_EQ(lynx::animax::textra_capi::CreateHandle(
                engine, textra_text_layout_create, &engine_options),
            TEXTRA_STATUS_OK);
  source.Adopt();
  lynx::animax::textra_capi::FontDescriptor descriptor;
  ASSERT_EQ(lynx::animax::textra_capi::CreateHandle(
                descriptor, textra_font_descriptor_create),
            TEXTRA_STATUS_OK);
  void* face = nullptr;
  ASSERT_EQ(lynx::animax::textra_capi::WrapSkityTypeface(typeface, &face),
            TEXTRA_STATUS_OK);
  textra_typeface_options_t face_options{};
  face_options.struct_size = sizeof(face_options);
  face_options.backend = engine_options.backend;
  face_options.native_font = face;
  face_options.callbacks = lynx::animax::textra_capi::SkityTypefaceCallbacks();
  ASSERT_EQ(
      textra_font_descriptor_set_typeface(descriptor.get(), &face_options),
      TEXTRA_STATUS_OK);
  lynx::animax::textra_capi::Style text_style;
  ASSERT_EQ(
      lynx::animax::textra_capi::CreateHandle(text_style, textra_style_create),
      TEXTRA_STATUS_OK);
  ASSERT_EQ(
      textra_style_set_font_descriptor(text_style.get(), descriptor.get()),
      TEXTRA_STATUS_OK);
  ASSERT_EQ(textra_style_set_text_size(text_style.get(), 20), TEXTRA_STATUS_OK);
  skity::Paint paint;
  paint.SetStyle(style);
  paint.SetFillColor(0xFF112233u);
  paint.SetStrokeColor(0xFF445566u);
  paint.SetStrokeWidth(2.f);
  paint.SetAlpha(alpha);
  ASSERT_EQ(lynx::animax::textra_capi::SetSkityForegroundPaint(text_style.get(),
                                                               paint),
            TEXTRA_STATUS_OK);
  lynx::animax::textra_capi::Paragraph paragraph;
  textra_paragraph_options_t paragraph_options{};
  paragraph_options.struct_size = sizeof(paragraph_options);
  ASSERT_EQ(lynx::animax::textra_capi::CreateHandle(
                paragraph, textra_paragraph_create, &paragraph_options),
            TEXTRA_STATUS_OK);
  ASSERT_EQ(
      textra_paragraph_add_text_run(paragraph.get(), text_style.get(), "A", 1),
      TEXTRA_STATUS_OK);
  lynx::animax::textra_capi::Context context;
  lynx::animax::textra_capi::Region region;
  textra_layout_region_options_t region_options{};
  region_options.struct_size = sizeof(region_options);
  region_options.width = region_options.height = 100;
  ASSERT_EQ(lynx::animax::textra_capi::CreateHandle(context,
                                                    textra_text_context_create),
            TEXTRA_STATUS_OK);
  ASSERT_EQ(lynx::animax::textra_capi::CreateHandle(
                region, textra_layout_region_create, &region_options),
            TEXTRA_STATUS_OK);
  textra_layout_flow_t flow{};
  ASSERT_EQ(textra_text_layout_layout(engine.get(), paragraph.get(),
                                      region.get(), context.get(), &flow),
            TEXTRA_STATUS_OK);
  auto canvas_options = helper.GetCanvasOptions();
  textra_layout_drawer_options_t options{};
  options.struct_size = sizeof(options);
  options.canvas = &canvas_options;
  lynx::animax::textra_capi::Drawer drawer;
  ASSERT_EQ(lynx::animax::textra_capi::CreateHandle(
                drawer, textra_layout_drawer_create, &options),
            TEXTRA_STATUS_OK);
  ASSERT_EQ(textra_layout_drawer_draw_region(drawer.get(), region.get()),
            TEXTRA_STATUS_OK);
}

TEST(TextGradientSkityCanvasHelperTest,
     StrokeOverDrawsBaseThenBottomToTopGradientsThenStroke) {
  RecordingSkityCanvas canvas;
  auto top_shader = MakeLinearShader(100.f);
  auto bottom_shader = MakeLinearShader(200.f);
  ASSERT_NE(nullptr, top_shader);
  ASSERT_NE(nullptr, bottom_shader);
  TextGradientSkityCanvasHelper helper(&canvas, {top_shader, bottom_shader},
                                       73);

  DrawOneGlyph(helper, skity::Paint::kStrokeAndFill_Style, 73);

  const auto& paints = canvas.GetBlobPaints();
  ASSERT_EQ(4u, paints.size());
  const auto& blobs = canvas.GetBlobs();
  ASSERT_EQ(4u, blobs.size());
  for (const auto* blob : blobs) {
    EXPECT_EQ(blobs.front(), blob);
  }
  EXPECT_EQ(skity::Paint::kFill_Style, paints[0].GetStyle());
  EXPECT_EQ(nullptr, paints[0].GetShader());
  EXPECT_EQ(73, paints[0].GetAlpha());
  EXPECT_EQ(skity::Paint::kFill_Style, paints[1].GetStyle());
  EXPECT_EQ(bottom_shader.get(), paints[1].GetShader().get());
  EXPECT_EQ(73, paints[1].GetAlpha());
  EXPECT_EQ(skity::Paint::kFill_Style, paints[2].GetStyle());
  EXPECT_EQ(top_shader.get(), paints[2].GetShader().get());
  EXPECT_EQ(73, paints[2].GetAlpha());
  EXPECT_EQ(skity::Paint::kStroke_Style, paints[3].GetStyle());
  EXPECT_EQ(nullptr, paints[3].GetShader());
  EXPECT_EQ(73, paints[3].GetAlpha());
}

TEST(TextGradientSkityCanvasHelperTest,
     StrokeBehindKeepsCombinedBaseBeforeGradients) {
  RecordingSkityCanvas canvas;
  auto top_shader = MakeLinearShader(100.f);
  auto bottom_shader = MakeLinearShader(200.f);
  TextGradientSkityCanvasHelper helper_with_alpha(
      &canvas, {top_shader, bottom_shader}, 91);

  DrawOneGlyph(helper_with_alpha, skity::Paint::kStrokeThenFill_Style, 91);

  const auto& paints = canvas.GetBlobPaints();
  ASSERT_EQ(3u, paints.size());
  EXPECT_EQ(skity::Paint::kStrokeThenFill_Style, paints[0].GetStyle());
  EXPECT_EQ(nullptr, paints[0].GetShader());
  EXPECT_EQ(91, paints[0].GetAlpha());
  EXPECT_EQ(skity::Paint::kFill_Style, paints[1].GetStyle());
  EXPECT_EQ(bottom_shader.get(), paints[1].GetShader().get());
  EXPECT_EQ(91, paints[1].GetAlpha());
  EXPECT_EQ(skity::Paint::kFill_Style, paints[2].GetStyle());
  EXPECT_EQ(top_shader.get(), paints[2].GetShader().get());
  EXPECT_EQ(91, paints[2].GetAlpha());
}

TEST(TextGradientSkityCanvasHelperTest,
     MissingGradientKeepsOriginalSingleDrawPath) {
  RecordingSkityCanvas canvas;
  TextGradientSkityCanvasHelper helper(&canvas, {nullptr});

  DrawOneGlyph(helper, skity::Paint::kStrokeAndFill_Style, 123);

  const auto& paints = canvas.GetBlobPaints();
  ASSERT_EQ(1u, paints.size());
  EXPECT_EQ(skity::Paint::kStrokeAndFill_Style, paints[0].GetStyle());
  EXPECT_EQ(nullptr, paints[0].GetShader());
  EXPECT_EQ(123, paints[0].GetAlpha());
}

TEST(TextGradientSkityCanvasHelperTest,
     GradientUsesLayerAlphaInsteadOfBaseFillAlpha) {
  RecordingSkityCanvas canvas;
  auto shader = MakeLinearShader(100.f);
  ASSERT_NE(nullptr, shader);
  TextGradientSkityCanvasHelper helper(&canvas, {shader}, 41);

  DrawOneGlyph(helper, skity::Paint::kFill_Style, 73);

  const auto& paints = canvas.GetBlobPaints();
  ASSERT_EQ(2u, paints.size());
  EXPECT_EQ(73, paints[0].GetAlpha());
  EXPECT_EQ(41, paints[1].GetAlpha());
}

TEST(TextGradientSkityCanvasHelperTest, DrawsResolvedGradientsAndSolidStroke) {
  RecordingSkityCanvas canvas;
  TextGradientSkityCanvasHelper helper(&canvas, {});
  const auto options = helper.GetCanvasOptions();
  const auto& callbacks = *options.callbacks;
  auto* target = options.native_canvas;
  textra_capi::Paint paint;
  ASSERT_EQ(textra_capi::CreateHandle(paint, textra_paint_create),
            TEXTRA_STATUS_OK);
  ASSERT_EQ(textra_paint_set_stroke_color(paint.get(), 0xff123456u),
            TEXTRA_STATUS_OK);
  ASSERT_EQ(textra_paint_set_stroke_width(paint.get(), 3.f), TEXTRA_STATUS_OK);
  ASSERT_EQ(textra_paint_set_stroke_miter(paint.get(), 5.f), TEXTRA_STATUS_OK);
  ASSERT_EQ(textra_paint_set_cap(paint.get(), TEXTRA_PAINT_CAP_ROUND),
            TEXTRA_STATUS_OK);

  const textra_gradient_stop_t stops[] = {{0xffff0000u, 0.f},
                                          {0xff0000ffu, 1.f}};
  for (auto type : {TEXTRA_GRADIENT_TYPE_LINEAR, TEXTRA_GRADIENT_TYPE_RADIAL,
                    TEXTRA_GRADIENT_TYPE_CONIC}) {
    textra_resolved_gradient_options_t gradient_options{};
    gradient_options.struct_size = sizeof(gradient_options);
    gradient_options.type = type;
    gradient_options.end = {20.f, 0.f};
    gradient_options.center = {10.f, 10.f};
    gradient_options.radius_x = 10.f;
    gradient_options.radius_y = 5.f;
    gradient_options.start_angle = 30.f;
    gradient_options.stops = stops;
    gradient_options.stop_count = 2;
    textra_capi::Gradient gradient;
    ASSERT_EQ(textra_capi::CreateHandle(
                  gradient, textra_resolved_gradient_create, &gradient_options),
              TEXTRA_STATUS_OK);
    ASSERT_EQ(textra_paint_set_fill_gradient(paint.get(), gradient.get()),
              TEXTRA_STATUS_OK);

    const auto index = canvas.GetPathPaints().size();
    ASSERT_EQ(callbacks.draw_rect(target, 0.f, 0.f, 20.f, 20.f, paint.get()),
              TEXTRA_STATUS_OK);
    const auto& paints = canvas.GetPathPaints();
    ASSERT_EQ(index + 2, paints.size());
    EXPECT_NE(paints[index].GetShader(), nullptr);
    EXPECT_EQ(paints[index].GetStyle(), skity::Paint::kFill_Style);
    EXPECT_EQ(paints[index + 1].GetShader(), nullptr);
    EXPECT_EQ(paints[index + 1].GetStyle(), skity::Paint::kStroke_Style);
    EXPECT_FLOAT_EQ(paints[index + 1].GetStrokeWidth(), 3.f);
    EXPECT_FLOAT_EQ(paints[index + 1].GetStrokeMiter(), 5.f);
    EXPECT_EQ(paints[index + 1].GetStrokeCap(), skity::Paint::kRound_Cap);
  }

  ASSERT_EQ(callbacks.draw_line(target, 1.f, 2.f, 10.f, 12.f, paint.get()),
            TEXTRA_STATUS_OK);
  EXPECT_EQ(canvas.GetPathPaints().back().GetShader(), nullptr);
}

TEST(TextGradientSkityCanvasHelperTest,
     RecordsGeometricPathsAndRejectsBadInput) {
  RecordingSkityCanvas canvas;
  TextGradientSkityCanvasHelper helper(&canvas, {});
  const auto options = helper.GetCanvasOptions();
  const auto& callbacks = *options.callbacks;
  auto* target = options.native_canvas;
  textra_capi::Paint paint;
  ASSERT_EQ(textra_capi::CreateHandle(paint, textra_paint_create),
            TEXTRA_STATUS_OK);
  ASSERT_EQ(textra_paint_set_fill_color(paint.get(), 0xff0000ffu),
            TEXTRA_STATUS_OK);
  ASSERT_EQ(textra_paint_set_stroke_color(paint.get(), 0xffff0000u),
            TEXTRA_STATUS_OK);
  const textra_point_t points[] = {
      {2.f, 3.f}, {5.f, 6.f}, {9.f, 3.f}, {14.f, 8.f}};
  const textra_path_t children[] = {
      {sizeof(textra_path_t), TEXTRA_PATH_KIND_MOVE_TO, points, 1, 0, nullptr,
       0},
      {sizeof(textra_path_t), TEXTRA_PATH_KIND_LINES, points + 1, 1, 0, nullptr,
       0},
      {sizeof(textra_path_t), TEXTRA_PATH_KIND_ARC, points, 3, 1, nullptr, 0},
      {sizeof(textra_path_t), TEXTRA_PATH_KIND_BEZIER, points, 3, 0, nullptr,
       0},
      {sizeof(textra_path_t), TEXTRA_PATH_KIND_BEZIER, points, 4, 0, nullptr,
       0},
  };
  textra_path_t path{
      sizeof(textra_path_t),
      TEXTRA_PATH_KIND_MULTI_PATH,
      nullptr,
      0,
      0,
      children,
      5,
  };
  ASSERT_EQ(callbacks.draw_path(target, &path, paint.get()), TEXTRA_STATUS_OK);
  skity::Path expected;
  expected.MoveTo(2.f, 3.f)
      .LineTo(5.f, 6.f)
      .LineTo(2.f, 3.f)
      .ArcTo(5.f, 6.f, 9.f, 3.f, 1.f)
      .LineTo(2.f, 3.f)
      .QuadTo(5.f, 6.f, 9.f, 3.f)
      .LineTo(2.f, 3.f)
      .CubicTo(5.f, 6.f, 9.f, 3.f, 14.f, 8.f);
  ASSERT_EQ(canvas.GetPaths().size(), 1u);
  const auto& actual = canvas.GetPaths().front();
  EXPECT_TRUE(std::equal(actual.VerbsBegin(), actual.VerbsEnd(),
                         expected.VerbsBegin(), expected.VerbsEnd()));
  EXPECT_TRUE(std::equal(
      actual.Points(), actual.Points() + actual.CountPoints(),
      expected.Points(), expected.Points() + expected.CountPoints()));
  EXPECT_EQ(canvas.GetPathPaints().front().GetStyle(),
            skity::Paint::kStrokeAndFill_Style);

  auto invalid = children[2];
  invalid.point_count = 2;
  path.children = &invalid;
  path.child_count = 1;
  EXPECT_EQ(callbacks.draw_path(target, &path, paint.get()),
            TEXTRA_STATUS_INVALID_ARGUMENT);
  EXPECT_EQ(canvas.GetPaths().size(), 1u);
}

TEST(TextGradientSkityCanvasHelperTest, DrawingCallbacksPreserveCanvasState) {
  RecordingSkityCanvas canvas;
  TextGradientSkityCanvasHelper helper(&canvas, {});
  const auto options = helper.GetCanvasOptions();
  const auto& callbacks = *options.callbacks;
  auto* target = options.native_canvas;
  textra_capi::Paint paint;
  ASSERT_EQ(textra_capi::CreateHandle(paint, textra_paint_create),
            TEXTRA_STATUS_OK);
  ASSERT_EQ(textra_paint_set_fill_color(paint.get(), 0xffff0000u),
            TEXTRA_STATUS_OK);
  const auto original = canvas.GetTotalMatrix();
  const auto save_count = canvas.GetSaveCount();
  EXPECT_EQ(callbacks.save(target), TEXTRA_STATUS_OK);
  EXPECT_EQ(canvas.GetSaveCount(), save_count + 1);
  EXPECT_EQ(callbacks.translate(target, 6.f, 7.f), TEXTRA_STATUS_OK);
  EXPECT_EQ(callbacks.scale(target, 2.f, 3.f), TEXTRA_STATUS_OK);
  EXPECT_EQ(callbacks.rotate(target, 30.f), TEXTRA_STATUS_OK);
  EXPECT_EQ(callbacks.skew(target, 0.2f, 0.1f), TEXTRA_STATUS_OK);
  EXPECT_FALSE(canvas.GetTotalMatrix() == original);
  EXPECT_EQ(callbacks.clip_rect(target, 0.f, 0.f, 30.f, 30.f, TEXTRA_FALSE),
            TEXTRA_STATUS_OK);
  EXPECT_EQ(callbacks.draw_oval(target, 0.f, 0.f, 12.f, 7.f, paint.get()),
            TEXTRA_STATUS_OK);
  EXPECT_EQ(callbacks.draw_circle(target, 7.f, 7.f, 5.f, paint.get()),
            TEXTRA_STATUS_OK);
  EXPECT_EQ(callbacks.draw_arc(target, 0.f, 0.f, 12.f, 7.f, 0.f, 90.f,
                               TEXTRA_FALSE, paint.get()),
            TEXTRA_STATUS_OK);
  EXPECT_EQ(callbacks.draw_arc_to(target, 0.f, 0.f, 12.f, 0.f, 12.f, 7.f, 2.f,
                                  paint.get()),
            TEXTRA_STATUS_OK);
  EXPECT_EQ(
      callbacks.draw_round_rect(target, 1.f, 1.f, 12.f, 7.f, 2.f, paint.get()),
      TEXTRA_STATUS_OK);
  EXPECT_EQ(callbacks.fill_rect(target, 1.f, 1.f, 8.f, 8.f, 0xff123456u),
            TEXTRA_STATUS_OK);
  EXPECT_EQ(callbacks.clear_rect(target, 1.f, 1.f, 8.f, 8.f), TEXTRA_STATUS_OK);
  ASSERT_FALSE(canvas.GetPathPaints().empty());
  EXPECT_EQ(canvas.GetPathPaints().back().GetBlendMode(),
            skity::BlendMode::kSrc);
  EXPECT_EQ(callbacks.draw_color(target, 0xff123456u), TEXTRA_STATUS_OK);
  EXPECT_EQ(callbacks.clear(target), TEXTRA_STATUS_OK);
  EXPECT_EQ(callbacks.restore(target), TEXTRA_STATUS_OK);
  EXPECT_EQ(canvas.GetSaveCount(), save_count);
  EXPECT_EQ(canvas.GetTotalMatrix(), original);
}

}  // namespace
}  // namespace animax
}  // namespace lynx
