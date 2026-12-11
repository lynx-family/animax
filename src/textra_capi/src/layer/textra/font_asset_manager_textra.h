// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_LAYER_TEXTRA_FONT_ASSET_MANAGER_TEXTRA_H_
#define ANIMAX_SRC_LAYER_TEXTRA_FONT_ASSET_MANAGER_TEXTRA_H_

#include <string_view>

#include "src/layer/font_asset_manager.h"
#include "src/layer/textra/textra_skity_font_source.h"

namespace skity {
class FontManager;
}

namespace lynx {
namespace animax {

class TextraFontCollection {
 public:
  TextraFontCollection(
      const FontAssetMap& fonts, std::string suffix,
      std::shared_ptr<skity::FontManager> default_font_manager);

  textra_capi::SkityFontSource CreateSystemFontSource() const;
  textra_font_manager_options_t AssetFontOptions();
  std::string_view DefaultSystemFontFamily() const;
  std::shared_ptr<skity::Typeface> Match(const char* family) const;
  const FontAssetMap& fonts() const { return fonts_; }
  const std::string& suffix() const { return suffix_; }

 private:
  const FontAssetMap& fonts_;
  std::string suffix_;
  std::shared_ptr<skity::FontManager> default_font_manager_;
};

class FontAssetManagerTextra : public FontAssetManager {
 public:
  explicit FontAssetManagerTextra(
      std::shared_ptr<skity::FontManager> default_font_manager = nullptr);
  ~FontAssetManagerTextra() override;

  void* GetFontMgrCollection() override;

  std::string RedirectNameWithSuffix(
      const std::string& font_name) const override;

 private:
  TextraFontCollection font_collection_;
};
}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_LAYER_TEXTRA_FONT_ASSET_MANAGER_TEXTRA_H_
