// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/layer/textra/textra_skity_font_source.h"

#include <algorithm>
#include <limits>
#include <mutex>
#include <skity/io/data.hpp>
#include <skity/text/font.hpp>
#include <skity/text/font_descriptor.hpp>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#if TARGET_OS_IPHONE
#include <skity/text/ports/typeface_ct.hpp>
#endif
#endif

#include "src/layer/textra/textra_skity_font_metrics.h"

namespace lynx::animax::textra_capi {
namespace {

struct ProviderTypeface {
  explicit ProviderTypeface(std::shared_ptr<skity::Typeface> value)
      : face(std::move(value)), metrics(face) {}

  const skity::Data *Data() {
    std::call_once(data_once, [this] { data = face->GetData(); });
    return data.get();
  }

  std::shared_ptr<skity::Typeface> face;
  SkityFontMetrics metrics;
  std::once_flag data_once;
  std::shared_ptr<skity::Data> data;
};

const skity::Font &NativeFont(const textra_font_t *font) {
  return *static_cast<const skity::Font *>(textra_font_get_native_font(font));
}

textra_rect_t Bounds(const skity::Rect &rect) {
  return {rect.Left(), rect.Top(), rect.Right(), rect.Bottom()};
}

}  // namespace

textra_status_t WrapSkityTypeface(std::shared_ptr<skity::Typeface> face,
                                  void **out) {
  *out = nullptr;
  if (!face) return TEXTRA_STATUS_OK;
  *out = new (std::nothrow) ProviderTypeface(std::move(face));
  return *out ? TEXTRA_STATUS_OK : TEXTRA_STATUS_OUT_OF_MEMORY;
}

textra_status_t ImportSkityTypeface(const void *native, void **out) {
  *out = nullptr;
  if (!native) return TEXTRA_STATUS_INVALID_ARGUMENT;
#if defined(__APPLE__) && TARGET_OS_IPHONE
  return WrapSkityTypeface(
      skity::TypefaceCT::TypefaceFromCTFont(static_cast<CTFontRef>(native)),
      out);
#else
  auto *face = const_cast<skity::Typeface *>(
      static_cast<const skity::Typeface *>(native));
  return WrapSkityTypeface(face->weak_from_this().lock(), out);
#endif
}

const textra_backend_typeface_api_t *SkityTypefaceCallbacks() {
  static const auto callbacks = [] {
    textra_backend_typeface_api_t api{};
    api.struct_size = sizeof(api);
    api.version = TEXTRA_ABI_VERSION;
    api.destroy = [](void *, void *value) {
      delete static_cast<ProviderTypeface *>(value);
    };
    api.create_font = [](void *, void *value, float size, void **out) {
      auto *font = new (std::nothrow)
          skity::Font(static_cast<ProviderTypeface *>(value)->face, size);
      *out = font;
      if (!font) return TEXTRA_STATUS_OUT_OF_MEMORY;
      font->SetHinting(skity::Font::FontHinting::kSlight);
      font->SetSubpixel(true);
      font->SetBaselineSnap(true);
      return TEXTRA_STATUS_OK;
    };
    auto &font = api.font_callbacks;
    font.destroy = [](void *, void *value) {
      delete static_cast<skity::Font *>(value);
    };
    font.horizontal_advance = [](void *, const textra_font_t *value,
                                 uint16_t glyph, float *out) {
      NativeFont(value).GetWidths(&glyph, 1, out);
      return TEXTRA_STATUS_OK;
    };
    font.horizontal_advances = [](void *, const textra_font_t *value,
                                  const uint16_t *glyphs, uint32_t count,
                                  float *out) {
      if (count > std::numeric_limits<int>::max())
        return TEXTRA_STATUS_INVALID_ARGUMENT;
      if (count)
        NativeFont(value).GetWidths(glyphs, static_cast<int>(count), out);
      return TEXTRA_STATUS_OK;
    };
    font.width_bound = [](void *, const textra_font_t *value, uint16_t glyph,
                          textra_rect_t *out) {
      skity::Rect rect;
      NativeFont(value).GetWidths(&glyph, 1, nullptr, &rect);
      *out = Bounds(rect);
      return TEXTRA_STATUS_OK;
    };
    font.width_bounds = [](void *, const textra_font_t *value,
                           const uint16_t *glyphs, uint32_t count,
                           textra_rect_t *out) {
      *out = {};
      if (!count) return TEXTRA_STATUS_OK;
      if (count > std::numeric_limits<int>::max())
        return TEXTRA_STATUS_INVALID_ARGUMENT;
      auto rects =
          std::unique_ptr<skity::Rect[]>(new (std::nothrow) skity::Rect[count]);
      if (!rects) return TEXTRA_STATUS_OUT_OF_MEMORY;
      NativeFont(value).GetWidths(glyphs, static_cast<int>(count), nullptr,
                                  rects.get());
      *out = Bounds(rects[0]);
      for (uint32_t i = 1; i < count; ++i) {
        out->top = std::min(out->top, rects[i].Top());
        out->bottom = std::max(out->bottom, rects[i].Bottom());
        out->right += rects[i].Width();
      }
      return TEXTRA_STATUS_OK;
    };
    font.get_metrics = [](void *, const textra_font_t *value,
                          textra_font_metrics_t *out) {
      skity::FontMetrics metrics{};
      NativeFont(value).GetMetrics(&metrics);
      *out = textra_font_metrics_make(metrics.ascent_, metrics.descent_,
                                      textra_font_get_size(value));
      return TEXTRA_STATUS_OK;
    };
    font.em_height = [](void *, const textra_font_t *value,
                        textra_font_em_height_t *out) {
      auto *face = static_cast<ProviderTypeface *>(
          textra_font_get_native_typeface(value));
      auto em = face->metrics.GetAscentAndDescent(textra_font_get_size(value));
      *out = {sizeof(*out), em.first, em.second};
      return TEXTRA_STATUS_OK;
    };
    api.font_data = [](void *, void *value, const void **out) {
      const auto *data = static_cast<ProviderTypeface *>(value)->Data();
      *out = data ? data->RawData() : nullptr;
      return TEXTRA_STATUS_OK;
    };
    api.font_data_size = [](void *, void *value, uint64_t *out) {
      const auto *data = static_cast<ProviderTypeface *>(value)->Data();
      *out = data ? data->Size() : 0;
      return TEXTRA_STATUS_OK;
    };
    api.font_index = [](void *, void *value, int32_t *out) {
      *out = static_cast<ProviderTypeface *>(value)
                 ->face->GetFontDescriptor()
                 .collection_index;
      return TEXTRA_STATUS_OK;
    };
    api.unichar_to_glyph = [](void *, void *value, uint32_t codepoint, uint32_t,
                              uint16_t *out) {
      *out = static_cast<ProviderTypeface *>(value)->face->UnicharToGlyph(
          codepoint);
      return TEXTRA_STATUS_OK;
    };
    api.unichars_to_glyphs = [](void *, void *value, const uint32_t *codepoints,
                                uint32_t count, uint16_t *out) {
      if (count > std::numeric_limits<int>::max())
        return TEXTRA_STATUS_INVALID_ARGUMENT;
      if (count)
        static_cast<ProviderTypeface *>(value)->face->UnicharsToGlyphs(
            codepoints, static_cast<int>(count), out);
      return TEXTRA_STATUS_OK;
    };
    api.units_per_em = [](void *, void *value, uint32_t *out) {
      *out = static_cast<ProviderTypeface *>(value)->face->GetUnitsPerEm();
      return TEXTRA_STATUS_OK;
    };
    api.font_style = [](void *, void *value, textra_font_style_t *out) {
      const auto style =
          static_cast<ProviderTypeface *>(value)->face->GetFontStyle();
      out->weight = static_cast<uint16_t>(style.weight());
      out->width = static_cast<uint8_t>(style.width());
      out->slant = static_cast<textra_font_slant_t>(style.slant());
      return TEXTRA_STATUS_OK;
    };
    api.get_native_font = [](void *, void *value, const void **out) {
      const auto &face = static_cast<ProviderTypeface *>(value)->face;
#if defined(__APPLE__) && TARGET_OS_IPHONE
      *out = skity::TypefaceCT::CTFontFromTypeface(face);
#else
      *out = face.get();
#endif
      return TEXTRA_STATUS_OK;
    };
    api.supports_table_access = [](void *, void *value, textra_bool_t *out) {
      *out = static_cast<ProviderTypeface *>(value)->face->GetTableSize(
                 0x68656164) != 0;
      return TEXTRA_STATUS_OK;
    };
    api.get_table_data = [](void *, void *value, uint32_t tag, uint64_t offset,
                            uint64_t length, void *data, uint64_t *out) {
      const auto &face = static_cast<ProviderTypeface *>(value)->face;
      const auto size = face->GetTableSize(tag);
      if (!data)
        *out = size;
      else if (offset >= size)
        *out = 0;
      else
        *out = face->GetTableData(
            tag, static_cast<size_t>(offset),
            static_cast<size_t>(std::min<uint64_t>(length, size - offset)),
            data);
      return TEXTRA_STATUS_OK;
    };
    return api;
  }();
  return &callbacks;
}

}  // namespace lynx::animax::textra_capi
