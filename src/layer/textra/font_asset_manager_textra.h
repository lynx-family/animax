// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_LAYER_TEXTRA_FONT_ASSET_MANAGER_TEXTRA_H_
#define ANIMAX_SRC_LAYER_TEXTRA_FONT_ASSET_MANAGER_TEXTRA_H_

#include "src/layer/font_asset_manager.h"
#include "src/layer/textra/textra_handle.h"

namespace skity {
class FontManager;
}

namespace lynx {
namespace animax {

class FontAssetManagerTextra : public FontAssetManager {
 public:
  explicit FontAssetManagerTextra(
      std::shared_ptr<skity::FontManager> default_font_manager = nullptr);
  ~FontAssetManagerTextra() override;

  void* GetTextLayout() override;

  std::string RedirectNameWithSuffix(
      const std::string& font_name) const override;

 private:
  std::string asset_font_name_suffix_;
  std::shared_ptr<skity::FontManager> default_font_manager_;
  lynx::animax::textra_capi::Layout text_layout_;
};
}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_LAYER_TEXTRA_FONT_ASSET_MANAGER_TEXTRA_H_
