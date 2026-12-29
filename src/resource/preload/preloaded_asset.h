// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_RESOURCE_PRELOAD_PRELOADED_ASSET_H_
#define ANIMAX_SRC_RESOURCE_PRELOAD_PRELOADED_ASSET_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include "include/base/macros.h"
#include "include/resource/loader.h"
#include "include/resource/resource_task.h"
#include "src/resource/asset/asset.h"

namespace lynx {
namespace animax {

class AudioAsset;
class Bitmap;
class RawData;
class VideoAsset;

using ResourceLoaderPtr = Loader<ResourceRequest, ResourceResponse>::Ptr;

// An empty code means success. Codes and messages are the same as those the
// native bridge returns today.
struct PreloadError {
  std::string code;
  std::string message;

  // The caller withdrew the operation: nothing changed, and the result must not
  // be reported.
  static PreloadError Abandoned();

  bool IsSuccess() const { return code.empty(); }
  ANIMAX_EXPORT bool IsAbandoned() const;
};

// Checked under the composition's lock before anything is validated or
// changed. Once still_pending returns true, the caller can no longer withdraw
// the operation: its result is decided under the same lock.
// Both callbacks must be set. They can run while the composition's lock is
// held, and during Replace the asset's lock as well. They must not call the
// composition or the asset, and the caller must not call either of them while
// holding a lock that the callbacks take.
struct PreloadChecks {
  std::function<bool()> still_pending;  // false: abandon without reporting
  std::function<bool()> host_valid;     // false: EnvironmentUnavailable
};

// Consumption transfers the data to a composition; it is not disposal.
enum class PreloadState { kAvailable, kConsumed, kDisposed };

// The error code for an asset that failed to load or prepare. Only a missing
// loader means the host cannot load this kind of resource.
const char* PreloadFailureCode(uint32_t loader_error, bool prepare_stage);

// An image, audio, font or AlphaPlayer video prepared without a template.
// Thread-safe. The methods that callers in other libraries use are exported.
class PreloadedAsset {
 public:
  using LoadCallback =
      std::function<void(std::shared_ptr<PreloadedAsset>, PreloadError)>;

  // Loads with the given resource loader and validates the result strictly.
  // For an image, width and height are both 0 to keep its original size, or
  // both between 1 and INT32_MAX; the caller validates them. `done` runs on
  // the Resource thread.
  ANIMAX_EXPORT static void Load(ResourceType type, std::string uri,
                                 uint32_t width, uint32_t height,
                                 ResourceLoaderPtr loader, LoadCallback done);

  ~PreloadedAsset();
  PreloadedAsset(const PreloadedAsset&) = delete;
  PreloadedAsset& operator=(const PreloadedAsset&) = delete;

  ResourceType Type() const { return type_; }
  PreloadState State() const;
  // Bytes of prepared data this asset still owns.
  ANIMAX_EXPORT int64_t MemoryUsage() const;
  ANIMAX_EXPORT void Dispose();

 private:
  // The native bridge moves the data into its composition.
  friend class CompositionOperation;
  friend class PreloadTest;

  PreloadedAsset(ResourceType type, int64_t memory_usage);

  const ResourceType type_;
  // Serializes transfer to a composition with dispose. Not held while loading.
  mutable std::mutex mutex_;
  PreloadState state_ = PreloadState::kAvailable;
  int64_t memory_usage_;
  std::unique_ptr<Bitmap> bitmap_;
  // The request that decoded the bitmap; recovery must repeat its size.
  ResourceRequest image_request_;
  std::unique_ptr<RawData> font_data_;
  std::string font_uri_;
  std::shared_ptr<AudioAsset> audio_;
  std::shared_ptr<VideoAsset> video_;
};

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_RESOURCE_PRELOAD_PRELOADED_ASSET_H_
