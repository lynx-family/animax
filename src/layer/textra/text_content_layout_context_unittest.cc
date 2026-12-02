// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "src/layer/textra/textra_include.h"

#define private public
#include "src/layer/textra/text_content_layout_context.h"
#undef private

#include "gtest/gtest.h"
#include "include/resource/raw_data.h"
#include "skity/graphic/paint.hpp"
#include "src/animation/base_keyframe_animation.h"
#include "src/animation/text_keyframe_animation.h"
#include "src/base/thread/thread_assert.h"
#include "src/layer/text_content_data_source.h"
#include "src/layer/text_layer_animations.h"
#include "src/layer/textra/font_asset_manager_textra.h"
#include "src/model/composition_model.h"
#include "src/model/value/document_data.h"
#include "src/parser/value_parser.h"
#include "src/resource/asset/font_asset.h"
#include "src/testing/font_test_data.h"
#include "src/testing/textra_capi_test_utils.h"

namespace lynx {
namespace animax {
namespace {

const auto kFontAssetModel = FontAssetModel{.family = "Heiti SC",
                                            .name = "STHeitiSC-Light",
                                            .style = "Light",
                                            .ascent = 73.5989987850189};
class FixedTextKeyframeAnimation : public TextKeyframeAnimation {
 public:
  explicit FixedTextKeyframeAnimation(DocumentData& document_data)
      : TextKeyframeAnimation(std::make_shared<KeyframeModelList>()),
        document_data_(document_data) {}

  DocumentData& GetValue() override { return document_data_; }

 private:
  DocumentData& document_data_;
};

class TextContentLayoutContextTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ThreadAssert::Init(ThreadAssert::Type::kGPU);

    auto font_asset = std::make_shared<FontAsset>(kFontAssetModel);
    font_asset->SetRawData(MakeTestFontData());
    font_manager_.GetFontAssetMap().emplace(kFontAssetModel.name, font_asset);
  }

  std::unique_ptr<TextContentDataSource> CreateDataSource(
      DocumentData& document_data) {
    animations_.text_keyframe =
        std::make_unique<FixedTextKeyframeAnimation>(document_data);
    return std::make_unique<TextContentDataSource>(animations_, font_manager_);
  }

  DocumentData CreateDocumentData(
      std::unique_ptr<PointF> box_size,
      DocumentJustification justification = DocumentJustification::kLeftAlign,
      std::string text = "Hello World") {
    return DocumentData(std::move(text),
                        kFontAssetModel.name,  // font_name
                        24.f,                  // size
                        justification,
                        0,           // tracking
                        28.f,        // line_height
                        0.f,         // baseline_shift
                        0xFF000000,  // color
                        0x00000000,  // stroke_color
                        0.f,         // stroke_width
                        false,       // stroke_overfill
                        std::make_unique<PointF>(0.f, 0.f),
                        std::move(box_size));
  }

  skity::Paint CreatePaint() {
    skity::Paint paint;
    paint.SetFillColor(skity::ColorSetARGB(255, 0, 0, 0));
    return paint;
  }

  TextLayerAnimations animations_;
  FontAssetManagerTextra font_manager_{
      std::make_shared<testing::TestFallbackFontManager>(
          testing::MakeFixtureTypeface())};
};

TEST_F(TextContentLayoutContextTest, LayoutWithoutBoxUsesAtMostRegion) {
  auto document_data = CreateDocumentData(nullptr);
  auto data_source = CreateDataSource(document_data);
  TextContentLayoutContext context;

  context.Layout(*data_source, CreatePaint());

  auto* layout_region = context.GetLayoutRegion();
  ASSERT_NE(layout_region, nullptr);
  EXPECT_FALSE(context.IsBoxMode());
  EXPECT_GT(testing::RegionMetrics(layout_region).line_count, 0u);
  EXPECT_GT(testing::RegionMetrics(layout_region).width, 0.f);
}

TEST_F(TextContentLayoutContextTest, DrawsTextWithoutAFontName) {
  for (const char* source :
       {R"({"t":"A","s":24,"lh":28})", R"({"t":"A","f":"","s":24,"lh":28})"}) {
    SCOPED_TRACE(source);
    rapidjson::Document json;
    json.Parse(source);
    ASSERT_FALSE(json.HasParseError());
    ParseContext parse_context{};
    auto value =
        ValueParser::Parse(json, 1.f, parse_context, ValueType::kDocument);
    ASSERT_NE(value, nullptr);
    auto data_source = CreateDataSource(static_cast<DocumentData&>(*value));
    TextContentLayoutContext context;
    context.Layout(*data_source, CreatePaint());
    auto* region = context.GetLayoutRegion();
    ASSERT_NE(region, nullptr);
    EXPECT_FALSE(testing::CaptureTextRuns(region).empty());
  }
}

TEST_F(TextContentLayoutContextTest, DrawsFillWithNegativeAnimatedStrokeWidth) {
  auto document_data = CreateDocumentData(nullptr);
  animations_.animator_property_list.resize(1);
  animations_.animator_property_list[0].stroke_width =
      AnimationFactory::Make<FloatKeyframeAnimation, Float>(-2.f);
  auto data_source = CreateDataSource(document_data);
  TextContentLayoutContext context;
  context.Layout(*data_source, CreatePaint());

  auto* region = context.GetLayoutRegion();
  ASSERT_NE(region, nullptr);
  const auto runs = testing::CaptureTextRuns(region);
  ASSERT_FALSE(runs.empty());
  EXPECT_FLOAT_EQ(runs.front().paint.GetStrokeWidth(), 0.f);
  EXPECT_FLOAT_EQ(runs.front().paint.GetFillColor().a, 1.f);
}

TEST_F(TextContentLayoutContextTest, UsesFontLineSpacingForNegativeLineHeight) {
  rapidjson::Document json;
  json.Parse(R"({"t":"A\nA","s":24,"lh":-4})");
  ASSERT_FALSE(json.HasParseError());
  ParseContext parse_context{};
  auto value =
      ValueParser::Parse(json, 1.f, parse_context, ValueType::kDocument);
  ASSERT_NE(value, nullptr);
  auto data_source = CreateDataSource(static_cast<DocumentData&>(*value));
  TextContentLayoutContext context;
  context.Layout(*data_source, CreatePaint());

  auto* region = context.GetLayoutRegion();
  ASSERT_NE(region, nullptr);
  const auto metrics = testing::RegionMetrics(region);
  EXPECT_EQ(metrics.line_count, 2u);
  EXPECT_GT(metrics.height, 0.f);
  EXPECT_FALSE(testing::CaptureTextRuns(region).empty());
}

TEST_F(TextContentLayoutContextTest, EmptyBoxFallsBackToAtMostRegion) {
  auto document_data = CreateDocumentData(std::make_unique<PointF>(0.f, 80.f));
  auto data_source = CreateDataSource(document_data);
  TextContentLayoutContext context;

  context.Layout(*data_source, CreatePaint());

  auto* layout_region = context.GetLayoutRegion();
  ASSERT_NE(layout_region, nullptr);
  EXPECT_FALSE(context.IsBoxMode());
  EXPECT_GT(testing::RegionMetrics(layout_region).line_count, 0u);
  EXPECT_GT(testing::RegionMetrics(layout_region).width, 0.f);
}

TEST_F(TextContentLayoutContextTest, LayoutWithBoxUsesFixedRegion) {
  constexpr float kBoxWidth = 240.f;
  constexpr float kBoxHeight = 80.f;
  const std::string text = "Hello World\nHello World\nHello World\nHello World";
  auto document_data =
      CreateDocumentData(std::make_unique<PointF>(kBoxWidth, kBoxHeight),
                         DocumentJustification::kRightAlign, text);
  auto data_source = CreateDataSource(document_data);
  TextContentLayoutContext context;

  context.Layout(*data_source, CreatePaint());

  auto* layout_region = context.GetLayoutRegion();
  ASSERT_NE(layout_region, nullptr);
  EXPECT_TRUE(context.IsBoxMode());
  const auto metrics = testing::RegionMetrics(layout_region);
  ASSERT_EQ(metrics.line_count, 3u);
  EXPECT_TRUE(metrics.full);
  textra_text_line_metrics_t line{};
  ASSERT_EQ(textra_text_line_get_metrics(layout_region, 0, &line),
            TEXTRA_STATUS_OK);
  EXPECT_FLOAT_EQ(line.bounds.right, kBoxWidth);
  EXPECT_GT(line.bounds.left, 0.f);

  auto unbounded_data =
      CreateDocumentData(nullptr, DocumentJustification::kRightAlign, text);
  auto unbounded_source = CreateDataSource(unbounded_data);
  context.Layout(*unbounded_source, CreatePaint());
  ASSERT_NE(context.GetLayoutRegion(), nullptr);
  EXPECT_EQ(testing::RegionMetrics(context.GetLayoutRegion()).line_count, 4u);
}

TEST_F(TextContentLayoutContextTest, LayoutWithRangeSelectorAppliesRangeStyle) {
  constexpr float kBoxWidth = 240.f;
  constexpr float kBoxHeight = 80.f;
  auto document_data =
      CreateDocumentData(std::make_unique<PointF>(kBoxWidth, kBoxHeight),
                         DocumentJustification::kRightAlign);
  animations_.animator_property_list.resize(1);
  auto& property = animations_.animator_property_list[0];
  property.skew = AnimationFactory::Make<FloatKeyframeAnimation, Float>(12.f);
  property.color =
      AnimationFactory::Make<ColorKeyframeAnimation, Color>(0xFFFF0000);
  property.stroke_color =
      AnimationFactory::Make<ColorKeyframeAnimation, Color>(0xFF0000FF);
  property.stroke_width =
      AnimationFactory::Make<FloatKeyframeAnimation, Float>(2.f);
  property.range_selector = std::make_unique<RangeSelectorProperty>();
  property.range_selector->range_units = TextRangeUnits::kIndex;
  property.range_selector->start =
      AnimationFactory::Make<FloatKeyframeAnimation, Float>(1.f);
  property.range_selector->end =
      AnimationFactory::Make<FloatKeyframeAnimation, Float>(5.f);

  auto data_source = CreateDataSource(document_data);
  TextContentLayoutContext context;

  context.Layout(*data_source, CreatePaint());

  auto* layout_region = context.GetLayoutRegion();
  ASSERT_NE(layout_region, nullptr);
  EXPECT_TRUE(context.IsBoxMode());
  const auto metrics = testing::RegionMetrics(layout_region);
  EXPECT_LE(metrics.height, kBoxHeight);
  ASSERT_EQ(metrics.line_count, 1u);
  textra_text_line_metrics_t line{};
  ASSERT_EQ(textra_text_line_get_metrics(layout_region, 0, &line),
            TEXTRA_STATUS_OK);
  EXPECT_FLOAT_EQ(line.bounds.right, kBoxWidth);
  const auto range_paint = testing::CaptureCharacterPaint(
      context.engine_.get(), context.paragraph_.get(), 1);
  EXPECT_FLOAT_EQ(range_paint.GetFillColor().r, 1.f);
  EXPECT_FLOAT_EQ(range_paint.GetStrokeColor().b, 1.f);
}

TEST_F(TextContentLayoutContextTest,
       RangeColorUsesOwnAlphaAndLayerAlphaWhenBaseFillIsTransparent) {
  auto document_data =
      CreateDocumentData(std::make_unique<PointF>(240.f, 80.f));
  animations_.animator_property_list.resize(1);
  auto& property = animations_.animator_property_list[0];
  property.color =
      AnimationFactory::Make<ColorKeyframeAnimation, Color>(0x80FF0000);
  property.stroke_color =
      AnimationFactory::Make<ColorKeyframeAnimation, Color>(0x400000FF);
  property.stroke_width =
      AnimationFactory::Make<FloatKeyframeAnimation, Float>(2.f);
  property.range_selector = std::make_unique<RangeSelectorProperty>();
  property.range_selector->range_units = TextRangeUnits::kIndex;
  property.range_selector->start =
      AnimationFactory::Make<FloatKeyframeAnimation, Float>(1.f);
  property.range_selector->end =
      AnimationFactory::Make<FloatKeyframeAnimation, Float>(5.f);

  auto data_source = CreateDataSource(document_data);
  skity::Paint paint;
  paint.SetFillColor(skity::ColorSetARGB(0, 0, 0, 0));
  constexpr int32_t kLayerAlpha = 100;
  TextContentLayoutContext context;

  context.Layout(*data_source, paint, kLayerAlpha);

  auto captured_paint = testing::CaptureCharacterPaint(
      context.engine_.get(), context.paragraph_.get(), 1);
  auto* range_paint = &captured_paint;
  EXPECT_FLOAT_EQ(range_paint->GetFillColor().a,
                  static_cast<uint8_t>(128 * kLayerAlpha / 255.f) / 255.f);
  EXPECT_FLOAT_EQ(range_paint->GetStrokeColor().a,
                  static_cast<uint8_t>(64 * kLayerAlpha / 255.f) / 255.f);
}

TEST_F(TextContentLayoutContextTest, RangeFillColorPreservesBaseStroke) {
  auto document_data =
      CreateDocumentData(std::make_unique<PointF>(240.f, 80.f));
  animations_.animator_property_list.resize(1);
  auto& property = animations_.animator_property_list[0];
  property.color =
      AnimationFactory::Make<ColorKeyframeAnimation, Color>(0xFF00FF00);
  property.range_selector = std::make_unique<RangeSelectorProperty>();
  property.range_selector->range_units = TextRangeUnits::kIndex;
  property.range_selector->start =
      AnimationFactory::Make<FloatKeyframeAnimation, Float>(1.f);
  property.range_selector->end =
      AnimationFactory::Make<FloatKeyframeAnimation, Float>(5.f);

  auto data_source = CreateDataSource(document_data);
  skity::Paint paint;
  paint.SetFillColor(skity::ColorSetARGB(255, 255, 0, 0));
  paint.SetStrokeColor(skity::ColorSetARGB(255, 0, 0, 255));
  paint.SetStrokeWidth(10.f);
  paint.SetStyle(skity::Paint::kStrokeThenFill_Style);
  TextContentLayoutContext context;

  context.Layout(*data_source, paint);

  auto captured_paint = testing::CaptureCharacterPaint(
      context.engine_.get(), context.paragraph_.get(), 1);
  auto* range_paint = &captured_paint;
  EXPECT_EQ(skity::Paint::kStrokeThenFill_Style, range_paint->GetStyle());
  EXPECT_FLOAT_EQ(range_paint->GetStrokeWidth(), 10.f);
  EXPECT_FLOAT_EQ(range_paint->GetStrokeColor().b, 1.f);
  EXPECT_FLOAT_EQ(range_paint->GetFillColor().g, 1.f);
}

TEST_F(TextContentLayoutContextTest,
       RangeFillColorAppliesAndPreservesRangeStroke) {
  auto document_data =
      DocumentData("Hello World", kFontAssetModel.name, 24.f,
                   DocumentJustification::kLeftAlign, 0, 28.f, 0.f, 0x00000000,
                   0xFF0000FF, 3.f, false, std::make_unique<PointF>(0.f, 0.f),
                   std::make_unique<PointF>(240.f, 80.f));
  animations_.animator_property_list.resize(2);
  auto& fill_property = animations_.animator_property_list[0];
  fill_property.color =
      AnimationFactory::Make<ColorKeyframeAnimation, Color>(0xFF00FF00);
  fill_property.range_selector = std::make_unique<RangeSelectorProperty>();
  fill_property.range_selector->range_units = TextRangeUnits::kIndex;
  fill_property.range_selector->start =
      AnimationFactory::Make<FloatKeyframeAnimation, Float>(0.f);
  fill_property.range_selector->end =
      AnimationFactory::Make<FloatKeyframeAnimation, Float>(11.f);
  auto& stroke_property = animations_.animator_property_list[1];
  stroke_property.stroke_color =
      AnimationFactory::Make<ColorKeyframeAnimation, Color>(0xFFFF00FF);
  stroke_property.range_selector = std::make_unique<RangeSelectorProperty>();
  stroke_property.range_selector->range_units = TextRangeUnits::kIndex;
  stroke_property.range_selector->start =
      AnimationFactory::Make<FloatKeyframeAnimation, Float>(0.f);
  stroke_property.range_selector->end =
      AnimationFactory::Make<FloatKeyframeAnimation, Float>(11.f);

  auto data_source = CreateDataSource(document_data);
  skity::Paint paint;
  paint.SetFillColor(skity::ColorSetARGB(0, 0, 0, 0));
  paint.SetStrokeColor(skity::ColorSetARGB(255, 0, 0, 255));
  paint.SetStrokeWidth(3.f);
  paint.SetStyle(skity::Paint::kStrokeThenFill_Style);
  TextContentLayoutContext context;

  context.Layout(*data_source, paint);

  auto captured_paint = testing::CaptureCharacterPaint(
      context.engine_.get(), context.paragraph_.get(), 1);
  auto* range_paint = &captured_paint;
  EXPECT_FLOAT_EQ(range_paint->GetFillColor().g, 1.f);
  EXPECT_FLOAT_EQ(range_paint->GetStrokeColor().r, 1.f);
  EXPECT_FLOAT_EQ(range_paint->GetStrokeColor().b, 1.f);
  EXPECT_FLOAT_EQ(range_paint->GetStrokeWidth(), 3.f);
}

TEST_F(TextContentLayoutContextTest, RangeFillColorEnablesFillOnStrokePaint) {
  auto document_data =
      CreateDocumentData(std::make_unique<PointF>(240.f, 80.f));
  animations_.animator_property_list.resize(1);
  auto& property = animations_.animator_property_list[0];
  property.color =
      AnimationFactory::Make<ColorKeyframeAnimation, Color>(0xFF00FF00);
  property.range_selector = std::make_unique<RangeSelectorProperty>();
  property.range_selector->range_units = TextRangeUnits::kIndex;
  property.range_selector->start =
      AnimationFactory::Make<FloatKeyframeAnimation, Float>(0.f);
  property.range_selector->end =
      AnimationFactory::Make<FloatKeyframeAnimation, Float>(11.f);

  auto data_source = CreateDataSource(document_data);
  skity::Paint paint;
  paint.SetFillColor(skity::ColorSetARGB(0, 0, 0, 0));
  paint.SetStrokeColor(skity::ColorSetARGB(255, 0, 0, 255));
  paint.SetStrokeWidth(3.f);
  paint.SetStyle(skity::Paint::kStroke_Style);
  TextContentLayoutContext context;

  context.Layout(*data_source, paint);

  auto captured_paint = testing::CaptureCharacterPaint(
      context.engine_.get(), context.paragraph_.get(), 1);
  auto* range_paint = &captured_paint;
  EXPECT_EQ(skity::Paint::kStrokeThenFill_Style, range_paint->GetStyle());
  EXPECT_FLOAT_EQ(range_paint->GetFillColor().g, 1.f);
  EXPECT_FLOAT_EQ(range_paint->GetStrokeColor().b, 1.f);
}

TEST_F(TextContentLayoutContextTest,
       RangeStrokeColorKeepsStrokeStyleWhenFillIsInvisible) {
  auto document_data =
      CreateDocumentData(std::make_unique<PointF>(240.f, 80.f));
  animations_.animator_property_list.resize(1);
  auto& property = animations_.animator_property_list[0];
  property.stroke_color =
      AnimationFactory::Make<ColorKeyframeAnimation, Color>(0xFFFF00FF);
  property.range_selector = std::make_unique<RangeSelectorProperty>();
  property.range_selector->range_units = TextRangeUnits::kIndex;
  property.range_selector->start =
      AnimationFactory::Make<FloatKeyframeAnimation, Float>(0.f);
  property.range_selector->end =
      AnimationFactory::Make<FloatKeyframeAnimation, Float>(11.f);

  auto data_source = CreateDataSource(document_data);
  skity::Paint paint;
  paint.SetFillColor(skity::ColorSetARGB(0, 0, 0, 0));
  paint.SetStrokeColor(skity::ColorSetARGB(255, 0, 0, 255));
  paint.SetStrokeWidth(3.f);
  paint.SetStyle(skity::Paint::kStroke_Style);
  TextContentLayoutContext context;

  context.Layout(*data_source, paint);

  auto captured_paint = testing::CaptureCharacterPaint(
      context.engine_.get(), context.paragraph_.get(), 1);
  auto* range_paint = &captured_paint;
  EXPECT_EQ(skity::Paint::kStroke_Style, range_paint->GetStyle());
  EXPECT_FLOAT_EQ(range_paint->GetFillColor().a, 0.f);
  EXPECT_FLOAT_EQ(range_paint->GetStrokeColor().r, 1.f);
  EXPECT_FLOAT_EQ(range_paint->GetStrokeColor().b, 1.f);
}

}  // namespace
}  // namespace animax
}  // namespace lynx
