// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_BRIDGE_IOS_ANIMAX_ABILITY_IOS_H_
#define ANIMAX_SRC_BRIDGE_IOS_ANIMAX_ABILITY_IOS_H_

#include <AnimaX/AnimaXContext.h>

#include "src/base/log/log.h"
#include "src/player/animax_ability.h"

namespace lynx {
namespace animax {

class AnimaXAbilityIOS : public AnimaXAbility {
 public:
  // on_composition_installed runs on the main thread.
  AnimaXAbilityIOS(AnimaXContext* context,
                   dispatch_block_t on_composition_installed)
      : context_(context), on_composition_installed_(on_composition_installed) {
    DCHECK(context);
    DCHECK(on_composition_installed);
  }

  bool IsDownsampleVideoEnabled() const override;
  void OnCompositionInstalled() override;

 private:
  AnimaXContext* context_;
  dispatch_block_t on_composition_installed_;
};

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_BRIDGE_IOS_ANIMAX_ABILITY_IOS_H_
