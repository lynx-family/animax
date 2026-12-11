// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_TESTING_TEXTRA_CAPI_TEST_UTILS_H_
#define ANIMAX_SRC_TESTING_TEXTRA_CAPI_TEST_UTILS_H_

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

inline std::vector<CapturedTextRun> CaptureTextRuns(
    const textra_layout_region_t* region) {
  std::vector<CapturedTextRun> runs;
  textra_backend_canvas_api_t callbacks{};
  callbacks.struct_size = sizeof(callbacks);
  callbacks.version = TEXTRA_CANVAS_API_VERSION;
  callbacks.draw_glyphs = [](void*, void* value, void* face, uint32_t,
                             const uint16_t*, const char*, uint32_t, float,
                             float, float*, float*,
                             const textra_backend_paint_t* paint) {
    static_cast<std::vector<CapturedTextRun>*>(value)->push_back(
        {static_cast<textra_host::SkityTypeface*>(face)->face,
         textra_host::MakeSkityPaint(*paint).value});
    return TEXTRA_STATUS_OK;
  };
  textra_canvas_options_t canvas{};
  canvas.struct_size = sizeof(canvas);
  canvas.backend =
      textra_get_self_rendering_backend(TEXTRA_RENDERING_BACKEND_SKITY);
  canvas.native_canvas = &runs;
  canvas.callbacks = &callbacks;
  textra_layout_drawer_options_t options{};
  options.struct_size = sizeof(options);
  options.canvas = &canvas;
  textra_host::Drawer drawer;
  EXPECT_EQ(
      textra_host::CreateHandle(drawer, textra_layout_drawer_create, &options),
      TEXTRA_STATUS_OK);
  if (drawer) {
    EXPECT_EQ(textra_layout_drawer_draw_region(drawer.get(), region),
              TEXTRA_STATUS_OK);
  }
  return runs;
}

inline std::vector<CapturedTextRun> ShapeAndCapture(
    textra_text_layout_t* engine, const textra_style_t* style,
    const std::string& text = "A") {
  textra_host::Paragraph paragraph;
  textra_host::Region region;
  textra_host::Context context;
  textra_paragraph_options_t paragraph_options{};
  paragraph_options.struct_size = sizeof(paragraph_options);
  textra_layout_region_options_t region_options{};
  region_options.struct_size = sizeof(region_options);
  region_options.width = region_options.height = 1000;
  EXPECT_EQ(textra_host::CreateHandle(paragraph, textra_paragraph_create,
                                      &paragraph_options),
            TEXTRA_STATUS_OK);
  EXPECT_EQ(textra_host::CreateHandle(region, textra_layout_region_create,
                                      &region_options),
            TEXTRA_STATUS_OK);
  EXPECT_EQ(textra_host::CreateHandle(context, textra_text_context_create),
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
  textra_host::Style style;
  EXPECT_EQ(textra_host::CreateHandle(style, textra_paragraph_query_style,
                                      paragraph, character),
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
