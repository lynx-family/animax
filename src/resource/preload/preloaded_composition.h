// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_RESOURCE_PRELOAD_PRELOADED_COMPOSITION_H_
#define ANIMAX_SRC_RESOURCE_PRELOAD_PRELOADED_COMPOSITION_H_

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "include/base/macros.h"
#include "include/resource/loader.h"
#include "include/resource/unzip_task.h"
#include "include/resource/uri_info.h"
#include "src/resource/preload/preloaded_asset.h"

namespace lynx {
namespace animax {

class AnimaXPlayer;
class AudioAsset;
class CompositionBindingRequest;
class CompositionModel;
class PreloadHost;  // Opaque here; defined by the NAPI layer.
class VideoAsset;
struct AlphaPlayerConfig;
struct PreloadedAssetRequest;
struct PreloadedAssetResponse;

using UnzipLoaderPtr = Loader<UnzipRequest, UnzipResponse>::Ptr;

// Options for loading a composition.
struct PreloadCompositionOptions {
  bool enable_audio = false;
  std::string image_folder;
  std::unordered_map<std::string, std::string> src_polyfill;
};

// Per-asset result of default asset preparation. Successes carry only type
// and ID. Failures are ordered by type, then ID.
struct PreloadAssetReport {
  struct Item {
    ResourceType type;
    std::string id;
    std::string stage;  // Failures only: "resolve", "load" or "prepare".
    std::string code;
    std::string message;
  };
  std::vector<Item> successes;
  std::vector<Item> failures;
};

// What asynchronous operations need from the host. Supplied by the caller.
struct PreloadHooks {
  using LoaderCallback = std::function<void(ResourceLoaderPtr, std::string)>;
  // Must be set. Gets the host's current resource loader, or an error message.
  // Called only when something has to be loaded, so a composition with
  // nothing to load never asks the host. The callback it receives must be
  // called exactly once.
  std::function<void(LoaderCallback)> acquire_loader;
  // still_pending is called once, under the lock right before results are
  // installed. host_valid is also checked before anything is requested.
  PreloadChecks checks;
};

// A parsed model, or an AlphaPlayer configuration waiting for its video, that
// no Player owns yet. The caller serializes Replace, UpdateText,
// PrepareDefaultAssets and Bind on one composition, and starts each only after
// the previous asynchronous operation has finished: PrepareDefaultAssets when
// `done` runs, and a binding when its request has a result, including when the
// request is cancelled or superseded by a newer one. If they overlap, a default
// asset that arrives late overwrites a replaced one. Only Dispose, State and
// MemoryUsage can be called at any time from any thread. The methods that
// callers in other libraries use are exported.
class PreloadedComposition
    : public std::enable_shared_from_this<PreloadedComposition> {
 public:
  using LoadCallback =
      std::function<void(std::shared_ptr<PreloadedComposition>, PreloadError)>;
  using PrepareCallback = std::function<void(PreloadAssetReport, PreloadError)>;

  // Loads and parses the model only; default assets are not loaded. The
  // caller ensures that resource_loader is not null, and that unzip_loader is
  // not null when the source is a ZIP. Call on the Resource thread. `done`
  // runs on the Resource thread.
  ANIMAX_EXPORT static void Load(std::string uri,
                                 PreloadCompositionOptions options,
                                 ResourceLoaderPtr resource_loader,
                                 UnzipLoaderPtr unzip_loader, float scale,
                                 LoadCallback done);

  ~PreloadedComposition();
  PreloadedComposition(const PreloadedComposition&) = delete;
  PreloadedComposition& operator=(const PreloadedComposition&) = delete;

  // Moves the asset's data into the resource slot `id`. Synchronous. On
  // failure nothing changes and the asset stays available.
  ANIMAX_EXPORT PreloadError Replace(const std::string& id,
                                     PreloadedAsset& asset,
                                     const PreloadChecks& checks);
  // Edits every text keyframe of each used text layer named `layer_name`, or
  // none of them.
  ANIMAX_EXPORT PreloadError UpdateText(const std::string& layer_name,
                                        const std::string& text,
                                        const PreloadChecks& checks);

  // Loads the template's default assets that are not ready yet, and records
  // each failure. Assets that failed before are retried only with retry_failed.
  // An asset failure does not fail the call; the report lists it. Call on the
  // Resource thread, holding a strong reference to the composition and no lock
  // that `done` or the hooks take. `done` must be set, and runs once on the
  // Resource thread; when something has to be loaded, only after the
  // acquire_loader callback and every load have answered, with no timeout. It
  // gets an abandoned error if still_pending returned false or the composition
  // was destroyed because its last reference was released. After Dispose it
  // gets a Destroyed error and an empty report. It can run before this call
  // returns, for example when there is nothing to load.
  ANIMAX_EXPORT void PrepareDefaultAssets(bool retry_failed, PreloadHooks hooks,
                                          PrepareCallback done);

  // Validates the request against the player, prepares default assets and
  // hands the model over. The result is reported through the request, which
  // the caller got from AnimaXPlayer::BeginCompositionBinding. The request,
  // not hooks.checks.still_pending, tells whether the binding still counts.
  // Call on the Resource thread, holding a strong reference to the composition
  // and no lock that `prepared`, the hooks or the request's completion take:
  // the result of a failed binding, and `prepared` when there is nothing to
  // load, can arrive before this call returns.
  // `prepared` must be set. It receives the report on the Resource thread
  // with no lock held, usually before the result so that the result can carry
  // it. If the request is cancelled concurrently, replaced by a newer request,
  // or its player is destroyed, the result can come first and `prepared` later
  // or not at all, so the caller synchronizes the data `prepared` writes. If
  // the composition is destroyed because its last reference was released
  // before the model is handed over, the request fails with Destroyed, and
  // `prepared` is not called if it has not run yet. If Dispose is called while
  // default assets are being prepared, `prepared` still receives an empty
  // report, and then the request fails with Destroyed. As with `done` in
  // PrepareDefaultAssets, when something has to be loaded `prepared` runs only
  // after the acquire_loader callback and every load have answered, with no
  // timeout.
  ANIMAX_EXPORT void Bind(std::shared_ptr<AnimaXPlayer> player,
                          std::shared_ptr<CompositionBindingRequest> request,
                          std::shared_ptr<PreloadHost> owner,
                          PreloadHooks hooks,
                          std::function<void(PreloadAssetReport)> prepared);

  PreloadState State() const;
  // Bytes of prepared data in the composition; the model structure is not
  // estimated.
  ANIMAX_EXPORT int64_t MemoryUsage() const;
  // Releases the model. Later operations fail with Destroyed. A binding in
  // progress does not end here: its request fails with Destroyed only after
  // loading returns. A caller that needs it to end sooner fails the request
  // itself.
  ANIMAX_EXPORT void Dispose();

 private:
  friend class PreloadTest;

  // Regions a full JSON template declares for a video slot, recorded before
  // the slot's first replacement.
  struct VideoRegions {
    std::array<int32_t, 4> rgb;
    std::array<int32_t, 4> alpha;
  };
  using AssetKey = std::pair<ResourceType, std::string>;
  struct Failure {
    std::string stage;
    std::string code;
    std::string message;
  };
  struct Preparation;

  PreloadedComposition(std::shared_ptr<CompositionModel> model,
                       std::shared_ptr<const AlphaPlayerConfig> config,
                       MainResourceUriInfo source, float scale,
                       bool enable_audio);

  // The caller holds mutex_ for the following.
  PreloadError TransferImage(const std::string& id, PreloadedAsset& asset);
  PreloadError TransferFont(const std::string& id, PreloadedAsset& asset);
  PreloadError TransferAudio(const std::string& id, PreloadedAsset& asset);
  PreloadError InstallVideo(const std::string& id,
                            std::shared_ptr<VideoAsset>& asset);
  PreloadError MissingSlot(const std::string& id) const;
  void Recount();
  std::vector<PreloadedAssetRequest> CollectRequests(bool retry_failed);
  void Install(PreloadedAssetResponse& response);
  PreloadAssetReport Report() const;
  // Releases everything but the state. Small enough to run inside the
  // Player's binding lock.
  void Release();

  // Preparation steps, in order. The binding steps report through the
  // request; standalone preparation reports through its callback.
  void Prepare(std::shared_ptr<Preparation> preparation);
  void FinishPreparation(std::shared_ptr<Preparation> preparation,
                         std::vector<PreloadedAssetResponse> responses,
                         std::string code = {}, std::string message = {});
  void SubmitBinding(std::shared_ptr<Preparation> preparation);

  // Serializes changes to the model with dispose, including model
  // construction, memory recounting and old data destruction. Not held while
  // loading.
  mutable std::mutex mutex_;
  PreloadState state_ = PreloadState::kAvailable;
  int64_t memory_usage_ = 0;
  std::shared_ptr<CompositionModel> model_;
  std::shared_ptr<const AlphaPlayerConfig> config_;
  // AlphaPlayer audio that arrived before the video built the model.
  std::shared_ptr<AudioAsset> pending_audio_;
  // Kept per composition so resolving a request never touches another
  // composition's relative-path state.
  MainResourceUriInfo source_;
  float scale_;
  bool enable_audio_;
  // ImageAsset keeps its Bitmap private, so transferred image and font bytes
  // are tracked by slot.
  std::unordered_map<std::string, int64_t> image_bytes_;
  std::unordered_map<std::string, int64_t> font_bytes_;
  // A replaced video holds regions derived from its own size, which must not
  // constrain the next video in the same slot.
  std::unordered_map<std::string, VideoRegions> video_regions_;
  // Absence plus an unprepared asset means not attempted. A successful state
  // is read from the asset; only failed attempts need a record.
  std::map<AssetKey, Failure> failures_;
};

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_RESOURCE_PRELOAD_PRELOADED_COMPOSITION_H_
