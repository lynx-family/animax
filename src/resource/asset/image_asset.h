// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_RESOURCE_ASSET_IMAGE_ASSET_H_
#define ANIMAX_SRC_RESOURCE_ASSET_IMAGE_ASSET_H_

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <utility>

#include "include/resource/bitmap.h"
#include "include/resource/resource_task.h"
#include "src/render/image.h"
#include "src/resource/asset/asset.h"
#include "src/resource/asset/image_asset_model.h"

namespace lynx {
namespace animax {

class RealContext;
class UploadedImages;

class ImageAsset : public BaseAsset<ImageAsset> {
 public:
  /**
   * Constructs an ImageAsset with a specified ImageAssetModel.
   *
   * @param model ImageAssetModel used to initialize the ImageAsset.
   */
  explicit ImageAsset(ImageAssetModel model);

  ~ImageAsset() override = default;

  /**
   * Checks if the image asset has been successfully loaded.
   *
   * @return true either if the bitmap has been set or the Image has been
   * loaded.
   */
  ANIMAX_EXPORT bool IsLoaded() const;

  /**
   * Determines whether the image asset is stored in Base64 format.
   *
   * @return true if the image is in Base64 format; false otherwise.
   */
  ANIMAX_EXPORT bool IsBase64() const;

  /**
   * Checks if the image asset uses polyfill (URI for the image is left as %s).
   *
   * @return true if polyfill is used for this image; false otherwise.
   */
  bool IsPolyfill() const;

  /**
   * Sets the bitmap data and clears the previous bitmap's reload URI.
   *
   * @param bitmap Unique pointer to a Bitmap object representing the image
   * data.
   */
  ANIMAX_EXPORT void SetBitmap(std::unique_ptr<Bitmap> bitmap);

  // Legacy path for canvases without an upload list. The draw keeps a strong
  // reference so a concurrent model update cannot invalidate it.
  std::shared_ptr<Image> GetImage(RealContext* real_context);

  // The jsbridge library calls these, so they leave the default visibility.
  ANIMAX_EXPORT ImageAssetModel Model() const;
  std::pair<int32_t, int32_t> Dimensions() const;

  /**
   * Resets the ImageAssetModel with new data and unloads any currently loaded
   * image data.
   *
   * @param info New ImageAssetModel to replace the current one.
   */
  void ResetModel(ImageAssetModel info);

  bool HasBitmap() const;
  uint64_t ModelRevision() const;
  // Accept a recovery result only for the same source. Do not replace pixels
  // another context has already staged, or clear the saved source request.
  bool AcceptReloadedBitmap(uint64_t revision, ImageAsset& staging);
  // Preserve the request that loaded the displayed bitmap so a newer
  // composition or polyfill cannot redirect its recovery. A preloaded
  // replacement keeps the decode size of its first load, which may differ
  // from the slot size.
  ResourceRequest ReloadRequest() const;
  ANIMAX_EXPORT void SetReloadRequest(ResourceRequest request);

 private:
  friend class UploadedImages;

  // Shared by the caches that have a texture of this revision. The asset
  // only observes it: this marker owns neither the textures nor the caches.
  struct TrackedUpload {};

  // Callers hold mutex_.
  std::shared_ptr<Image> UploadBitmap(RealContext* context);

  mutable std::mutex mutex_;
  ImageAssetModel model_{};
  std::unique_ptr<Bitmap> bitmap_;
  ResourceRequest reload_request_;
  uint64_t model_revision_ = 0;
  bool has_uploaded_ = false;
  std::weak_ptr<TrackedUpload> tracked_upload_;
  std::shared_ptr<Image> untracked_image_;
};

// Owns the tracked textures of one GPU context. Use and destroy the cache on
// that context's GPU thread, before destroying the underlying GPU resources.
class UploadedImages {
 public:
  UploadedImages() = default;
  UploadedImages(const UploadedImages&) = delete;
  UploadedImages& operator=(const UploadedImages&) = delete;

  std::shared_ptr<Image> GetImage(const std::shared_ptr<ImageAsset>& asset,
                                  RealContext* context);
  bool HasRenderImage(const std::shared_ptr<ImageAsset>& asset) const;
  // True when this context has no current image or staged bitmap, but pixels
  // of this source revision were previously uploaded. Valid before GetImage.
  bool RequiresReload(const std::shared_ptr<ImageAsset>& asset) const;
  void Invalidate();
  size_t Size() const { return entries_.size(); }

 private:
  struct Entry {
    uint64_t revision;
    std::shared_ptr<ImageAsset::TrackedUpload> upload;
    std::shared_ptr<Image> image;
  };
  void Sweep();

  // Keyed by weak ownership so recycled asset addresses cannot hit old images.
  std::map<std::weak_ptr<ImageAsset>, Entry, std::owner_less<>> entries_;
  size_t next_sweep_ = 32;
};

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_RESOURCE_ASSET_IMAGE_ASSET_H_
