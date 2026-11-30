// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/resource/asset/image_asset.h"

#include <algorithm>

#include "src/base/monitor/trace_event.h"
#include "src/base/thread/task_runner.h"
#include "src/render/canvas.h"
#include "src/render/image_gl.h"

namespace lynx {
namespace animax {

ImageAsset::ImageAsset(ImageAssetModel info) : model_{std::move(info)} {}

void ImageAsset::SetBitmap(std::unique_ptr<Bitmap> bitmap) {
  bitmap_ = std::move(bitmap);
}

bool ImageAsset::IsPolyfill() const { return Model().file_name == "%s"; }

bool ImageAsset::IsBase64() const {
  return Model().file_name.rfind("data:", 0) == 0 &&
         Model().file_name.find("base64,") != std::string::npos;
}

bool ImageAsset::IsLoaded() const { return bitmap_ || image_; }

Image* ImageAsset::GetImage(RealContext* real_context) {
  return GetImage(real_context, /*preserve_source=*/false);
}

Image* ImageAsset::GetImage(RealContext* real_context, bool preserve_source) {
  if (image_) {
    return image_.get();
  }

  if (bitmap_) {
    ANIMAX_TRACE_EVENT_BEGIN_ASSET_ID(kPrepareImageTexture, Model().id);
    image_ = std::make_unique<ImageGL>(std::move(bitmap_), real_context);
    requires_reload_ = false;
    ANIMAX_TRACE_EVENT_END();
    if (!preserve_source) {
      // Encoded sources may be large. Only tracked uploads need them later.
      model_.file_name = std::string{};
      reload_uri_ = {};
    }
  }

  return image_.get();
}

void ImageAsset::ResetModel(ImageAssetModel info) {
  ++model_revision_;
  reload_uri_ = {};
  requires_reload_ = false;
  model_ = std::move(info);
  bitmap_ = nullptr;
  image_ = nullptr;
}

Image* UploadedImages::GetImage(const std::shared_ptr<ImageAsset>& asset,
                                RealContext* ctx) {
  const bool uploading = !asset->HasRenderImage() && asset->HasBitmap();
  auto* image = asset->GetImage(ctx, /*preserve_source=*/true);
  if (uploading && image) {
    // Bound dead entries even if this device is never lost. A new source may
    // upload again on a different backend while the old device is still live.
    if (uploads_.size() >= next_sweep_) {
      uploads_.erase(std::remove_if(uploads_.begin(), uploads_.end(),
                                    [](const Upload& upload) {
                                      auto asset = upload.asset.lock();
                                      return !asset || asset->ModelRevision() !=
                                                           upload.revision;
                                    }),
                     uploads_.end());
      next_sweep_ = uploads_.size() * 2 + 32;
    }
    uploads_.push_back({asset, asset->ModelRevision()});
  }
  return image;
}

void UploadedImages::Invalidate() {
  for (const auto& upload : uploads_) {
    auto asset = upload.asset.lock();
    if (asset && asset->ModelRevision() == upload.revision) {
      asset->ResetRenderEnvironment();
    }
  }
  uploads_.clear();
  next_sweep_ = 32;
}

}  // namespace animax
}  // namespace lynx
