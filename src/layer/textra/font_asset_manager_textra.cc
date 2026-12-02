// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/layer/textra/font_asset_manager_textra.h"

#include <string>
#include <utility>

#include "skity/text/font.hpp"
#include "skity/text/typeface.hpp"
#include "src/layer/textra/textra_font_manager_factory.h"
#include "src/layer/textra/textra_include.h"
#include "src/render/font.h"

namespace lynx {
namespace animax {

namespace {

const textra_backend_font_manager_api_t& AssetFontCallbacks() {
  static const auto callbacks = [] {
    auto api = lynx::animax::textra_capi::SkityFontSource::ManagerCallbacks();
    // The composition owns the font collection used by its text layers.
    api.destroy = [](void*, void*) {};
    api.count_families = [](void*, void* value, int32_t* count) {
      *count = static_cast<TextraFontCollection*>(value)->fonts().size();
      return TEXTRA_STATUS_OK;
    };
    api.match_family_style = [](void*, void* value, const char* family,
                                const textra_font_style_t*, void** face) {
      return lynx::animax::textra_capi::WrapSkityTypeface(
          static_cast<TextraFontCollection*>(value)->Match(family), face);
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

std::string MakeAssetFontSuffix() {
  static int counter = 0;
  return "@_@" + std::to_string(counter++);
}

}  // namespace

TextraFontCollection::TextraFontCollection(
    const FontAssetMap& fonts, std::string suffix,
    std::shared_ptr<skity::FontManager> default_font_manager)
    : fonts_(fonts),
      suffix_(std::move(suffix)),
      default_font_manager_(std::move(default_font_manager)) {}

textra_capi::SkityFontSource TextraFontCollection::CreateSystemFontSource()
    const {
  return CreateTextraFontManager(default_font_manager_);
}

textra_font_manager_options_t TextraFontCollection::AssetFontOptions() {
  textra_font_manager_options_t options{};
  options.struct_size = sizeof(options);
  options.font_manager = this;
  options.manager_callbacks = &AssetFontCallbacks();
  options.typeface_callbacks = textra_capi::SkityTypefaceCallbacks();
  return options;
}

std::string_view TextraFontCollection::DefaultSystemFontFamily() const {
#if defined(_WIN32)
  // The Windows Skity manager needs an explicit system fallback family.
  return "Segoe UI";
#else
  return {};
#endif
}

std::shared_ptr<skity::Typeface> TextraFontCollection::Match(
    const char* family) const {
  if (!family || !*family) return nullptr;
  std::string name(family);
  auto position = name.rfind(suffix_ + ":");
  if (position != std::string::npos) name.resize(position);
  auto it = fonts_.find(name);
  if (it == fonts_.end()) return nullptr;
  auto font = it->second->GetAvailableFontSnapshot(default_font_manager_.get());
  return font ? font->GetFont().GetTypeface() : nullptr;
}

FontAssetManagerTextra::FontAssetManagerTextra(
    std::shared_ptr<skity::FontManager> default_font_manager)
    : font_collection_(font_asset_map_, MakeAssetFontSuffix(),
                       std::move(default_font_manager)) {}

FontAssetManagerTextra::~FontAssetManagerTextra() = default;

std::string FontAssetManagerTextra::RedirectNameWithSuffix(
    const std::string& font_name) const {
  auto it = font_asset_map_.find(font_name);
  if (it != font_asset_map_.end()) {
    // Both the collection and the shared shaper cache key by font descriptor.
    // A late font must not reuse a descriptor shaped with the fallback.
    return font_name + font_collection_.suffix() + ":" +
           std::to_string(it->second->GetDataRevision());
  }
  return font_name;
}

void* FontAssetManagerTextra::GetFontMgrCollection() {
  ThreadAssert::Assert(ThreadAssert::Type::kGPU);
  return &font_collection_;
}

}  // namespace animax
}  // namespace lynx
