// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_LAYER_TEXTRA_TEXT_GRADIENT_SKITY_CANVAS_HELPER_H_
#define ANIMAX_SRC_LAYER_TEXTRA_TEXT_GRADIENT_SKITY_CANVAS_HELPER_H_

#include <cstdint>
#include <memory>
#include <vector>

#include "src/layer/textra/textra_include.h"

namespace skity {
class Shader;
class Canvas;
}  // namespace skity

namespace lynx {
namespace animax {

class TextGradientSkityCanvasHelper final {
 public:
  TextGradientSkityCanvasHelper(
      skity::Canvas* canvas,
      const std::vector<std::shared_ptr<skity::Shader>>& shaders,
      uint8_t gradient_alpha = 255);

  ~TextGradientSkityCanvasHelper();
  TextGradientSkityCanvasHelper(const TextGradientSkityCanvasHelper&) = delete;
  TextGradientSkityCanvasHelper& operator=(
      const TextGradientSkityCanvasHelper&) = delete;

  textra_status_t DrawGlyphs(const textra_font_t* font, uint32_t glyph_count,
                             const uint16_t* glyphs,
                             textra_write_direction_t direction, float origin_x,
                             float origin_y, const float* x, const float* y,
                             const textra_paint_t* paint);

  textra_canvas_options_t GetCanvasOptions();

 private:
  template <auto Member, typename... Args>
  static textra_status_t Forward(void* object, Args... args) {
    auto& self = *static_cast<TextGradientSkityCanvasHelper*>(object);
    auto callback = self.native_->*Member;
    return callback ? callback(self.bridge_, args...) : TEXTRA_STATUS_OK;
  }
  skity_canvas bridge_ = nullptr;
  const textra_backend_canvas_api_t* native_ = nullptr;
  textra_backend_canvas_api_t callbacks_{};
  std::vector<std::shared_ptr<skity::Shader>> shaders_;
  uint8_t gradient_alpha_ = 255;
};

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_LAYER_TEXTRA_TEXT_GRADIENT_SKITY_CANVAS_HELPER_H_
