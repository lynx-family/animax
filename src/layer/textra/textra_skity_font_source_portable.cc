// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <skity/text/typeface.hpp>

#include "src/layer/textra/textra_skity_font_source.h"

namespace lynx::animax::textra_capi {

textra_status_t ImportSkityTypeface(const void* native, void** out) {
  *out = nullptr;
  if (!native) return TEXTRA_STATUS_INVALID_ARGUMENT;
  auto* face =
      const_cast<skity::Typeface*>(static_cast<const skity::Typeface*>(native));
  return WrapSkityTypeface(face->weak_from_this().lock(), out);
}

const void* GetNativeSkityTypeface(
    const std::shared_ptr<skity::Typeface>& face) {
  return face.get();
}

}  // namespace lynx::animax::textra_capi
