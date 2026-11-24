// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/jsbridge/bindings/animax/preloaded_resource.h"

#include <algorithm>
#include <array>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "include/player/animax_player.h"
#include "include/player/composition_binding.h"
#include "include/resource/bitmap.h"
#include "src/base/log/log.h"
#include "src/base/thread/task_runner.h"
#include "src/jsbridge/bindings/animax/napi_alpha_video.h"
#include "src/jsbridge/bindings/animax/napi_composition.h"
#include "src/jsbridge/bindings/animax/napi_font.h"
#include "src/jsbridge/bindings/animax/napi_image.h"
#include "src/jsbridge/bindings/animax/napi_on_assets_prepared_callback.h"
#include "src/jsbridge/bindings/animax/napi_on_resource_update_callback.h"
#include "src/jsbridge/bindings/animax/napi_preloaded_audio.h"
#include "src/jsbridge/bindings/animax/napi_task_runner.h"
#include "src/jsbridge/bindings/animax/preload_host.h"
#include "src/model/composition_model.h"
#include "src/model/layer_model.h"
#include "src/parser/alpha_player_asset/alpha_player_asset_parser.h"
#include "src/resource/asset/audio_asset.h"
#include "src/resource/asset/font_asset.h"
#include "src/resource/asset/video_asset.h"
#include "src/resource/composition_loader/preloaded_asset_loader.h"
#include "src/resource/uri/uri_util.h"
#include "third_party/binding/common/object_ref.h"

#ifdef USE_PRIMJS_NAPI
#include "third_party/napi/include/primjs_napi_defines.h"
#endif

namespace lynx {
namespace animax {
namespace {

int64_t ImagePayloadBytes(const std::unique_ptr<Bitmap>& bitmap) {
  ANIMAX_CHECK(bitmap);
  // Bitmap owns its CPU pixels but only borrows texture handles.
  if (!bitmap->Pixels()) {
    return sizeof(Bitmap);
  }
  // PixelsLength() uses uint32_t. Widen before multiplying so images at or
  // above 4 GiB do not wrap, and keep the total within ImplBase's int64_t
  // range.
  const uint64_t pixel_count =
      static_cast<uint64_t>(bitmap->Width()) * bitmap->Height();
  const uint64_t bytes_per_pixel = bitmap->BytesPerPixel();
  constexpr uint64_t kMaxPixelBytes =
      std::numeric_limits<int64_t>::max() - sizeof(Bitmap);
  ANIMAX_CHECK(pixel_count <= kMaxPixelBytes / bytes_per_pixel);
  return static_cast<int64_t>(sizeof(Bitmap) + pixel_count * bytes_per_pixel);
}

using AssetKey = std::pair<ResourceType, std::string>;

struct AssetPreparationFailure {
  std::string stage;
  std::string code;
  std::string message;
};

struct AssetPreparationSnapshot {
  std::vector<AssetKey> successes;
  std::map<AssetKey, AssetPreparationFailure> failures;
};

const char* AssetTypeName(ResourceType type) {
  switch (type) {
    case ResourceType::kImage:
      return "image";
    case ResourceType::kAudio:
      return "audio";
    case ResourceType::kVideo:
      return "video";
    case ResourceType::kFont:
      return "font";
    default:
      return "unknown";
  }
}

// Construct only on the originating JS thread. Each call gets new arrays and
// objects so a later retry cannot mutate a previously delivered snapshot.
Napi::Object PreparationReport(Napi::Env env,
                               const AssetPreparationSnapshot& snapshot) {
  auto result = Napi::Object::New(env);
  auto successes = Napi::Array::New(env, snapshot.successes.size());
  auto failures = Napi::Array::New(env, snapshot.failures.size());
  auto entry = [env](const AssetKey& key) {
    auto value = Napi::Object::New(env);
    value.Set("type", Napi::String::New(env, AssetTypeName(key.first)));
    value.Set("id", Napi::String::New(env, key.second));
    return value;
  };
  uint32_t index = 0;
  for (const auto& key : snapshot.successes) successes.Set(index++, entry(key));
  index = 0;
  for (const auto& [key, failure] : snapshot.failures) {
    auto value = entry(key);
    value.Set("stage", Napi::String::New(env, failure.stage));
    value.Set("code", Napi::String::New(env, failure.code));
    value.Set("message", Napi::String::New(env, failure.message));
    failures.Set(index++, value);
  }
  result.Set("successes", successes);
  result.Set("failures", failures);
  return result;
}

}  // namespace

struct PreloadedResource::Storage {
  explicit Storage(int64_t bytes) : memory_usage(bytes) {
    ANIMAX_CHECK(bytes >= 0);
  }
  virtual ~Storage() = default;
  virtual void Release() = 0;

  // Serializes native transfer and release with dispose, including model
  // construction, memory recounting and old payload destruction. Synchronous
  // dispose and operation enqueueing may wait for this work. The lock is not
  // held while downloading, decoding or invoking JS callbacks.
  std::mutex mutex;
  PreloadedResourceState state = PreloadedResourceState::kAvailable;
  int64_t memory_usage;
  std::weak_ptr<PreloadHost> host;
};

struct Composition::Data : PreloadedResource::Storage {
  Data() : Storage(0) {}
  void Release() override {
    model.reset();
    config.reset();
    pending_audio.reset();
    image_bytes.clear();
    font_bytes.clear();
    video_regions.clear();
    failures.clear();
    load_info = {};
  }
  // Counts prepared payloads only; the model structure is not estimated.
  // ImageAsset keeps Bitmap private, so transferred bitmap and font bytes are
  // tracked by slot.
  void Recount() {
    int64_t bytes = pending_audio ? pending_audio->GetMemoryUsageBytes() : 0;
    if (model) {
      for (const auto& entry : model->GetAudios()) {
        if (entry.second) bytes += entry.second->GetMemoryUsageBytes();
      }
      for (const auto& entry : model->GetVideos()) {
        if (entry.second) bytes += entry.second->GetMemoryUsageBytes();
      }
    }
    for (const auto& entry : image_bytes) bytes += entry.second;
    for (const auto& entry : font_bytes) bytes += entry.second;
    memory_usage = bytes;
  }

  std::shared_ptr<CompositionModel> model;
  std::shared_ptr<const AlphaPlayerConfig> config;
  std::shared_ptr<AudioAsset> pending_audio;
  CompositionLoadInfo load_info;
  std::unordered_map<std::string, int64_t> image_bytes;
  std::unordered_map<std::string, int64_t> font_bytes;
  // Regions a full JSON template declares for each video slot, recorded before
  // the slot's first replacement. A replaced asset holds regions derived from
  // its own size, which must not constrain the next video.
  struct VideoRegions {
    std::array<int32_t, 4> rgb;
    std::array<int32_t, 4> alpha;
  };
  std::unordered_map<std::string, VideoRegions> video_regions;
  // Absence plus an unprepared Asset means not attempted. Successful state is
  // read from the owned Asset; only failed attempts need a separate record.
  std::map<AssetKey, AssetPreparationFailure> failures;
  std::deque<std::shared_ptr<CompositionOperation>> updates;
};

struct PreloadedImage::Data : PreloadedResource::Storage {
  explicit Data(std::unique_ptr<Bitmap> value)
      : Storage(ImagePayloadBytes(value)), bitmap(std::move(value)) {}
  void Release() override { bitmap.reset(); }
  std::unique_ptr<Bitmap> bitmap;
};

struct PreloadedAudio::Data : PreloadedResource::Storage {
  Data(std::shared_ptr<AudioAsset> value, int64_t bytes)
      : Storage(bytes), asset(std::move(value)) {
    ANIMAX_CHECK(asset && asset.use_count() == 1);
  }
  void Release() override { asset.reset(); }
  std::shared_ptr<AudioAsset> asset;
};

struct PreloadedFont::Data : PreloadedResource::Storage {
  Data(std::unique_ptr<RawData> value, std::string source, int64_t bytes)
      : Storage(bytes), data(std::move(value)), uri(std::move(source)) {}
  void Release() override {
    data.reset();
    std::string{}.swap(uri);
  }
  std::unique_ptr<RawData> data;
  std::string uri;
};

struct PreloadedAlphaVideo::Data : PreloadedResource::Storage {
  Data(std::shared_ptr<VideoAsset> value, int64_t bytes)
      : Storage(bytes), asset(std::move(value)) {
    ANIMAX_CHECK(asset && asset.use_count() == 1);
  }
  void Release() override { asset.reset(); }
  std::shared_ptr<VideoAsset> asset;
};

namespace {
constexpr uint64_t kUpdateReferences = 0xb23db5d87f041a69;

// Owned and destroyed by the Env on its JS thread. Resource tasks never own
// ObjectRef or borrowed Impl pointers, including when Env teardown wins.
struct UpdateReferences {
  struct Entry {
    Composition* composition;
    PreloadedResource* resource;
    binding::ObjectRef composition_ref;
    binding::ObjectRef resource_ref;
  };
  std::unordered_map<uintptr_t, Entry> entries;
};

const char* UnavailableCode(PreloadedResourceState state) {
  return state == PreloadedResourceState::kDisposed ? "Destroyed" : "Consumed";
}
}  // namespace

class CompositionOperation
    : public std::enable_shared_from_this<CompositionOperation> {
 public:
  CompositionOperation(std::shared_ptr<Composition::Data> composition,
                       std::shared_ptr<PreloadedResource::Storage> resource,
                       ResourceType type, std::string id,
                       std::unique_ptr<NapiOnResourceUpdateCallback> callback,
                       Napi::Env env)
      : composition_(composition),
        resource_(std::move(resource)),
        type_(type),
        id_(std::move(id)),
        callback_(std::move(callback)),
        runner_(env),
        host_(composition->host) {}

  CompositionOperation(std::shared_ptr<Composition::Data> composition,
                       bool retry_failed,
                       std::unique_ptr<NapiOnAssetsPreparedCallback> callback,
                       Napi::Env env)
      : composition_(composition),
        type_(ResourceType::kImage),
        preparation_callback_(std::move(callback)),
        retry_failed_(retry_failed),
        runner_(env),
        host_(composition->host) {}

  CompositionOperation(std::shared_ptr<Composition::Data> composition,
                       std::string name, std::string value,
                       std::unique_ptr<NapiOnResourceUpdateCallback> callback,
                       Napi::Env env)
      : composition_(composition),
        type_(ResourceType::kUnknown),
        id_(std::move(name)),
        string_value_(std::move(value)),
        callback_(std::move(callback)),
        runner_(env),
        host_(composition->host) {}

  CompositionOperation(std::shared_ptr<Composition::Data> composition,
                       std::shared_ptr<AnimaXPlayer> player,
                       std::unique_ptr<NapiOnAssetsPreparedCallback> callback,
                       Napi::Env env)
      : composition_(composition),
        type_(ResourceType::kImage),
        preparation_callback_(std::move(callback)),
        runner_(env),
        host_(composition->host),
        player_(player) {}

  void BeginBinding(uint64_t id) {
    auto player = player_.lock();
    binding_request_ = player->BeginCompositionBinding(
        id,
        [weak = weak_from_this()](bool, std::string code, std::string message) {
          if (auto self = weak.lock()) {
            AssetPreparationSnapshot snapshot;
            if (auto data = self->composition_.lock()) {
              std::lock_guard<std::mutex> lock(data->mutex);
              snapshot = self->binding_snapshot_;
            }
            self->Complete(std::move(code), std::move(message),
                           std::move(snapshot));
          }
        });
  }

  void Start() {
    GetAnimaXResourceThread()->PostTask(
        [self = shared_from_this()] { self->Run(); });
  }

  bool IsBinding() const { return binding_request_ != nullptr; }

  // Dispose holds the storage lock. An operation that has not committed fails,
  // and reports when it reaches the queue head, after earlier results. Dispose
  // does not mark bindings, which report through their Player requests.
  bool MarkDisposed() {
    if (!IsPending()) return false;
    phase_ = Phase::kFailed;
    disposed_ = true;
    return true;
  }

  void CompleteDisposed() {
    Complete("Destroyed",
             "Composition was disposed before the operation completed");
  }

  // The request's completion takes the storage lock, so dispose calls this
  // after releasing it.
  void FailDisposedBinding() {
    binding_request_->Fail("Destroyed",
                           "Composition was disposed before binding");
  }

  // The binding creates the callback in the Env of the called method. It
  // differs from the Composition's Env only for a method borrowed from another
  // page's bindings, whose callback this queue cannot complete.
  bool CalledFrom(Napi::Env env) {
    bool valid = false;
    auto caller = CallbackEnv(&valid);
    return valid && caller == env;
  }

  // Settle a borrowed call in the caller's Env, without entering the queue.
  void RejectForeignCall() {
    bool valid = false;
    auto env = CallbackEnv(&valid);
    if (!valid) return;
    NapiTaskRunner(env).PostTask([self = shared_from_this()] {
      bool valid = false;
      auto env = self->CallbackEnv(&valid);
      if (!valid) return;
      Napi::ContextScope context_scope(env);
      Napi::HandleScope handle_scope(env);
      auto caller = PreloadHost::FromEnv(env);
      self->Deliver(env, caller && caller->IsValid(), "HostMismatch",
                    "Composition belongs to another page");
    });
  }

 private:
  enum class Phase { kPending, kCommitted, kFailed };
  bool IsPending() const {
    return binding_request_ ? binding_request_->IsPending()
                            : phase_ == Phase::kPending;
  }

  // The FIFO owns the unbound model and its storage mutex is held. Collect
  // before writing so one malformed matching layer cannot leave a partial edit.
  const char* UpdateText(Composition::Data& composition, std::string& message) {
    if (id_.find_first_not_of(" \t\r\n") == std::string::npos) {
      message = "Expected a nonempty text layer name";
      return "InvalidArgument";
    }
    auto owner = host_.lock();
    if (!owner || !owner->IsValid()) {
      message = "The composition host is unavailable";
      return "EnvironmentUnavailable";
    }
    if (composition.state != PreloadedResourceState::kAvailable) {
      message = "Composition is no longer editable";
      return UnavailableCode(composition.state);
    }
    std::vector<DocumentData*> documents;
    if (auto* model = composition.model.get()) {
      std::vector<LayerModelList*> pending{&model->GetLayers()};
      std::unordered_set<std::string> visited;
      while (!pending.empty()) {
        auto* layers = pending.back();
        pending.pop_back();
        for (const auto& layer : *layers) {
          if (!layer) continue;
          if (layer->GetLayerType() == LayerType::kPreComp) {
            const auto& id = layer->GetRefId();
            auto it = model->GetPrecomps().find(id);
            if (it != model->GetPrecomps().end() && visited.insert(id).second) {
              pending.push_back(&it->second);
            }
          } else if (layer->GetLayerType() == LayerType::kText &&
                     layer->GetName() == id_) {
            auto* text = layer->GetText();
            if (!text || text->GetKeyframes().empty()) {
              message = "A matching text layer has no editable text data";
              return "PreparationFailed";
            }
            for (const auto& frame : text->GetKeyframes()) {
              auto* start = frame ? frame->GetStartValue<Value>() : nullptr;
              auto* end = frame ? frame->GetEndValue<Value>() : nullptr;
              if (!start || start->GetValueType() != ValueType::kDocument ||
                  (end && end->GetValueType() != ValueType::kDocument)) {
                message = "A matching text layer has invalid text keyframes";
                return "PreparationFailed";
              }
              documents.push_back(static_cast<DocumentData*>(start));
              // A missing end value is valid: text animation uses the start.
              if (end) documents.push_back(static_cast<DocumentData*>(end));
            }
          }
        }
      }
    }
    if (documents.empty()) {
      message = "No used text layer matches the requested name";
      return "ResourceNotFound";
    }
    for (auto* document : documents) document->SetText(*string_value_);
    composition.Recount();
    return nullptr;
  }

  // Both native storage locks are held. This is also the cross-Composition
  // claim: a resource cannot be disposed or consumed by another transfer
  // between validation and commit. Waiting in the FIFO does not claim it.
  const char* Transfer(Composition::Data& composition, std::string& message) {
    if (id_.find_first_not_of(" \t\r\n") == std::string::npos) {
      message = "Expected a nonempty resource ID";
      return "InvalidArgument";
    }
    auto owner = host_.lock();
    if (!owner || !owner->IsValid()) {
      message = "The composition host is unavailable";
      return "EnvironmentUnavailable";
    }
    if (resource_->host.lock() != owner) {
      message = "Resource and composition belong to different hosts";
      return "HostMismatch";
    }
    if (composition.state != PreloadedResourceState::kAvailable) {
      message = "Composition is no longer editable";
      return UnavailableCode(composition.state);
    }
    if (resource_->state != PreloadedResourceState::kAvailable) {
      message = "Resource is no longer available";
      return UnavailableCode(resource_->state);
    }

    auto* model = composition.model.get();
    if (type_ == ResourceType::kImage) {
      auto image = std::static_pointer_cast<PreloadedImage::Data>(resource_);
      if (!model || model->GetImages().find(id_) == model->GetImages().end() ||
          !model->GetImages().at(id_))
        return MissingSlot(composition, message);
      if (!image->bitmap) return InvalidData(message);
      composition.image_bytes[id_] = resource_->memory_usage;
      model->GetImages().at(id_)->SetBitmap(std::move(image->bitmap));
    } else if (type_ == ResourceType::kFont) {
      auto font = std::static_pointer_cast<PreloadedFont::Data>(resource_);
      if (!model || model->GetFonts().find(id_) == model->GetFonts().end() ||
          !model->GetFonts().at(id_))
        return MissingSlot(composition, message);
      if (!font->data) return InvalidData(message);
      auto metadata = model->GetFonts().at(id_)->Model();
      metadata.path = font->uri;
      metadata.path_origin = FontPathOrigin::kFontUrl;
      // A fresh asset discards a previously parsed Font without changing the
      // old asset before all validation succeeds. SetRawData alone cannot do
      // it.
      auto replacement = std::make_shared<FontAsset>(std::move(metadata));
      composition.font_bytes[id_] = resource_->memory_usage;
      replacement->SetRawData(std::move(font->data));
      model->GetFonts().at(id_) = std::move(replacement);
      std::string{}.swap(font->uri);
    } else if (type_ == ResourceType::kAudio) {
      auto audio = std::static_pointer_cast<PreloadedAudio::Data>(resource_);
      const bool alpha_audio = composition.config && id_ == "1" &&
                               composition.load_info.enable_audio;
      if (!alpha_audio &&
          (!model || model->GetAudios().find(id_) == model->GetAudios().end() ||
           !model->GetAudios().at(id_)))
        return MissingSlot(composition, message);
      if (!audio->asset || !audio->asset->IsValid())
        return InvalidData(message);
      // Keep the prepared resource's actual source; only its slot ID changes.
      auto metadata = audio->asset->Model();
      metadata.id = id_;
      audio->asset->ResetModel(std::move(metadata));
      if (model)
        model->GetAudios().at(id_) = std::move(audio->asset);
      else
        composition.pending_audio = std::move(audio->asset);
    } else {
      auto video =
          std::static_pointer_cast<PreloadedAlphaVideo::Data>(resource_);
      const bool alpha_video = composition.config && id_ == "0";
      if (!alpha_video &&
          (!model || model->GetVideos().find(id_) == model->GetVideos().end() ||
           !model->GetVideos().at(id_)))
        return MissingSlot(composition, message);
      if (!video->asset) return InvalidData(message);
      const char* code = InstallVideo(composition, id_, video->asset, message);
      if (code) return code;
    }
    composition.failures.erase({type_, id_});
    resource_->state = PreloadedResourceState::kConsumed;
    resource_->memory_usage = 0;
    composition.Recount();
    return nullptr;
  }

  // Shared by explicit injection and default preparation. Validation and
  // AlphaPlayer construction use candidates; existing data changes only after
  // both succeed. The caller holds the Composition storage lock.
  static const char* InstallVideo(Composition::Data& composition,
                                  const std::string& id,
                                  std::shared_ptr<VideoAsset>& asset,
                                  std::string& message) {
    auto* model = composition.model.get();
    const bool alpha_video = composition.config && id == "0";
    auto metadata = asset->Model();
    metadata.id = id;
    if (alpha_video) {
      metadata.rgb_frame = composition.config->rgb_frame;
      metadata.a_frame = composition.config->alpha_frame;
    } else {
      const auto& current = model->GetVideos().at(id)->Model();
      const auto& declared =
          composition.video_regions
              .try_emplace(id,
                           Composition::Data::VideoRegions{current.rgb_frame,
                                                           current.a_frame})
              .first->second;
      metadata.rgb_frame = declared.rgb;
      metadata.a_frame = declared.alpha;
    }
    auto error = asset->ResolvePreparedModel(&metadata);
    if (error) {
      message = std::move(error.message);
      return "InvalidVideoRegion";
    }
    std::shared_ptr<CompositionModel> replacement;
    if (alpha_video) {
      auto audio = composition.pending_audio;
      if (model) {
        auto it = model->GetAudios().find("1");
        if (it != model->GetAudios().end()) audio = it->second;
      }
      replacement = AlphaPlayerAssetParser::BuildFromPreparedVideo(
          *composition.config, asset, metadata, audio,
          composition.load_info.scale, composition.load_info.enable_audio);
      if (!replacement) {
        message = "Could not construct the AlphaPlayer composition";
        return "PreparationFailed";
      }
    }
    // All fallible preparation above used local candidates. Adapt only at
    // the commit point; no read, decode or timeline change for full JSON.
    error = asset->SetPreparedModel(std::move(metadata));
    if (error) {
      message = std::move(error.message);
      return "InvalidVideoRegion";
    }
    if (replacement) {
      composition.model = std::move(replacement);
      composition.pending_audio.reset();
      asset.reset();
    } else {
      model->GetVideos().at(id) = std::move(asset);
    }
    return nullptr;
  }

  const char* MissingSlot(const Composition::Data& composition,
                          std::string& message) const {
    auto* model = composition.model.get();
    // AlphaPlayer slots exist before the first video builds the model.
    const bool alpha_slot =
        composition.config &&
        (id_ == "0" || (id_ == "1" && composition.load_info.enable_audio));
    const bool other_type =
        alpha_slot ||
        (model &&
         (model->GetImages().count(id_) || model->GetAudios().count(id_) ||
          model->GetVideos().count(id_) || model->GetFonts().count(id_)));
    message = "No matching resource slot: " + id_;
    return other_type ? "ResourceTypeMismatch" : "ResourceNotFound";
  }

  static const char* InvalidData(std::string& message) {
    message = "Prepared resource data is unavailable";
    return "PreparationFailed";
  }

  // Each Composition retains its own source. Building a request never mutates
  // the host pipeline or another Composition's relative-path state.
  std::vector<PreloadedAssetRequest> CollectRequests(Composition::Data& data) {
    std::vector<PreloadedAssetRequest> requests;
    const auto& source = data.load_info.source;
    auto add = [&](ResourceType type, const std::string& id, bool ready,
                   ResourceRequest request) {
      const AssetKey key{type, id};
      if (ready) {
        data.failures.erase(key);
        return;
      }
      if (!retry_failed_ && data.failures.count(key)) return;
      if (!request.uri_info.Valid()) {
        data.failures[key] = {"resolve", "LoadFailed",
                              "Could not resolve the default resource URI"};
        return;
      }
      request.id = id;
      request.main_uri = source.main_uri;
      requests.push_back({type, std::move(request)});
    };
    auto* model = data.model.get();
    if (model) {
      for (const auto& [id, asset] : model->GetImages()) {
        add(ResourceType::kImage, id, asset && asset->IsLoaded(),
            {.type = ResourceRequestType::kLoadBitmap,
             .uri_info =
                 asset ? UriInfoFromImageAsset(source, *asset) : UriInfo{},
             .width = asset ? asset->Model().width : 0,
             .height = asset ? asset->Model().height : 0});
      }
      for (const auto& [id, asset] : model->GetFonts()) {
        add(ResourceType::kFont, id,
            asset && (asset->IsLoaded() ||
                      asset->Model().path_origin == FontPathOrigin::kLocal),
            {.type = ResourceRequestType::kLoadRawData,
             .uri_info =
                 asset ? UriInfoFromFontAsset(source, *asset) : UriInfo{}});
      }
      if (!data.config) {
        for (const auto& [id, asset] : model->GetVideos()) {
          add(ResourceType::kVideo, id, asset && asset->IsValid(),
              {.type = ResourceRequestType::kDownloadToLocal,
               .uri_info =
                   asset ? UriInfoFromVideoAsset(source, *asset) : UriInfo{}});
        }
        if (data.load_info.enable_audio) {
          for (const auto& [id, asset] : model->GetAudios()) {
            add(ResourceType::kAudio, id, asset && asset->IsValid(),
                {.type = ResourceRequestType::kDownloadToLocal,
                 .uri_info = asset ? UriInfoFromAudioAsset(source, *asset)
                                   : UriInfo{}});
          }
        }
      }
    }
    if (data.config) {
      // AlphaPlayer keeps its original default path even after an explicit
      // visual replacement. Replacing video never implicitly replaces audio.
      const auto& path = data.config->video_path;
      const auto scheme = ParseUriScheme(path);
      const bool video_ready = model && model->GetVideos().count("0") &&
                               model->GetVideos().at("0") &&
                               model->GetVideos().at("0")->IsValid();
      add(ResourceType::kVideo, "0", video_ready,
          {.type = ResourceRequestType::kDownloadToLocal,
           .uri_info = {.scheme = scheme,
                        .content_type = UriInfo::ContentType::kVideo,
                        .uri = path}});
      if (data.load_info.enable_audio) {
        auto audio = data.pending_audio;
        if (model && model->GetAudios().count("1"))
          audio = model->GetAudios().at("1");
        add(ResourceType::kAudio, "1", audio && audio->IsValid(),
            {.type = ResourceRequestType::kDownloadToLocal,
             .uri_info = {.scheme = scheme,
                          .content_type = UriInfo::ContentType::kAudio,
                          .uri = path}});
      }
    }
    return requests;
  }

  static AssetPreparationSnapshot Snapshot(const Composition::Data& data) {
    AssetPreparationSnapshot snapshot;
    snapshot.failures = data.failures;
    auto add = [&](ResourceType type, const std::string& id, bool ready) {
      if (ready) snapshot.successes.emplace_back(type, id);
    };
    if (auto* model = data.model.get()) {
      for (const auto& [id, asset] : model->GetImages())
        add(ResourceType::kImage, id, asset && asset->IsLoaded());
      for (const auto& [id, asset] : model->GetFonts())
        add(ResourceType::kFont, id,
            asset && (asset->IsLoaded() ||
                      asset->Model().path_origin == FontPathOrigin::kLocal));
      for (const auto& [id, asset] : model->GetVideos())
        add(ResourceType::kVideo, id, asset && asset->IsValid());
      if (data.load_info.enable_audio) {
        for (const auto& [id, asset] : model->GetAudios())
          add(ResourceType::kAudio, id, asset && asset->IsValid());
      }
    } else if (data.pending_audio) {
      add(ResourceType::kAudio, "1", data.pending_audio->IsValid());
    }
    return snapshot;
  }

  void FinishPreparation(std::vector<PreloadedAssetResponse> responses,
                         std::string code = {}, std::string message = {}) {
    auto data = composition_.lock();
    if (!data) return;
    AssetPreparationSnapshot snapshot;
    {
      std::lock_guard<std::mutex> lock(data->mutex);
      if (!IsPending()) return;
      auto host = host_.lock();
      if (data->state != PreloadedResourceState::kAvailable) {
        code = UnavailableCode(data->state);
        message = "Composition is no longer editable";
      } else if (!host || !host->IsValid()) {
        code = "EnvironmentUnavailable";
        message = "The composition host is unavailable";
      }
      if (code.empty()) {
        for (auto& response : responses) {
          const AssetKey key{response.result.type, response.result.id};
          const auto& id = key.second;
          auto error = std::move(response.result.error);
          if (error) {
            const bool prepare =
                response.stage == PreloadedAssetStage::kPrepare;
            data->failures[key] = {
                prepare ? "prepare" : "load",
                error.code == kNoSuchLoader
                    ? "UnsupportedCapability"
                    : (prepare ? "PreparationFailed" : "LoadFailed"),
                std::move(error.message)};
            continue;
          }
          const char* failure = nullptr;
          std::string detail;
          // Image/font requests come from existing model entries. The FIFO and
          // availability checks above preserve those entries until publication.
          // AlphaPlayer audio, unlike images/fonts, can arrive before a model.
          if (key.first == ResourceType::kImage) {
            data->model->GetImages().at(id)->SetBitmap(
                std::move(response.bitmap));
            data->image_bytes[id] = response.payload_bytes;
          } else if (key.first == ResourceType::kFont) {
            data->model->GetFonts().at(id)->SetRawData(
                std::move(response.font_data));
            data->font_bytes[id] = response.payload_bytes;
          } else if (key.first == ResourceType::kAudio) {
            if (data->model)
              data->model->GetAudios().at(id) = std::move(response.audio);
            else
              data->pending_audio = std::move(response.audio);
          } else {
            failure = InstallVideo(*data, id, response.video, detail);
          }
          if (failure)
            data->failures[key] = {"prepare", failure, std::move(detail)};
          else
            data->failures.erase(key);
        }
        // A standalone preparation reports AlphaPlayer's main video failure in
        // its result; only binding requires the constructed model.
        if (!data->model && binding_request_) {
          code = "PreparationFailed";
          message =
              "AlphaPlayer requires a prepared main video to construct its "
              "composition";
        }
        data->Recount();
        snapshot = Snapshot(*data);
      }
      if (!binding_request_)
        phase_ = code.empty() ? Phase::kCommitted : Phase::kFailed;
      else
        binding_snapshot_ = snapshot;
    }
    if (binding_request_) {
      if (!code.empty())
        binding_request_->Fail(std::move(code), std::move(message));
      else
        SubmitBinding();
    } else {
      Complete(std::move(code), std::move(message), std::move(snapshot));
    }
  }

  void Prepare() {
    auto data = composition_.lock();
    if (!data) return;
    std::vector<PreloadedAssetRequest> requests;
    auto host = host_.lock();
    {
      std::lock_guard<std::mutex> lock(data->mutex);
      if (!IsPending()) return;
      if (data->state == PreloadedResourceState::kAvailable && host &&
          host->IsValid())
        requests = CollectRequests(*data);
    }
    if (requests.empty() || !host || !host->IsValid()) {
      FinishPreparation({});
      return;
    }
    // No storage lock is held during host access, download or preparation.
    // Queue ownership keeps the model stable; dispose can still release it.
    host->GetCapabilities(
        [self = shared_from_this(), requests = std::move(requests)](
            PreloadHostCapabilities capabilities, std::string error) mutable {
          GetAnimaXResourceThread()->PostTask(
              [self, requests = std::move(requests),
               loader = std::move(capabilities.resource_loader),
               error = std::move(error)]() mutable {
                if (!error.empty()) {
                  self->FinishPreparation({}, "EnvironmentUnavailable",
                                          std::move(error));
                  return;
                }
                auto data = self->composition_.lock();
                if (!data) return;
                {
                  std::lock_guard<std::mutex> lock(data->mutex);
                  if (!self->IsPending()) return;
                }
                LoadPreloadedAssets(
                    std::move(requests), std::move(loader),
                    [self](std::vector<PreloadedAssetResponse> results) {
                      self->FinishPreparation(std::move(results));
                    });
              });
        });
  }

  void Run() {
    if (binding_request_) {
      if (!binding_request_->IsPending()) return;
      auto data = composition_.lock();
      auto player = player_.lock();
      if (!data || !player) {
        binding_request_->Fail("Destroyed", "The player is unavailable");
        return;
      }
      float scale;
      PreloadedResourceState state;
      {
        std::lock_guard<std::mutex> lock(data->mutex);
        scale = data->load_info.scale;
        state = data->state;
      }
      if (state != PreloadedResourceState::kAvailable) {
        binding_request_->Fail(UnavailableCode(state),
                               "Composition is no longer editable");
        return;
      }
      auto error = player->ValidateCompositionBinding(binding_request_,
                                                      host_.lock(), scale);
      if (!error.IsSuccess()) {
        binding_request_->Fail(std::move(error.code), std::move(error.message));
        return;
      }
    }
    if (preparation_callback_) {
      Prepare();
      return;
    }
    auto composition = composition_.lock();
    if (!composition) return;
    std::string message;
    const char* code = nullptr;
    if (string_value_) {
      std::lock_guard<std::mutex> lock(composition->mutex);
      if (!IsPending()) return;
      code = UpdateText(*composition, message);
      phase_ = code ? Phase::kFailed : Phase::kCommitted;
    } else if (!resource_) {
      // Ownership was rejected before any source JS reference was acquired.
      // Keep the failed request in the FIFO without touching foreign storage.
      std::lock_guard<std::mutex> lock(composition->mutex);
      if (!IsPending()) return;
      code = "HostMismatch";
      message =
          "Resource and composition belong to different environments or hosts";
      phase_ = Phase::kFailed;
    } else {
      std::scoped_lock lock(composition->mutex, resource_->mutex);
      if (!IsPending()) return;
      code = Transfer(*composition, message);
      phase_ = code ? Phase::kFailed : Phase::kCommitted;
    }
    Complete(code ? code : "", std::move(message));
  }

  void SubmitBinding() {
    auto data = composition_.lock();
    auto player = player_.lock();
    if (!data || !player) {
      binding_request_->Fail("Destroyed", "The player is unavailable");
      return;
    }
    {
      std::lock_guard<std::mutex> lock(data->mutex);
      if (!IsPending()) return;
    }
    player->SubmitComposition(binding_request_, [self = shared_from_this()] {
      CompositionBindingCommitResult result;
      auto data = self->composition_.lock();
      if (!data)
        return CompositionBindingCommitResult{
            {}, "Destroyed", "Composition is unavailable"};
      std::lock_guard<std::mutex> lock(data->mutex);
      if (data->state != PreloadedResourceState::kAvailable) {
        return CompositionBindingCommitResult{
            {},
            UnavailableCode(data->state),
            "Composition is no longer editable"};
      }
      if (!data->model) {
        return CompositionBindingCommitResult{
            {}, "PreparationFailed", "Composition has no complete model"};
      }
      result.model = std::move(data->model);
      data->state = PreloadedResourceState::kConsumed;
      // Complete on JS discards the remaining bookkeeping after the atomic
      // handoff and ends this Composition's memory accounting.
      return result;
    });
  }

  void Complete(std::string code, std::string message,
                AssetPreparationSnapshot snapshot = {}) {
    // Run and dispose choose the result under the same storage lock, and a
    // binding's Player request chooses its own. Only the operation that changes
    // Pending to a final state can complete this call.
    runner_.PostTask([self = shared_from_this(), code = std::move(code),
                      message = std::move(message),
                      snapshot = std::move(snapshot)] {
      bool valid = false;
      auto env = self->CallbackEnv(&valid);
      if (!valid) return;
      Napi::ContextScope context_scope(env);
      Napi::HandleScope handle_scope(env);
      auto* references =
          env.GetInstanceData<UpdateReferences>(kUpdateReferences);
      if (!references) return;
      auto it =
          references->entries.find(reinterpret_cast<uintptr_t>(self.get()));
      if (it == references->entries.end()) return;
      auto refs = std::move(it->second);
      references->entries.erase(it);
      // Synchronize current totals, not captured deltas: dispose or a later
      // native release must never be undone by a delayed JS notification.
      if (refs.resource) refs.resource->SyncExternalMemory();
      if (self->binding_request_) {
        auto data = self->composition_.lock();
        if (code.empty() && data) {
          std::lock_guard<std::mutex> lock(data->mutex);
          data->Release();
          data->memory_usage = 0;
        }
      }
      refs.composition->SyncExternalMemory();
      auto owner = self->host_.lock();
      self->Deliver(
          env, owner && owner->IsValid() && PreloadHost::FromEnv(env) == owner,
          code, message, snapshot);
      self->Advance();
    });
  }

  // Preparation and binding report through preparation_callback_; the other
  // operations report through callback_.
  Napi::Env CallbackEnv(bool* valid) {
    return preparation_callback_ ? preparation_callback_->Env(valid)
                                 : callback_->Env(valid);
  }

  // Runs on the callback's JS thread inside its Env scopes.
  void Deliver(Napi::Env env, bool invoke, const std::string& code,
               const std::string& message,
               const AssetPreparationSnapshot& snapshot = {}) {
    if (invoke) {
      if (preparation_callback_) {
        preparation_callback_->Invoke(
            code.empty(), PreparationReport(env, snapshot), code, message);
      } else {
        callback_->Invoke(code.empty(), code, message);
      }
      return;
    }
    // Generated callbacks pop their holder only on Invoke. Page exit must
    // release it without invoking JavaScript in the departed page.
    auto* storage = env.GetInstanceData<binding::HolderStorage>(
        preparation_callback_ ? kNapiOnAssetsPreparedCallbackClassID
                              : kNapiOnResourceUpdateCallbackClassID);
    storage->PopHolder(
        preparation_callback_
            ? reinterpret_cast<uintptr_t>(preparation_callback_.get())
            : reinterpret_cast<uintptr_t>(callback_.get()));
  }

  void Advance() {
    auto composition = composition_.lock();
    if (!composition) return;
    std::shared_ptr<CompositionOperation> next;
    bool disposed = false;
    {
      std::lock_guard<std::mutex> lock(composition->mutex);
      auto& queue = composition->updates;
      auto it = std::find_if(
          queue.begin(), queue.end(),
          [this](const auto& value) { return value.get() == this; });
      if (it == queue.end()) return;
      const bool was_first = it == queue.begin();
      queue.erase(it);
      if (was_first && !queue.empty()) {
        next = queue.front();
        disposed = next->disposed_;
      }
    }
    if (!next) return;
    if (disposed) {
      next->CompleteDisposed();
    } else {
      next->Start();
    }
  }

  std::weak_ptr<Composition::Data> composition_;
  // Null for preparation, string updates or an injection Env/host mismatch.
  // Such an entry must not extend the source resource's lifetime or access its
  // Env on completion.
  std::shared_ptr<PreloadedResource::Storage> resource_;
  ResourceType type_;
  std::string id_;
  // Empty text is meaningful and must remain distinct from an operation
  // without a string.
  std::optional<std::string> string_value_;
  std::unique_ptr<NapiOnResourceUpdateCallback> callback_;
  std::unique_ptr<NapiOnAssetsPreparedCallback> preparation_callback_;
  bool retry_failed_ = false;
  NapiTaskRunner runner_;
  std::weak_ptr<PreloadHost> host_;
  std::weak_ptr<AnimaXPlayer> player_;
  std::shared_ptr<CompositionBindingRequest> binding_request_;
  AssetPreparationSnapshot binding_snapshot_;
  // Non-binding operations only; binding uses binding_request_'s state.
  // Guarded by the composition storage mutex.
  Phase phase_ = Phase::kPending;
  bool disposed_ = false;
};

PreloadedResource::PreloadedResource(std::shared_ptr<Storage> storage)
    : storage_(std::move(storage)) {}

PreloadedResourceState PreloadedResource::GetState() const {
  std::lock_guard<std::mutex> lock(storage_->mutex);
  return storage_->state;
}

int64_t PreloadedResource::GetMemoryUsage() const {
  std::lock_guard<std::mutex> lock(storage_->mutex);
  return storage_->memory_usage;
}

std::shared_ptr<PreloadHost> PreloadedResource::GetHost() const {
  std::lock_guard<std::mutex> lock(storage_->mutex);
  return storage_->host.lock();
}

void PreloadedResource::SetHost(const std::shared_ptr<PreloadHost>& host) {
  std::lock_guard<std::mutex> lock(storage_->mutex);
  storage_->host = host;
}

void PreloadedResource::SyncExternalMemory() {
  OnExternalMemoryChanged(GetMemoryUsage());
}

void PreloadedResource::OnWrapped() { SyncExternalMemory(); }

void PreloadedResource::Dispose() {
  {
    std::lock_guard<std::mutex> lock(storage_->mutex);
    if (storage_->state == PreloadedResourceState::kDisposed) return;
    storage_->Release();
    storage_->state = PreloadedResourceState::kDisposed;
    storage_->memory_usage = 0;
  }
  SyncExternalMemory();
}

Composition::Composition(std::shared_ptr<CompositionModel> model,
                         CompositionLoadInfo load_info)
    : PreloadedResource(std::make_shared<Data>()) {
  ANIMAX_CHECK(model && model.use_count() == 1);
  auto data = std::static_pointer_cast<Data>(storage_);
  data->model = std::move(model);
  data->load_info = std::move(load_info);
}

Composition::Composition(std::shared_ptr<const AlphaPlayerConfig> config,
                         CompositionLoadInfo load_info)
    : PreloadedResource(std::make_shared<Data>()) {
  ANIMAX_CHECK(config && config.use_count() == 1);
  auto data = std::static_pointer_cast<Data>(storage_);
  data->config = std::move(config);
  data->load_info = std::move(load_info);
}

Composition::~Composition() = default;

CompositionModel* Composition::GetModel() const {
  return std::static_pointer_cast<Data>(storage_)->model.get();
}

const AlphaPlayerConfig* Composition::GetAlphaPlayerConfig() const {
  return std::static_pointer_cast<Data>(storage_)->config.get();
}

const CompositionLoadInfo& Composition::GetLoadInfo() const {
  return std::static_pointer_cast<Data>(storage_)->load_info;
}

void Composition::Dispose() {
  PreloadedResource::Dispose();
  auto data = std::static_pointer_cast<Data>(storage_);
  std::shared_ptr<CompositionOperation> head;
  std::vector<std::shared_ptr<CompositionOperation>> bindings;
  {
    std::lock_guard<std::mutex> lock(data->mutex);
    // Dispose may have waited for an in-progress transfer to release its lock.
    // It does not wait for queued Resource tasks to run. Already committed
    // updates keep their success; uncommitted ones fail. Only the queue head
    // reports now, so no failure overtakes an earlier result.
    for (const auto& update : data->updates) {
      if (update->IsBinding()) {
        bindings.push_back(update);
      } else if (update->MarkDisposed() && update == data->updates.front()) {
        head = update;
      }
    }
  }
  // A binding's result follows its Player request, not this queue, so a
  // pending binding fails now and stops waiting in the Player.
  for (const auto& binding : bindings) binding->FailDisposedBinding();
  if (head) head->CompleteDisposed();
}

void Composition::EnqueueUpdate(
    std::string resource_id, PreloadedResource* resource, ResourceType type,
    std::unique_ptr<NapiOnResourceUpdateCallback> callback) {
  auto env = NapiEnv();
  auto data = std::static_pointer_cast<Data>(storage_);
  // Different page Envs can share a JS context. Inspect ownership before
  // ObtainStrongRef: foreign JS references must never enter this Env's storage.
  // NapiEnv() only reads the wrapper's stored Env pointer; it does not call
  // NAPI.
  const bool same_owner =
      resource->NapiEnv() == env && resource->GetHost() == GetHost();
  auto update = std::make_shared<CompositionOperation>(
      data, same_owner ? resource->storage_ : nullptr, type,
      std::move(resource_id), std::move(callback), env);
  EnqueueOperation(std::move(update), same_owner ? resource : nullptr);
}

void Composition::PreloadAssets(
    bool retry_failed, std::unique_ptr<NapiOnAssetsPreparedCallback> callback) {
  EnqueueOperation(std::make_shared<CompositionOperation>(
      std::static_pointer_cast<Data>(storage_), retry_failed,
      std::move(callback), NapiEnv()));
}

void Composition::Bind(std::shared_ptr<AnimaXPlayer> player,
                       uint64_t request_id,
                       std::unique_ptr<NapiOnAssetsPreparedCallback> callback) {
  auto operation = std::make_shared<CompositionOperation>(
      std::static_pointer_cast<Data>(storage_), player, std::move(callback),
      NapiEnv());
  // A borrowed call must not register with the Player, where it would
  // supersede the page's own pending request.
  if (!operation->CalledFrom(NapiEnv())) {
    operation->RejectForeignCall();
    return;
  }
  // Registration immediately supersedes an older pending Player request;
  // waiting for this Composition's FIFO must not reverse JS call order.
  operation->BeginBinding(request_id);
  EnqueueOperation(std::move(operation));
}

void Composition::EnqueueOperation(std::shared_ptr<CompositionOperation> update,
                                   PreloadedResource* resource) {
  auto env = NapiEnv();
  if (!update->CalledFrom(env)) {
    update->RejectForeignCall();
    return;
  }
  auto data = std::static_pointer_cast<Data>(storage_);
  auto* refs = env.GetInstanceData<UpdateReferences>(kUpdateReferences);
  if (!refs) {
    refs = new UpdateReferences();
    env.SetInstanceData(kUpdateReferences, refs);
  }
  refs->entries.emplace(
      reinterpret_cast<uintptr_t>(update.get()),
      UpdateReferences::Entry{
          this, resource, ObtainStrongRef(),
          resource ? resource->ObtainStrongRef() : binding::ObjectRef{}});
  bool start = false;
  {
    std::lock_guard<std::mutex> lock(data->mutex);
    // A call on an unavailable handle also waits its turn, so its failure
    // cannot overtake an earlier result. Run reports the state.
    start = data->updates.empty();
    data->updates.push_back(update);
  }
  if (start) update->Start();
}

void Composition::UpdateImage(
    std::string resource_id, PreloadedImage* image,
    std::unique_ptr<NapiOnResourceUpdateCallback> callback) {
  EnqueueUpdate(std::move(resource_id), image, ResourceType::kImage,
                std::move(callback));
}

void Composition::UpdateAudio(
    std::string resource_id, PreloadedAudio* audio,
    std::unique_ptr<NapiOnResourceUpdateCallback> callback) {
  EnqueueUpdate(std::move(resource_id), audio, ResourceType::kAudio,
                std::move(callback));
}

void Composition::UpdateVideo(
    std::string resource_id, PreloadedAlphaVideo* video,
    std::unique_ptr<NapiOnResourceUpdateCallback> callback) {
  EnqueueUpdate(std::move(resource_id), video, ResourceType::kVideo,
                std::move(callback));
}

void Composition::UpdateText(
    std::string layer_name, std::string text,
    std::unique_ptr<NapiOnResourceUpdateCallback> callback) {
  EnqueueOperation(std::make_shared<CompositionOperation>(
      std::static_pointer_cast<Data>(storage_), std::move(layer_name),
      std::move(text), std::move(callback), NapiEnv()));
}

void Composition::UpdateFont(
    std::string font_name, PreloadedFont* font,
    std::unique_ptr<NapiOnResourceUpdateCallback> callback) {
  EnqueueUpdate(std::move(font_name), font, ResourceType::kFont,
                std::move(callback));
}

PreloadedImage::PreloadedImage(std::unique_ptr<Bitmap> bitmap)
    : PreloadedResource(std::make_shared<Data>(std::move(bitmap))) {}
PreloadedImage::~PreloadedImage() = default;
const Bitmap* PreloadedImage::GetBitmap() const {
  return std::static_pointer_cast<Data>(storage_)->bitmap.get();
}

PreloadedAudio::PreloadedAudio(std::shared_ptr<AudioAsset> asset,
                               int64_t payload_bytes)
    : PreloadedResource(
          std::make_shared<Data>(std::move(asset), payload_bytes)) {}
PreloadedAudio::~PreloadedAudio() = default;
AudioAsset* PreloadedAudio::GetAsset() const {
  return std::static_pointer_cast<Data>(storage_)->asset.get();
}

PreloadedFont::PreloadedFont(std::unique_ptr<RawData> data, std::string uri,
                             int64_t payload_bytes)
    : PreloadedResource(std::make_shared<Data>(std::move(data), std::move(uri),
                                               payload_bytes)) {}
PreloadedFont::~PreloadedFont() = default;
const RawData* PreloadedFont::GetData() const {
  return std::static_pointer_cast<Data>(storage_)->data.get();
}

PreloadedAlphaVideo::PreloadedAlphaVideo(std::shared_ptr<VideoAsset> asset,
                                         int64_t payload_bytes)
    : PreloadedResource(
          std::make_shared<Data>(std::move(asset), payload_bytes)) {}
PreloadedAlphaVideo::~PreloadedAlphaVideo() = default;
VideoAsset* PreloadedAlphaVideo::GetAsset() const {
  return std::static_pointer_cast<Data>(storage_)->asset.get();
}

void InstallPreloadBindings(Napi::Env env, Napi::Object& module) {
  NapiComposition::Install(env, module);
  NapiImage::Install(env, module);
  NapiPreloadedAudio::Install(env, module);
  NapiFont::Install(env, module);
  NapiAlphaVideo::Install(env, module);
}

}  // namespace animax
}  // namespace lynx
