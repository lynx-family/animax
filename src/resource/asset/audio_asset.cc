// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/resource/asset/audio_asset.h"

namespace lynx {
namespace animax {

AudioAsset::AudioAsset(AudioAssetModel model) : model_{std::move(model)} {}

const AudioAssetModel &AudioAsset::Model() const { return model_; }

void AudioAsset::ResetModel(AudioAssetModel info) { model_ = std::move(info); }

bool AudioAsset::IsValid() { return is_valid_; }

int64_t AudioAsset::GetMemoryUsageBytes() const {
  return sizeof(AudioAsset) + model_.id.capacity() +
         model_.dir_name.capacity() + model_.file_name.capacity() +
         model_.sync_to.capacity() + file_path_.capacity();
}

}  // namespace animax
}  // namespace lynx
