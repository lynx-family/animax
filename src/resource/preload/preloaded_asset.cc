// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/resource/preload/preloaded_asset.h"

#include <utility>

#include "include/resource/bitmap.h"
#include "include/resource/raw_data.h"
#include "src/base/log/log.h"
#include "src/resource/asset/audio_asset.h"
#include "src/resource/asset/video_asset.h"
#include "src/resource/composition_loader/preloaded_asset_loader.h"
#include "src/resource/uri/uri_util.h"

namespace lynx {
namespace animax {
namespace {

// Never reported as a result.
constexpr char kAbandoned[] = "Abandoned";

}  // namespace

PreloadError PreloadError::Abandoned() { return {kAbandoned, {}}; }

bool PreloadError::IsAbandoned() const { return code == kAbandoned; }

const char* PreloadFailureCode(uint32_t loader_error, bool prepare_stage) {
  return loader_error == kNoSuchLoader ? "UnsupportedCapability"
         : prepare_stage               ? "PreparationFailed"
                                       : "LoadFailed";
}

void PreloadedAsset::Load(ResourceType type, std::string uri, uint32_t width,
                          uint32_t height, ResourceLoaderPtr loader,
                          LoadCallback done) {
  const bool image = type == ResourceType::kImage;
  ResourceRequest request{};
  request.type = image ? ResourceRequestType::kLoadBitmap
                 : type == ResourceType::kFont
                     ? ResourceRequestType::kLoadRawData
                     : ResourceRequestType::kDownloadToLocal;
  if (image) {
    request.width = width;
    request.height = height;
    request.image_size_mode = width == 0 && height == 0
                                  ? ImageSizeMode::kOriginal
                                  : ImageSizeMode::kExact;
  }
  auto font_uri = type == ResourceType::kFont ? uri : std::string{};
  request.uri_info = {
      ParseUriScheme(uri),
      image                          ? UriInfo::ContentType::kImage
      : type == ResourceType::kAudio ? UriInfo::ContentType::kAudio
      : type == ResourceType::kFont  ? UriInfo::ContentType::kFont
                                     : UriInfo::ContentType::kVideo,
      std::move(uri)};
  LoadPreloadedAsset(
      type, std::move(request), std::move(loader),
      [type, font_uri = std::move(font_uri),
       done = std::move(done)](PreloadedAssetResponse response) mutable {
        if (response.result.error) {
          done(nullptr, {PreloadFailureCode(
                             response.result.error.code,
                             response.stage == PreloadedAssetStage::kPrepare),
                         std::move(response.result.error.message)});
          return;
        }
        std::shared_ptr<PreloadedAsset> asset(
            new PreloadedAsset(type, response.payload_bytes));
        asset->bitmap_ = std::move(response.bitmap);
        asset->image_request_ = std::move(response.image_request);
        asset->font_data_ = std::move(response.font_data);
        asset->font_uri_ = std::move(font_uri);
        asset->audio_ = std::move(response.audio);
        asset->video_ = std::move(response.video);
        done(std::move(asset), {});
      });
}

PreloadedAsset::PreloadedAsset(ResourceType type, int64_t memory_usage)
    : type_(type), memory_usage_(memory_usage) {
  DCHECK(memory_usage >= 0);
}

PreloadedAsset::~PreloadedAsset() = default;

PreloadState PreloadedAsset::State() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return state_;
}

int64_t PreloadedAsset::MemoryUsage() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return memory_usage_;
}

void PreloadedAsset::Dispose() {
  std::lock_guard<std::mutex> lock(mutex_);
  if (state_ == PreloadState::kDisposed) return;
  bitmap_.reset();
  image_request_ = {};
  font_data_.reset();
  std::string{}.swap(font_uri_);
  audio_.reset();
  video_.reset();
  state_ = PreloadState::kDisposed;
  memory_usage_ = 0;
}

}  // namespace animax
}  // namespace lynx
