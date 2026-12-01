// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_INCLUDE_PROPERTY_LAYER_PROPERTY_ANIMATION_H_
#define ANIMAX_INCLUDE_PROPERTY_LAYER_PROPERTY_ANIMATION_H_

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "base/include/closure.h"
#include "src/property/property_type.h"

namespace lynx {
namespace animax {

enum class LayerPropertyAnimationResult : uint8_t {
  kFinished = 0,
  kCancelled = 1,
  kInvalid = 2,
};

struct LayerPropertyAnimationTrack {
  LayerPropertyType property = LayerPropertyType::kUnknown;
  std::vector<std::string> key_path;
  double from = 0;
  double to = 0;
  // Normalized step time in [0, 1]. Omit to interpolate linearly.
  std::optional<double> step_at;
};

using LayerPropertyAnimationCallback =
    base::MoveOnlyClosure<void, LayerPropertyAnimationResult>;

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_INCLUDE_PROPERTY_LAYER_PROPERTY_ANIMATION_H_
