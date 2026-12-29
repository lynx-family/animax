// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_JSBRIDGE_BINDINGS_ANIMAX_PRELOADED_RESOURCE_H_
#define ANIMAX_SRC_JSBRIDGE_BINDINGS_ANIMAX_PRELOADED_RESOURCE_H_

#include <cstdint>
#include <memory>
#include <string>

#include "include/resource/resource_task.h"
#include "src/resource/asset/asset.h"
#include "src/resource/composition_loader/composition_task.h"
#include "third_party/binding/common/base.h"
#include "third_party/binding/napi/shim/shim_napi.h"

namespace lynx {
namespace animax {

class AnimaXPlayer;
class CompositionModel;
class PreloadHost;
class NapiOnResourceUpdateCallback;
class NapiOnAssetsPreparedCallback;
class CompositionOperation;
class PreloadedAsset;
class PreloadedAssetResource;
class PreloadedImage;
class PreloadedAudio;
class PreloadedAlphaVideo;
class PreloadedFont;

// Request snapshots needed to resolve default assets after independent loading.
struct CompositionLoadInfo {
  MainResourceUriInfo source;
  float scale = 0;
  bool enable_audio = false;
};

// JS references and external-memory notifications stay on the originating Env.
// The prepared data lives in core objects, which resource tasks reach
// independently: Env teardown can destroy the JS wrapper while a queued task
// is still completing native cleanup.
class PreloadedResource : public binding::ImplBase {
 public:
  PreloadedResource(const PreloadedResource&) = delete;
  PreloadedResource& operator=(const PreloadedResource&) = delete;

  // Set before wrapping and read on the JS thread.
  std::shared_ptr<PreloadHost> GetHost() const;
  void SetHost(const std::shared_ptr<PreloadHost>& host);

  void OnWrapped() override;

 protected:
  PreloadedResource() = default;
  virtual int64_t GetMemoryUsage() const = 0;
  void SyncExternalMemory();

 private:
  friend class CompositionOperation;

  std::weak_ptr<PreloadHost> host_;
};

// Owns a parsed model or an AlphaPlayer configuration, without a Player or
// Renderer. AlphaPlayer timing is unavailable until a prepared video is added.
// Memory accounting covers prepared payloads only, not the model structure.
class Composition : public PreloadedResource {
 public:
  explicit Composition(std::shared_ptr<CompositionModel> model,
                       CompositionLoadInfo load_info = {});
  explicit Composition(std::shared_ptr<const AlphaPlayerConfig> config,
                       CompositionLoadInfo load_info = {});
  ~Composition() override;

  void UpdateImage(std::string resource_id, PreloadedImage* image,
                   std::unique_ptr<NapiOnResourceUpdateCallback> callback);
  void UpdateAudio(std::string resource_id, PreloadedAudio* audio,
                   std::unique_ptr<NapiOnResourceUpdateCallback> callback);
  void UpdateVideo(std::string resource_id, PreloadedAlphaVideo* video,
                   std::unique_ptr<NapiOnResourceUpdateCallback> callback);
  // Edits all text keyframes in matching used layers before binding. Shares
  // the resource FIFO; a failed edit leaves every matching layer unchanged.
  void UpdateText(std::string layer_name, std::string text,
                  std::unique_ptr<NapiOnResourceUpdateCallback> callback);
  // Transfers prepared font bytes while preserving template names and style.
  // A failed transfer leaves the candidate and existing font unchanged.
  void UpdateFont(std::string font_name, PreloadedFont* font,
                  std::unique_ptr<NapiOnResourceUpdateCallback> callback);
  // Shares the injection FIFO. Reuses successful assets and retries failures
  // only when explicitly requested; it does not bind or consume the model.
  void PreloadAssets(bool retry_failed,
                     std::unique_ptr<NapiOnAssetsPreparedCallback> callback);
  // Called only by a checked receiver on this Composition's Env. The Player
  // registers the request immediately; preparation and transfer share the FIFO.
  void Bind(std::shared_ptr<AnimaXPlayer> player, uint64_t token,
            uint64_t request_id,
            std::unique_ptr<NapiOnAssetsPreparedCallback> callback);
  void Dispose() override;

 protected:
  int64_t GetMemoryUsage() const override;

 private:
  struct Data;
  friend class CompositionOperation;
  void EnqueueOperation(std::shared_ptr<CompositionOperation> operation,
                        PreloadedResource* resource = nullptr);
  void EnqueueUpdate(std::string resource_id, PreloadedAssetResource* resource,
                     std::unique_ptr<NapiOnResourceUpdateCallback> callback);

  const std::shared_ptr<Data> data_;
};

// An image, audio, font or AlphaPlayer video loaded without a template.
class PreloadedAssetResource : public PreloadedResource {
 public:
  explicit PreloadedAssetResource(std::shared_ptr<PreloadedAsset> asset);
  ~PreloadedAssetResource() override;

  void Dispose() override;

 protected:
  int64_t GetMemoryUsage() const override;

 private:
  friend class Composition;

  const std::shared_ptr<PreloadedAsset> asset_;
};

class PreloadedImage : public PreloadedAssetResource {
 public:
  using PreloadedAssetResource::PreloadedAssetResource;
};

class PreloadedAudio : public PreloadedAssetResource {
 public:
  using PreloadedAssetResource::PreloadedAssetResource;
};

// Rendering creates its Font lazily after transfer; the template still
// supplies family, name and style.
class PreloadedFont : public PreloadedAssetResource {
 public:
  using PreloadedAssetResource::PreloadedAssetResource;
};

// Owns prepared MP4 data. RGB and alpha regions come from the target
// composition when the resource is injected.
class PreloadedAlphaVideo : public PreloadedAssetResource {
 public:
  using PreloadedAssetResource::PreloadedAssetResource;
};

void InstallPreloadBindings(Napi::Env env, Napi::Object& module);

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_JSBRIDGE_BINDINGS_ANIMAX_PRELOADED_RESOURCE_H_
