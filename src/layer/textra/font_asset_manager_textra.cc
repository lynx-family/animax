// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/layer/textra/font_asset_manager_textra.h"

#include <iostream>
#include <string>

#include "skity/text/font.hpp"
#include "skity/text/typeface.hpp"
#include "src/layer/textra/textra_font_manager_factory.h"
#include "src/layer/textra/textra_include.h"
#include "src/render/font.h"

namespace lynx {
namespace animax {

namespace {

struct AssetFontSource {
  const FontAssetMap& fonts;
  std::string suffix;

  std::shared_ptr<skity::Typeface> Match(const char* family) const {
    if (!family || !*family) return nullptr;
    std::string name(family);
    auto position = name.rfind(suffix + ":");
    if (position != std::string::npos) name.resize(position);
    auto it = fonts.find(name);
    auto* font = it != fonts.end() ? it->second->GetFont() : nullptr;
    return font ? font->GetFont().GetTypeface() : nullptr;
  }
};

const textra_backend_font_manager_api_t& AssetFontCallbacks() {
  static const auto callbacks = [] {
    auto api = lynx::animax::textra_capi::SkityFontSource::ManagerCallbacks();
    api.destroy = [](void*, void* value) {
      delete static_cast<AssetFontSource*>(value);
    };
    api.count_families = [](void*, void* value, int32_t* count) {
      *count = static_cast<AssetFontSource*>(value)->fonts.size();
      return TEXTRA_STATUS_OK;
    };
    api.match_family_style = [](void*, void* value, const char* family,
                                const textra_font_style_t*, void** face) {
      return lynx::animax::textra_capi::WrapSkityTypeface(
          static_cast<AssetFontSource*>(value)->Match(family), face);
    };
    api.match_family_style_literal = api.match_family_style;
    api.legacy_make_typeface = api.match_family_style;
    api.legacy_make_typeface_literal = api.match_family_style;
    api.match_generic_family = [](void*, void*, const char*,
                                  const textra_font_style_t*, void** face) {
      *face = nullptr;
      return TEXTRA_STATUS_OK;
    };
    api.match_family_style_character =
        [](void*, void* value, const char* family,
           const textra_font_style_t* style, const char* const*, uint32_t,
           uint32_t, void** face) {
          return AssetFontCallbacks().match_family_style(nullptr, value, family,
                                                         style, face);
        };
    api.make_from_file = [](void*, void*, const char*, int32_t, void** face) {
      *face = nullptr;
      return TEXTRA_STATUS_OK;
    };
    return api;
  }();
  return callbacks;
}

}  // namespace

FontAssetManagerTextra::FontAssetManagerTextra(
    std::shared_ptr<skity::FontManager> default_font_manager)
    : default_font_manager_(std::move(default_font_manager)) {
  static int counter = 0;
  static const std::string prefix = "@_@";
  asset_font_name_suffix_ = prefix + std::to_string(counter++);
}

FontAssetManagerTextra::~FontAssetManagerTextra() = default;

std::string FontAssetManagerTextra::RedirectNameWithSuffix(
    const std::string& font_name) const {
  auto it = font_asset_map_.find(font_name);
  if (it != font_asset_map_.end()) {
    // Both the collection and the shared shaper cache key by font descriptor.
    // A late font must not reuse a descriptor shaped with the fallback.
    return font_name + asset_font_name_suffix_ + ":" +
           std::to_string(it->second->GetDataRevision());
  }
  return font_name;
}

void* FontAssetManagerTextra::GetTextLayout() {
  ThreadAssert::Assert(ThreadAssert::Type::kGPU);
  if (text_layout_) return text_layout_.get();
  auto system = CreateTextraFontManager(default_font_manager_);
  auto asset = std::make_unique<AssetFontSource>(
      AssetFontSource{font_asset_map_, asset_font_name_suffix_});
  textra_font_manager_options_t asset_options{};
  asset_options.struct_size = sizeof(asset_options);
  asset_options.font_manager = asset.get();
  asset_options.manager_callbacks = &AssetFontCallbacks();
  asset_options.typeface_callbacks =
      lynx::animax::textra_capi::SkityTypefaceCallbacks();
  textra_text_layout_options_t options{};
  options.struct_size = sizeof(options);
  options.backend =
      textra_get_self_rendering_backend(TEXTRA_RENDERING_BACKEND_SKITY);
  options.default_font_manager = system.Get();
  options.asset_font_manager = &asset_options;
#if defined(OS_WIN)
  constexpr char kDefaultFamily[] = "Segoe UI";
  options.default_font_family = kDefaultFamily;
  options.default_font_family_length = sizeof(kDefaultFamily) - 1;
#endif
  if (!options.default_font_manager ||
      !CheckTextra(lynx::animax::textra_capi::CreateHandle(
          text_layout_, textra_text_layout_create, &options))) {
    return nullptr;
  }
  system.Adopt();
  asset.release();
  return text_layout_.get();
}

}  // namespace animax
}  // namespace lynx
