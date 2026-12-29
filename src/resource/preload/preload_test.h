// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_RESOURCE_PRELOAD_PRELOAD_TEST_H_
#define ANIMAX_SRC_RESOURCE_PRELOAD_PRELOAD_TEST_H_

#include <memory>
#include <string>
#include <utility>

#include "gtest/gtest.h"
#include "include/resource/bitmap.h"
#include "include/resource/raw_data.h"
#include "src/model/composition_model.h"
#include "src/parser/alpha_player_asset/alpha_player_asset_parser.h"
#include "src/resource/asset/audio_asset.h"
#include "src/resource/asset/video_asset.h"
#include "src/resource/preload/preloaded_asset.h"
#include "src/resource/preload/preloaded_composition.h"

namespace lynx {
namespace animax {

// Builds preloaded objects from prepared data without a resource loader, and
// reads what they hold.
class PreloadTest : public ::testing::Test {
 protected:
  static std::shared_ptr<PreloadedAsset> MakeImage(
      std::unique_ptr<Bitmap> bitmap, ResourceRequest request, int64_t bytes) {
    auto asset = MakeAsset(ResourceType::kImage, bytes);
    asset->bitmap_ = std::move(bitmap);
    asset->image_request_ = std::move(request);
    return asset;
  }

  static std::shared_ptr<PreloadedAsset> MakeFont(std::unique_ptr<RawData> data,
                                                  std::string uri,
                                                  int64_t bytes) {
    auto asset = MakeAsset(ResourceType::kFont, bytes);
    asset->font_data_ = std::move(data);
    asset->font_uri_ = std::move(uri);
    return asset;
  }

  static std::shared_ptr<PreloadedAsset> MakeAudio(
      std::shared_ptr<AudioAsset> audio) {
    auto asset = MakeAsset(ResourceType::kAudio, audio->GetMemoryUsageBytes());
    asset->audio_ = std::move(audio);
    return asset;
  }

  static std::shared_ptr<PreloadedAsset> MakeVideo(
      std::shared_ptr<VideoAsset> video) {
    auto asset = MakeAsset(ResourceType::kVideo, video->GetMemoryUsageBytes());
    asset->video_ = std::move(video);
    return asset;
  }

  static std::shared_ptr<PreloadedComposition> MakeComposition(
      std::shared_ptr<CompositionModel> model,
      std::shared_ptr<const AlphaPlayerConfig> config = nullptr,
      bool enable_audio = false, float scale = 1.f,
      MainResourceUriInfo source = {}) {
    return std::shared_ptr<PreloadedComposition>(
        new PreloadedComposition(std::move(model), std::move(config),
                                 std::move(source), scale, enable_audio));
  }

  static bool HoldsData(const PreloadedAsset& asset) {
    return asset.bitmap_ || asset.font_data_ || asset.audio_ || asset.video_;
  }
  static const ResourceRequest& ImageRequestOf(const PreloadedAsset& asset) {
    return asset.image_request_;
  }
  static const std::string& FontUriOf(const PreloadedAsset& asset) {
    return asset.font_uri_;
  }
  static CompositionModel* ModelOf(const PreloadedComposition& composition) {
    return composition.model_.get();
  }
  static const std::shared_ptr<AudioAsset>& PendingAudioOf(
      const PreloadedComposition& composition) {
    return composition.pending_audio_;
  }
  static const MainResourceUriInfo& SourceOf(
      const PreloadedComposition& composition) {
    return composition.source_;
  }

  static PreloadChecks Allow() {
    return {[] { return true; }, [] { return true; }};
  }

 private:
  static std::shared_ptr<PreloadedAsset> MakeAsset(ResourceType type,
                                                   int64_t bytes) {
    return std::shared_ptr<PreloadedAsset>(new PreloadedAsset(type, bytes));
  }
};

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_RESOURCE_PRELOAD_PRELOAD_TEST_H_
