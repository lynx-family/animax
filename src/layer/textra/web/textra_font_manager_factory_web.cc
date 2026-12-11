// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "skity/text/typeface.hpp"
#include "src/base/log/log.h"
#include "src/layer/textra/textra_font_manager_factory.h"
#include "src/render/web/font_registry_web.h"

namespace lynx {
namespace animax {
namespace {

const textra_backend_font_manager_api_t& WebFontCallbacks() {
  static const auto callbacks = [] {
    auto api = textra_host::SkityFontManagerCallbacks();
    api.match_family_style = [](void*, void* value, const char* family,
                                const textra_font_style_t* style, void** face) {
      auto* web = AnimaXWebFontMatchFamilyStyle(family, style->weight,
                                                style->width, style->slant);
      if (web) {
        return textra_host::AdoptSkityTypeface(
            std::shared_ptr<skity::Typeface>(web, [](skity::Typeface*) {}),
            face);
      }
      return textra_host::SkityFontManagerCallbacks().match_family_style(
          nullptr, value, family, style, face);
    };
    api.match_family_style_literal = api.match_family_style;
    api.legacy_make_typeface = api.match_family_style;
    api.legacy_make_typeface_literal = api.match_family_style;
    api.match_family_style_character =
        [](void*, void* value, const char* family,
           const textra_font_style_t* style, const char* const* languages,
           uint32_t language_count, uint32_t character, void** face) {
          auto* web = AnimaXWebFontMatchFamilyStyleCharacter(
              family, style->weight, style->width, style->slant, character);
          if (web) {
            return textra_host::AdoptSkityTypeface(
                std::shared_ptr<skity::Typeface>(web, [](skity::Typeface*) {}),
                face);
          }
          return textra_host::SkityFontManagerCallbacks()
              .match_family_style_character(nullptr, value, family, style,
                                            languages, language_count,
                                            character, face);
        };
    return api;
  }();
  return callbacks;
}

}  // namespace

textra_host::SkityFontSource CreateTextraFontManager(
    std::shared_ptr<skity::FontManager> manager) {
  return textra_host::SkityFontSource(
      manager ? std::move(manager) : skity::FontManager::RefDefault(),
      textra_host::SkityFamilyPolicy::kLegacy, &WebFontCallbacks());
}

}  // namespace animax
}  // namespace lynx
