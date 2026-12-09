// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_TESTING_TEXTRA_CAPI_TEST_UTILS_H_
#define ANIMAX_SRC_TESTING_TEXTRA_CAPI_TEST_UTILS_H_

#include <skity/render/canvas.hpp>
#include <skity/text/text_blob.hpp>
#include <skity/text/text_run.hpp>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "src/layer/textra/textra_include.h"

namespace lynx {
namespace animax {
namespace testing {

struct CapturedTextRun {
  std::shared_ptr<skity::Typeface> face;
  skity::Paint paint;
};

class TextRunCaptureCanvas final : public skity::Canvas {
 public:
  TextRunCaptureCanvas() : skity::Canvas(skity::kMaxCullRect) {}

  const std::vector<CapturedTextRun>& Runs() const { return runs_; }

 protected:
  void OnClipPath(const skity::Path&, skity::Canvas::ClipOp) override {}
  void OnDrawPath(const skity::Path&, const skity::Paint&) override {}
  void OnSaveLayer(const skity::Rect&, const skity::Paint&) override {}
  void OnDrawBlob(const skity::TextBlob* blob, float, float,
                  const skity::Paint& paint) override {
    for (const auto& run : blob->GetTextRun())
      runs_.push_back({run.GetFont().GetTypeface(), paint});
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
  std::vector<CapturedTextRun> runs_;
};

inline std::vector<CapturedTextRun> CaptureTextRuns(
    const textra_layout_region_t* region) {
  TextRunCaptureCanvas recording;
  auto bridge = skity_canvas_from_native(&recording);
  textra_canvas_options_t canvas{};
  canvas.struct_size = sizeof(canvas);
  canvas.native_canvas = bridge;
  EXPECT_EQ(textra_skity_canvas_callbacks_initialize(&canvas),
            TEXTRA_STATUS_OK);
  textra_layout_drawer_options_t options{};
  options.struct_size = sizeof(options);
  options.canvas = &canvas;
  lynx::animax::textra_capi::Drawer drawer;
  EXPECT_EQ(lynx::animax::textra_capi::CreateHandle(
                drawer, textra_layout_drawer_create, &options),
            TEXTRA_STATUS_OK);
  if (drawer) {
    EXPECT_EQ(textra_layout_drawer_draw_region(drawer.get(), region),
              TEXTRA_STATUS_OK);
  }
  drawer.reset();
  skity_canvas_destroy(bridge);
  return recording.Runs();
}

inline std::vector<CapturedTextRun> ShapeAndCapture(
    textra_text_layout_t* engine, const textra_style_t* style,
    const std::string& text = "A") {
  lynx::animax::textra_capi::Paragraph paragraph;
  lynx::animax::textra_capi::Region region;
  lynx::animax::textra_capi::Context context;
  textra_paragraph_options_t paragraph_options{};
  paragraph_options.struct_size = sizeof(paragraph_options);
  textra_layout_region_options_t region_options{};
  region_options.struct_size = sizeof(region_options);
  region_options.width = region_options.height = 1000;
  EXPECT_EQ(lynx::animax::textra_capi::CreateHandle(
                paragraph, textra_paragraph_create, &paragraph_options),
            TEXTRA_STATUS_OK);
  EXPECT_EQ(lynx::animax::textra_capi::CreateHandle(
                region, textra_layout_region_create, &region_options),
            TEXTRA_STATUS_OK);
  EXPECT_EQ(lynx::animax::textra_capi::CreateHandle(context,
                                                    textra_text_context_create),
            TEXTRA_STATUS_OK);
  if (!paragraph || !region || !context) return {};
  EXPECT_EQ(textra_paragraph_add_text_run(paragraph.get(), style, text.data(),
                                          text.size()),
            TEXTRA_STATUS_OK);
  textra_layout_flow_t flow{};
  EXPECT_EQ(textra_text_layout_layout(engine, paragraph.get(), region.get(),
                                      context.get(), &flow),
            TEXTRA_STATUS_OK);
  return CaptureTextRuns(region.get());
}

inline skity::Paint CaptureCharacterPaint(textra_text_layout_t* engine,
                                          const textra_paragraph_t* paragraph,
                                          uint32_t character) {
  lynx::animax::textra_capi::Style style;
  EXPECT_EQ(lynx::animax::textra_capi::CreateHandle(
                style, textra_paragraph_query_style, paragraph, character),
            TEXTRA_STATUS_OK);
  if (!style) return {};
  auto runs = ShapeAndCapture(engine, style.get());
  EXPECT_FALSE(runs.empty());
  return runs.empty() ? skity::Paint{} : runs.front().paint;
}

inline textra_layout_region_metrics_t RegionMetrics(
    const textra_layout_region_t* region) {
  textra_layout_region_metrics_t metrics{};
  metrics.struct_size = sizeof(metrics);
  EXPECT_EQ(textra_layout_region_get_metrics(region, &metrics),
            TEXTRA_STATUS_OK);
  return metrics;
}

}  // namespace testing
}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_TESTING_TEXTRA_CAPI_TEST_UTILS_H_
