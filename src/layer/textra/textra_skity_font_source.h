// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#ifndef ANIMAX_SRC_LAYER_TEXTRA_TEXTRA_SKITY_FONT_SOURCE_H_
#define ANIMAX_SRC_LAYER_TEXTRA_TEXTRA_SKITY_FONT_SOURCE_H_

#include <textra/platform/textra_capi_skity.h>

#include <cstring>
#include <memory>
#include <new>
#include <skity/hpp/skity_bridge.hpp>
#include <skity/text/font_manager.hpp>
#include <utility>
#include <vector>

#include "src/layer/textra/textra_handle.h"

namespace lynx::animax::textra_capi {

inline const textra_backend_typeface_api_t* SkityTypefaceCallbacks() {
  static const auto* callbacks = [] {
    textra_font_manager_options_t options{};
    options.struct_size = sizeof(options);
    if (textra_skity_font_manager_callbacks_initialize(&options) !=
        TEXTRA_STATUS_OK)
      return static_cast<const textra_backend_typeface_api_t*>(nullptr);
    auto* result = options.typeface_callbacks;
    options.manager_callbacks->destroy(options.userdata, options.font_manager);
    return result;
  }();
  return callbacks;
}

// Bridge one owned C++ face through Skity's public C handle. The initialized
// Textra provider keeps its own reference after the temporary bridge is freed.
inline textra_status_t WrapSkityTypeface(std::shared_ptr<skity::Typeface> face,
                                         void** out) {
  *out = nullptr;
  if (!face) return TEXTRA_STATUS_OK;
  auto bridge = skity_typeface_from_native(face.get());
  if (!bridge) return TEXTRA_STATUS_OUT_OF_MEMORY;
  textra_typeface_options_t options{};
  options.struct_size = sizeof(options);
  options.native_font = bridge;
  auto status = textra_skity_typeface_callbacks_initialize(&options);
  skity_typeface_destroy(bridge);
  if (status == TEXTRA_STATUS_OK) *out = const_cast<void*>(options.native_font);
  return status;
}

class SkityFontSource {
  struct Provider {
    std::shared_ptr<skity::FontManager> manager;
  };
  static skity::FontStyle Style(const textra_font_style_t& value) {
    return {value.weight, static_cast<int>(value.width),
            static_cast<skity::FontStyle::Slant>(value.slant)};
  }
  static textra_status_t Match(void*, void* object, const char* family,
                               const textra_font_style_t* style, void** out) {
    auto& provider = *static_cast<Provider*>(object);
    if (!family || std::strcmp(family, "sans-serif") == 0)
      return WrapSkityTypeface(
          provider.manager->GetDefaultTypeface(Style(*style)), out);
    return WrapSkityTypeface(
        provider.manager->MatchFamilyStyle(family, Style(*style)), out);
  }
  static const textra_backend_font_manager_api_t& Callbacks() {
    static const auto table = [] {
      textra_backend_font_manager_api_t api{};
      api.struct_size = sizeof(api);
      api.version = TEXTRA_ABI_VERSION;
      api.destroy = [](void*, void* p) { delete static_cast<Provider*>(p); };
      api.count_families = [](void*, void* p, int32_t* out) {
        *out = static_cast<Provider*>(p)->manager->CountFamilies();
        return TEXTRA_STATUS_OK;
      };
      api.match_family_style = Match;
      api.match_generic_family = Match;
      api.match_family_style_literal = Match;
      api.legacy_make_typeface = api.match_generic_family;
      api.legacy_make_typeface_literal = api.match_family_style_literal;
      api.match_family_style_character =
          [](void*, void* p, const char* family,
             const textra_font_style_t* style, const char* const* languages,
             uint32_t count, uint32_t character, void** out) {
            std::vector<const char*> tags;
            if (count) tags.assign(languages, languages + count);
            return WrapSkityTypeface(
                static_cast<Provider*>(p)->manager->MatchFamilyStyleCharacter(
                    family, Style(*style), tags.data(), count, character),
                out);
          };
      api.make_from_file = [](void*, void* p, const char* path, int32_t index,
                              void** out) {
        return WrapSkityTypeface(
            static_cast<Provider*>(p)->manager->MakeFromFile(path, index), out);
      };
      api.create_typeface_from_native_font = [](void*, void*, const void* font,
                                                void** out) {
        *out = nullptr;
        textra_typeface_options_t options{};
        options.struct_size = sizeof(options);
        options.native_font = font;
        auto status = textra_skity_typeface_callbacks_initialize(&options);
        if (status == TEXTRA_STATUS_OK)
          *out = const_cast<void*>(options.native_font);
        return status;
      };
      api.get_native_font = [](void*, void*, void* face, const void** out) {
        return SkityTypefaceCallbacks()->get_native_font(nullptr, face, out);
      };
      return api;
    }();
    return table;
  }

 public:
  static const textra_backend_font_manager_api_t& ManagerCallbacks() {
    return Callbacks();
  }
  explicit SkityFontSource(
      std::shared_ptr<skity::FontManager> manager,
      const textra_backend_font_manager_api_t* callbacks = nullptr)
      : provider_(manager ? new(std::nothrow) Provider{std::move(manager)}
                          : nullptr) {
    options_.struct_size = sizeof(options_);
    options_.font_manager = provider_.get();
    options_.manager_callbacks = callbacks ? callbacks : &Callbacks();
    options_.typeface_callbacks = SkityTypefaceCallbacks();
  }
  const textra_font_manager_options_t* Get() const {
    return provider_ && options_.typeface_callbacks ? &options_ : nullptr;
  }
  void Adopt() { provider_.release(); }

 private:
  std::unique_ptr<Provider> provider_;
  textra_font_manager_options_t options_{};
};
}  // namespace lynx::animax::textra_capi
#endif  // ANIMAX_SRC_LAYER_TEXTRA_TEXTRA_SKITY_FONT_SOURCE_H_
