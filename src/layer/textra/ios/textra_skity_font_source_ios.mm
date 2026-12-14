// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/layer/textra/textra_skity_font_source.h"

#include <skity/text/ports/typeface_ct.hpp>

namespace lynx::animax::textra_capi {

textra_status_t ImportSkityTypeface(const void* native, void** out) {
  *out = nullptr;
  if (!native) return TEXTRA_STATUS_INVALID_ARGUMENT;
  return WrapSkityTypeface(skity::TypefaceCT::TypefaceFromCTFont(static_cast<CTFontRef>(native)),
                           out);
}

const void* GetNativeSkityTypeface(const std::shared_ptr<skity::Typeface>& face) {
  return skity::TypefaceCT::CTFontFromTypeface(face);
}

}  // namespace lynx::animax::textra_capi
