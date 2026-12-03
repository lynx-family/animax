// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/resource/asset/image_asset.h"

#include "src/base/monitor/trace_event.h"
#include "src/render/image_gl.h"

namespace lynx {
namespace animax {

ImageAsset::ImageAsset(ImageAssetModel info) : model_{std::move(info)} {}

void ImageAsset::SetBitmap(std::unique_ptr<Bitmap> bitmap) {
  std::lock_guard<std::mutex> lock(mutex_);
  bitmap_ = std::move(bitmap);
  reload_request_ = {};
}

bool ImageAsset::AcceptReloadedBitmap(uint64_t revision, ImageAsset& staging) {
  if (this == &staging) {
    return false;
  }
  std::scoped_lock lock(mutex_, staging.mutex_);
  if (revision != model_revision_ || bitmap_ || !staging.bitmap_) {
    return false;
  }
  bitmap_ = std::move(staging.bitmap_);
  return true;
}

bool ImageAsset::IsPolyfill() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return model_.file_name == "%s";
}

bool ImageAsset::IsBase64() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return model_.file_name.rfind("data:", 0) == 0 &&
         model_.file_name.find("base64,") != std::string::npos;
}

bool ImageAsset::IsLoaded() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return bitmap_ || untracked_image_ || !tracked_upload_.expired();
}

bool ImageAsset::HasBitmap() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return bitmap_ != nullptr;
}

uint64_t ImageAsset::ModelRevision() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return model_revision_;
}

ImageAssetModel ImageAsset::Model() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return model_;
}

std::pair<int32_t, int32_t> ImageAsset::Dimensions() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return {model_.width, model_.height};
}

ResourceRequest ImageAsset::ReloadRequest() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return reload_request_;
}

void ImageAsset::SetReloadRequest(ResourceRequest request) {
  std::lock_guard<std::mutex> lock(mutex_);
  reload_request_ = std::move(request);
}

std::shared_ptr<Image> ImageAsset::UploadBitmap(RealContext* context) {
  ANIMAX_TRACE_EVENT_BEGIN_ASSET_ID(kPrepareImageTexture, model_.id);
  auto image = std::make_shared<ImageGL>(std::move(bitmap_), context);
  has_uploaded_ = true;
  ANIMAX_TRACE_EVENT_END();
  return image;
}

std::shared_ptr<Image> ImageAsset::GetImage(RealContext* real_context) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!untracked_image_ && bitmap_) {
    untracked_image_ = UploadBitmap(real_context);
    // Keep the existing source-retention policy for legacy canvases.
    model_.file_name = std::string{};
    reload_request_ = {};
  }
  return untracked_image_;
}

void ImageAsset::ResetModel(ImageAssetModel info) {
  std::shared_ptr<Image> old_image;
  std::unique_ptr<Bitmap> old_bitmap;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    ++model_revision_;
    model_ = std::move(info);
    reload_request_ = {};
    has_uploaded_ = false;
    tracked_upload_.reset();
    old_bitmap = std::move(bitmap_);
    old_image = std::move(untracked_image_);
  }
}

std::shared_ptr<Image> UploadedImages::GetImage(
    const std::shared_ptr<ImageAsset>& asset, RealContext* context) {
  auto it = entries_.find(asset);
  std::shared_ptr<Image> image;
  std::shared_ptr<ImageAsset::TrackedUpload> upload;
  uint64_t revision;
  {
    std::lock_guard<std::mutex> lock(asset->mutex_);
    revision = asset->model_revision_;
    if (it != entries_.end() && it->second.revision == revision) {
      return it->second.image;
    }
    if (asset->bitmap_) {
      image = asset->UploadBitmap(context);
      upload = asset->tracked_upload_.lock();
      if (!upload) {
        upload = std::make_shared<ImageAsset::TrackedUpload>();
        asset->tracked_upload_ = upload;
      }
    }
  }

  // Only this GPU thread may retire its previous revision. A draw holding the
  // old image can finish even if the source is replaced in the meantime.
  if (it != entries_.end()) {
    entries_.erase(it);
  }
  if (image) {
    if (entries_.size() >= next_sweep_) {
      Sweep();
    }
    entries_.emplace(asset, Entry{revision, std::move(upload), image});
  }
  return image;
}

bool UploadedImages::HasRenderImage(
    const std::shared_ptr<ImageAsset>& asset) const {
  auto it = entries_.find(asset);
  return it != entries_.end() && it->second.revision == asset->ModelRevision();
}

bool UploadedImages::RequiresReload(
    const std::shared_ptr<ImageAsset>& asset) const {
  auto it = entries_.find(asset);
  std::lock_guard<std::mutex> lock(asset->mutex_);
  return asset->has_uploaded_ && !asset->bitmap_ &&
         (it == entries_.end() ||
          it->second.revision != asset->model_revision_);
}

void UploadedImages::Sweep() {
  for (auto it = entries_.begin(); it != entries_.end();) {
    auto asset = it->first.lock();
    if (!asset || it->second.revision != asset->ModelRevision()) {
      it = entries_.erase(it);
    } else {
      ++it;
    }
  }
  next_sweep_ = entries_.size() * 2 + 32;
}

void UploadedImages::Invalidate() {
  entries_.clear();
  next_sweep_ = 32;
}

}  // namespace animax
}  // namespace lynx
