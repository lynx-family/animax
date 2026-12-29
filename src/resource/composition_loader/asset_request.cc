// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/resource/composition_loader/asset_request.h"

#include <utility>

#include "src/resource/asset/asset.h"
#include "src/resource/asset/audio_asset.h"
#include "src/resource/asset/font_asset.h"
#include "src/resource/asset/image_asset.h"
#include "src/resource/asset/video_asset.h"
#include "src/resource/uri/uri_util.h"

namespace lynx {
namespace animax {
namespace {

class ResourceRequestBuilder : public AssetVisitor {
 public:
  explicit ResourceRequestBuilder(const MainResourceUriInfo* main_uri_info)
      : main_uri_info_(main_uri_info) {}

  ~ResourceRequestBuilder() override = default;
  void Visit(FontAsset& asset) override {
    request_ = ResourceRequest{
        .type = ResourceRequestType::kLoadRawData,
        .uri_info = UriInfoFromFontAsset(*main_uri_info_, asset),
        .id = asset.Model().name,
        .main_uri = main_uri_info_->main_uri,
    };
  }
  void Visit(ImageAsset& asset) override {
    request_ = ResourceRequest{
        .type = ResourceRequestType::kLoadBitmap,
        .uri_info = UriInfoFromImageAsset(*main_uri_info_, asset),
        .width = asset.Model().width,
        .height = asset.Model().height,
        .id = asset.Model().id,
        .main_uri = main_uri_info_->main_uri,
    };
  }
  void Visit(VideoAsset& asset) override {
    request_ = ResourceRequest{
        .type = ResourceRequestType::kDownloadToLocal,
        .uri_info = UriInfoFromVideoAsset(*main_uri_info_, asset),
        .id = asset.Model().id,
        .main_uri = main_uri_info_->main_uri,
    };
  }
  void Visit(AudioAsset& asset) override {
    request_ = ResourceRequest{
        .type = ResourceRequestType::kDownloadToLocal,
        .uri_info = UriInfoFromAudioAsset(*main_uri_info_, asset),
        .id = asset.Model().id,
        .main_uri = main_uri_info_->main_uri,
    };
  }

  ResourceRequest ConsumeResourceRequest() { return std::move(request_); }

 private:
  const MainResourceUriInfo* main_uri_info_;
  ResourceRequest request_;
};

}  // namespace

ResourceRequest BuildAssetRequest(const MainResourceUriInfo& source,
                                  Asset& asset) {
  ResourceRequestBuilder builder{&source};
  asset.AcceptVisitor(builder);
  return builder.ConsumeResourceRequest();
}

}  // namespace animax
}  // namespace lynx
