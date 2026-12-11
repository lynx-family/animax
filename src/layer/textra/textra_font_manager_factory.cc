// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/layer/textra/textra_font_manager_factory.h"

namespace lynx {
namespace animax {

textra_host::SkityFontSource CreateTextraFontManager(
    std::shared_ptr<skity::FontManager> manager) {
  return textra_host::SkityFontSource(
      manager ? std::move(manager) : skity::FontManager::RefDefault(),
      textra_host::SkityFamilyPolicy::kLegacy);
}

}  // namespace animax
}  // namespace lynx
