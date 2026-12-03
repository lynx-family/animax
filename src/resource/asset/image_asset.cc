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
  reload_request_ = {};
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
    // Untracked until UploadedImages claims the upload.
    upload_owner_ = nullptr;
    ++upload_serial_;
    requires_reload_ = false;
    ANIMAX_TRACE_EVENT_END();
    if (!preserve_source) {
      // Encoded sources may be large. Only tracked uploads need them later.
      model_.file_name = std::string{};
      reload_request_ = {};
    }
  }

  return image_.get();
}

void ImageAsset::ResetModel(ImageAssetModel info) {
  reload_request_ = {};
  requires_reload_ = false;
  model_ = std::move(info);
  bitmap_ = nullptr;
  image_ = nullptr;
}

Image* UploadedImages::GetImage(const std::shared_ptr<ImageAsset>& asset,
                                RealContext* ctx) {
  if (asset->HasRenderImage() && asset->upload_owner_ != this) {
    // An untracked canvas or another device uploaded it; nothing would retire
    // it for this device.
    asset->ResetRenderEnvironment();
  }
  const bool uploading = !asset->HasRenderImage() && asset->HasBitmap();
  auto* image = asset->GetImage(ctx, /*preserve_source=*/true);
  if (uploading && image) {
    // Bound dead entries even if this device is never lost. An asset may
    // upload again after a reset or on a different backend while the old
    // device is still live.
    if (uploads_.size() >= next_sweep_) {
      uploads_.erase(std::remove_if(uploads_.begin(), uploads_.end(),
                                    [](const Upload& upload) {
                                      auto asset = upload.asset.lock();
                                      return !asset || asset->UploadSerial() !=
                                                           upload.serial;
                                    }),
                     uploads_.end());
      next_sweep_ = uploads_.size() * 2 + 32;
    }
    uploads_.push_back({asset, asset->UploadSerial()});
    asset->upload_owner_ = this;
  }
  return image;
}

void UploadedImages::Invalidate() {
  for (const auto& upload : uploads_) {
    auto asset = upload.asset.lock();
    // Match the upload, not the model: the same model may have been uploaded
    // again after this entry was registered.
    if (asset && asset->UploadSerial() == upload.serial) {
      asset->ResetRenderEnvironment();
    }
  }
  uploads_.clear();
  next_sweep_ = 32;
}

}  // namespace animax
}  // namespace lynx
