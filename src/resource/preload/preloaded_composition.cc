// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/resource/preload/preloaded_composition.h"

#include <unordered_set>
#include <utility>
#include <vector>

#include "include/player/animax_player.h"
#include "include/player/composition_binding.h"
#include "include/resource/bitmap.h"
#include "include/resource/raw_data.h"
#include "src/base/log/log.h"
#include "src/base/thread/task_runner.h"
#include "src/model/composition_model.h"
#include "src/model/layer_model.h"
#include "src/parser/alpha_player_asset/alpha_player_asset_parser.h"
#include "src/resource/asset/audio_asset.h"
#include "src/resource/asset/font_asset.h"
#include "src/resource/asset/image_asset.h"
#include "src/resource/asset/video_asset.h"
#include "src/resource/composition_loader/asset_request.h"
#include "src/resource/composition_loader/composition_model_pipeline.h"
#include "src/resource/composition_loader/preloaded_asset_loader.h"
#include "src/resource/uri/uri_util.h"

namespace lynx {
namespace animax {
namespace {

const char* UnavailableCode(PreloadState state) {
  return state == PreloadState::kDisposed ? "Destroyed" : "Consumed";
}

bool IsBlank(const std::string& value) {
  return value.find_first_not_of(" \t\r\n") == std::string::npos;
}

}  // namespace

// One default asset preparation, alone or as part of a binding.
struct PreloadedComposition::Preparation {
  bool retry_failed = false;
  PreloadHooks hooks;
  // Binding only. The request's own state tells whether the binding counts.
  std::shared_ptr<CompositionBindingRequest> request;
  std::weak_ptr<AnimaXPlayer> player;
  std::function<void(PreloadAssetReport)> prepared;
  // Standalone preparation only.
  PrepareCallback done;

  // Standalone preparation reports an abandoned error. A binding's request
  // reports its own result; one still pending here belongs to a composition
  // that is gone, so it fails with Destroyed.
  void Abandon() {
    if (request)
      request->Fail("Destroyed", "Composition is unavailable");
    else
      done({}, PreloadError::Abandoned());
  }
};

void PreloadedComposition::Load(std::string uri,
                                PreloadCompositionOptions options,
                                ResourceLoaderPtr resource_loader,
                                UnzipLoaderPtr unzip_loader, float scale,
                                LoadCallback done) {
  // Reuse the given loaders, but keep pipeline options and source metadata
  // local to this request.
  auto pipeline = CompositionModelPipeline::MakeForPreload(
      std::move(resource_loader), std::move(unzip_loader),
      options.enable_audio);
  pipeline->LoadCompositionModelOnlyFromURI(
      std::move(uri), scale,
      [pipeline, options = std::move(options), scale, done = std::move(done)](
          CompositionModelResponse result, LoaderError error) mutable {
        if (error || (!result.model && !result.alpha_player_config)) {
          // Match PreloadedAsset: only a missing capability is unsupported.
          const char* code =
              error.code == kNoSuchLoader             ? "UnsupportedCapability"
              : error.code == kCompositionParserError ? "ParseFailed"
                                                      : "LoadFailed";
          done(nullptr,
               {code, error.message.empty() ? "Composition loading failed"
                                            : std::move(error.message)});
          return;
        }
        MainResourceUriInfo source;
        source.base_uri = std::move(result.base_uri);
        source.zip_parent = std::move(result.zip_parent);
        source.image_folder = std::move(options.image_folder);
        source.polyfill = std::move(options.src_polyfill);
        source.main_uri = std::move(result.main_uri);
        // AlphaPlayer packages retain only validated configuration here.
        // Accounting starts when prepared data is added.
        std::shared_ptr<PreloadedComposition> composition(
            new PreloadedComposition(
                std::move(result.model), std::move(result.alpha_player_config),
                std::move(source), scale, options.enable_audio));
        done(std::move(composition), {});
      });
}

PreloadedComposition::PreloadedComposition(
    std::shared_ptr<CompositionModel> model,
    std::shared_ptr<const AlphaPlayerConfig> config, MainResourceUriInfo source,
    float scale, bool enable_audio)
    : model_(std::move(model)),
      config_(std::move(config)),
      source_(std::move(source)),
      scale_(scale),
      enable_audio_(enable_audio) {
  DCHECK(model_ || config_);
}

PreloadedComposition::~PreloadedComposition() = default;

PreloadState PreloadedComposition::State() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return state_;
}

int64_t PreloadedComposition::MemoryUsage() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return memory_usage_;
}

void PreloadedComposition::Dispose() {
  // Destroyed after unlocking: a model can own many decoded images.
  std::shared_ptr<CompositionModel> model;
  std::lock_guard<std::mutex> lock(mutex_);
  if (state_ == PreloadState::kDisposed) return;
  model = std::move(model_);
  Release();
  state_ = PreloadState::kDisposed;
}

void PreloadedComposition::Release() {
  config_.reset();
  pending_audio_.reset();
  image_bytes_.clear();
  font_bytes_.clear();
  video_regions_.clear();
  failures_.clear();
  source_ = {};
  memory_usage_ = 0;
}

PreloadError PreloadedComposition::Replace(const std::string& id,
                                           PreloadedAsset& asset,
                                           const PreloadChecks& checks) {
  // Holding both locks is also the claim across compositions: the asset cannot
  // be disposed or taken by another composition between validation and commit.
  std::scoped_lock lock(mutex_, asset.mutex_);
  if (!checks.still_pending()) return PreloadError::Abandoned();
  if (IsBlank(id))
    return {"InvalidArgument", "Expected a nonempty resource ID"};
  if (!checks.host_valid())
    return {"EnvironmentUnavailable", "The composition host is unavailable"};
  if (state_ != PreloadState::kAvailable)
    return {UnavailableCode(state_), "Composition is no longer editable"};
  if (asset.state_ != PreloadState::kAvailable)
    return {UnavailableCode(asset.state_), "Resource is no longer available"};

  PreloadError error;
  switch (asset.type_) {
    case ResourceType::kImage:
      error = TransferImage(id, asset);
      break;
    case ResourceType::kFont:
      error = TransferFont(id, asset);
      break;
    case ResourceType::kAudio:
      error = TransferAudio(id, asset);
      break;
    default: {
      const bool alpha_video = config_ && id == "0";
      if (!alpha_video &&
          (!model_ ||
           model_->GetVideos().find(id) == model_->GetVideos().end() ||
           !model_->GetVideos().at(id))) {
        error = MissingSlot(id);
      } else {
        error = InstallVideo(id, asset.video_);
      }
      break;
    }
  }
  if (!error.IsSuccess()) return error;
  asset.state_ = PreloadState::kConsumed;
  asset.memory_usage_ = 0;
  Recount();
  return {};
}

PreloadError PreloadedComposition::TransferImage(const std::string& id,
                                                 PreloadedAsset& asset) {
  if (!model_ || model_->GetImages().find(id) == model_->GetImages().end() ||
      !model_->GetImages().at(id))
    return MissingSlot(id);
  image_bytes_[id] = asset.memory_usage_;
  auto& image = *model_->GetImages().at(id);
  image.SetBitmap(std::move(asset.bitmap_));
  image.SetReloadRequest(std::exchange(asset.image_request_, {}));
  return {};
}

PreloadError PreloadedComposition::TransferFont(const std::string& id,
                                                PreloadedAsset& asset) {
  if (!model_ || model_->GetFonts().find(id) == model_->GetFonts().end() ||
      !model_->GetFonts().at(id))
    return MissingSlot(id);
  auto metadata = model_->GetFonts().at(id)->Model();
  metadata.path = asset.font_uri_;
  metadata.path_origin = FontPathOrigin::kFontUrl;
  // A fresh asset discards a previously parsed Font without changing the old
  // asset before all validation succeeds. SetRawData alone cannot do it.
  auto replacement = std::make_shared<FontAsset>(std::move(metadata));
  font_bytes_[id] = asset.memory_usage_;
  replacement->SetRawData(std::move(asset.font_data_));
  model_->GetFonts().at(id) = std::move(replacement);
  std::string{}.swap(asset.font_uri_);
  return {};
}

PreloadError PreloadedComposition::TransferAudio(const std::string& id,
                                                 PreloadedAsset& asset) {
  const bool alpha_audio = config_ && id == "1" && enable_audio_;
  if (!alpha_audio &&
      (!model_ || model_->GetAudios().find(id) == model_->GetAudios().end() ||
       !model_->GetAudios().at(id)))
    return MissingSlot(id);
  // Keep the prepared resource's actual source; only its slot ID changes.
  auto metadata = asset.audio_->Model();
  metadata.id = id;
  asset.audio_->ResetModel(std::move(metadata));
  if (model_)
    model_->GetAudios().at(id) = std::move(asset.audio_);
  else
    pending_audio_ = std::move(asset.audio_);
  return {};
}

// Validation and AlphaPlayer construction use candidates; existing data
// changes only after both succeed.
PreloadError PreloadedComposition::InstallVideo(
    const std::string& id, std::shared_ptr<VideoAsset>& asset) {
  const bool alpha_video = config_ && id == "0";
  auto metadata = asset->Model();
  metadata.id = id;
  if (alpha_video) {
    metadata.rgb_frame = config_->rgb_frame;
    metadata.a_frame = config_->alpha_frame;
  } else {
    const auto& current = model_->GetVideos().at(id)->Model();
    const auto& declared =
        video_regions_
            .try_emplace(id, VideoRegions{current.rgb_frame, current.a_frame})
            .first->second;
    metadata.rgb_frame = declared.rgb;
    metadata.a_frame = declared.alpha;
  }
  std::shared_ptr<CompositionModel> replacement;
  if (alpha_video) {
    // The AlphaPlayer model is built from the resolved regions.
    auto error = asset->ResolvePreparedModel(&metadata);
    if (error) return {"InvalidVideoRegion", std::move(error.message)};
    auto audio = pending_audio_;
    if (model_) {
      auto it = model_->GetAudios().find("1");
      if (it != model_->GetAudios().end()) audio = it->second;
    }
    replacement = AlphaPlayerAssetParser::BuildFromPreparedVideo(
        *config_, asset, metadata, audio, scale_, enable_audio_);
    if (!replacement) {
      return {"PreparationFailed",
              "Could not construct the AlphaPlayer composition"};
    }
  }
  // All fallible preparation above used local candidates. Adapt only at the
  // commit point; no read, decode or timeline change for full JSON.
  auto error = asset->SetPreparedModel(std::move(metadata));
  if (error) return {"InvalidVideoRegion", std::move(error.message)};
  if (replacement) {
    model_ = std::move(replacement);
    pending_audio_.reset();
    asset.reset();
  } else {
    model_->GetVideos().at(id) = std::move(asset);
  }
  return {};
}

PreloadError PreloadedComposition::MissingSlot(const std::string& id) const {
  // AlphaPlayer slots exist before the first video builds the model.
  const bool alpha_slot =
      config_ && (id == "0" || (id == "1" && enable_audio_));
  const bool other_type =
      alpha_slot ||
      (model_ &&
       (model_->GetImages().count(id) || model_->GetAudios().count(id) ||
        model_->GetVideos().count(id) || model_->GetFonts().count(id)));
  return {other_type ? "ResourceTypeMismatch" : "ResourceNotFound",
          "No matching resource slot: " + id};
}

PreloadError PreloadedComposition::UpdateText(const std::string& layer_name,
                                              const std::string& text,
                                              const PreloadChecks& checks) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (!checks.still_pending()) return PreloadError::Abandoned();
  if (IsBlank(layer_name))
    return {"InvalidArgument", "Expected a nonempty text layer name"};
  if (!checks.host_valid())
    return {"EnvironmentUnavailable", "The composition host is unavailable"};
  if (state_ != PreloadState::kAvailable)
    return {UnavailableCode(state_), "Composition is no longer editable"};
  // Collect before writing so one malformed matching layer cannot leave a
  // partial edit.
  std::vector<DocumentData*> documents;
  if (auto* model = model_.get()) {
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
                   layer->GetName() == layer_name) {
          auto* text_value = layer->GetText();
          if (!text_value || text_value->GetKeyframes().empty()) {
            return {"PreparationFailed",
                    "A matching text layer has no editable text data"};
          }
          for (const auto& frame : text_value->GetKeyframes()) {
            auto* start = frame ? frame->GetStartValue<Value>() : nullptr;
            auto* end = frame ? frame->GetEndValue<Value>() : nullptr;
            if (!start || start->GetValueType() != ValueType::kDocument ||
                (end && end->GetValueType() != ValueType::kDocument)) {
              return {"PreparationFailed",
                      "A matching text layer has invalid text keyframes"};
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
    return {"ResourceNotFound",
            "No used text layer matches the requested name"};
  }
  for (auto* document : documents) document->SetText(text);
  return {};
}

void PreloadedComposition::PrepareDefaultAssets(bool retry_failed,
                                                PreloadHooks hooks,
                                                PrepareCallback done) {
  auto preparation = std::make_shared<Preparation>();
  preparation->retry_failed = retry_failed;
  preparation->hooks = std::move(hooks);
  preparation->done = std::move(done);
  Prepare(std::move(preparation));
}

void PreloadedComposition::Bind(
    std::shared_ptr<AnimaXPlayer> player,
    std::shared_ptr<CompositionBindingRequest> request,
    std::shared_ptr<PreloadHost> owner, PreloadHooks hooks,
    std::function<void(PreloadAssetReport)> prepared) {
  if (!request->IsPending()) return;
  if (!player) {
    request->Fail("Destroyed", "The player is unavailable");
    return;
  }
  float scale;
  PreloadState state;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    scale = scale_;
    state = state_;
  }
  if (state != PreloadState::kAvailable) {
    request->Fail(UnavailableCode(state), "Composition is no longer editable");
    return;
  }
  auto error = player->ValidateCompositionBinding(request, owner, scale);
  if (!error.IsSuccess()) {
    request->Fail(std::move(error.code), std::move(error.message));
    return;
  }
  auto preparation = std::make_shared<Preparation>();
  preparation->hooks = std::move(hooks);
  preparation->request = std::move(request);
  preparation->player = player;
  preparation->prepared = std::move(prepared);
  Prepare(std::move(preparation));
}

void PreloadedComposition::Prepare(std::shared_ptr<Preparation> preparation) {
  const auto& checks = preparation->hooks.checks;
  std::vector<PreloadedAssetRequest> requests;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (preparation->request && !preparation->request->IsPending()) return;
    if (state_ == PreloadState::kAvailable && checks.host_valid())
      requests = CollectRequests(preparation->retry_failed);
  }
  if (requests.empty() || !checks.host_valid()) {
    FinishPreparation(std::move(preparation), {});
    return;
  }
  // No lock is held during host access, download or preparation. The caller
  // serializes operations on this composition, which keeps the model stable;
  // dispose can still release it.
  auto acquire_loader = preparation->hooks.acquire_loader;
  acquire_loader([weak = weak_from_this(), preparation,
                  requests = std::move(requests)](ResourceLoaderPtr loader,
                                                  std::string error) mutable {
    GetAnimaXResourceThread()->PostTask(
        [weak, preparation = std::move(preparation),
         requests = std::move(requests), loader = std::move(loader),
         error = std::move(error)]() mutable {
          auto self = weak.lock();
          if (!self) {
            preparation->Abandon();
            return;
          }
          if (!error.empty()) {
            self->FinishPreparation(std::move(preparation), {},
                                    "EnvironmentUnavailable", std::move(error));
            return;
          }
          bool withdrawn;
          {
            std::lock_guard<std::mutex> lock(self->mutex_);
            if (preparation->request && !preparation->request->IsPending())
              return;
            // Skip the download; finishing decides how to report it.
            withdrawn = self->state_ != PreloadState::kAvailable;
          }
          if (withdrawn) {
            self->FinishPreparation(std::move(preparation), {});
            return;
          }
          LoadPreloadedAssets(
              std::move(requests), std::move(loader),
              [weak, preparation](
                  std::vector<PreloadedAssetResponse> responses) mutable {
                auto self = weak.lock();
                if (!self) {
                  preparation->Abandon();
                  return;
                }
                self->FinishPreparation(std::move(preparation),
                                        std::move(responses));
              });
        });
  });
}

void PreloadedComposition::FinishPreparation(
    std::shared_ptr<Preparation> preparation,
    std::vector<PreloadedAssetResponse> responses, std::string code,
    std::string message) {
  const auto& checks = preparation->hooks.checks;
  const auto& request = preparation->request;
  PreloadAssetReport report;
  bool withdrawn;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    withdrawn = request ? !request->IsPending() : !checks.still_pending();
    if (!withdrawn) {
      if (state_ != PreloadState::kAvailable) {
        code = UnavailableCode(state_);
        message = "Composition is no longer editable";
      } else if (!checks.host_valid()) {
        code = "EnvironmentUnavailable";
        message = "The composition host is unavailable";
      }
      if (code.empty()) {
        for (auto& response : responses) Install(response);
        // Standalone preparation reports AlphaPlayer's main video failure in
        // its report; only binding requires the constructed model.
        if (!model_ && request) {
          code = "PreparationFailed";
          message =
              "AlphaPlayer requires a prepared main video to construct its "
              "composition";
        }
        Recount();
        report = Report();
      }
    }
  }
  if (withdrawn) {
    preparation->Abandon();
    return;
  }
  if (!request) {
    preparation->done(std::move(report), {std::move(code), std::move(message)});
    return;
  }
  // `prepared` may release the last reference; SubmitBinding still needs it.
  auto self = shared_from_this();
  preparation->prepared(std::move(report));
  if (!code.empty()) {
    request->Fail(std::move(code), std::move(message));
    return;
  }
  SubmitBinding(std::move(preparation));
}

void PreloadedComposition::SubmitBinding(
    std::shared_ptr<Preparation> preparation) {
  const auto& request = preparation->request;
  auto player = preparation->player.lock();
  if (!player) {
    request->Fail("Destroyed", "The player is unavailable");
    return;
  }
  if (!request->IsPending()) return;
  player->SubmitComposition(request, [weak = weak_from_this()] {
    auto self = weak.lock();
    if (!self) {
      return CompositionBindingCommitResult{
          {}, "Destroyed", "Composition is unavailable"};
    }
    std::lock_guard<std::mutex> lock(self->mutex_);
    if (self->state_ != PreloadState::kAvailable) {
      return CompositionBindingCommitResult{
          {},
          UnavailableCode(self->state_),
          "Composition is no longer editable"};
    }
    if (!self->model_) {
      return CompositionBindingCommitResult{
          {}, "PreparationFailed", "Composition has no complete model"};
    }
    CompositionBindingCommitResult result;
    result.model = std::move(self->model_);
    self->state_ = PreloadState::kConsumed;
    // The Player owns the model now, so nothing is left to count.
    self->Release();
    return result;
  });
}

// Each composition keeps its own source. Building a request never changes the
// host pipeline or another composition's relative-path state.
std::vector<PreloadedAssetRequest> PreloadedComposition::CollectRequests(
    bool retry_failed) {
  std::vector<PreloadedAssetRequest> requests;
  auto add = [&](ResourceType type, const std::string& id, bool ready,
                 ResourceRequest request) {
    const AssetKey key{type, id};
    if (ready) {
      failures_.erase(key);
      return;
    }
    if (!retry_failed && failures_.count(key)) return;
    if (!request.uri_info.Valid()) {
      failures_[key] = {"resolve", "LoadFailed",
                        "Could not resolve the default resource URI"};
      return;
    }
    request.id = id;
    request.main_uri = source_.main_uri;
    requests.push_back({type, std::move(request)});
  };
  // The same request src/json loading builds. A missing asset cannot resolve.
  auto build = [this](Asset* asset) {
    return asset ? BuildAssetRequest(source_, *asset) : ResourceRequest{};
  };
  auto* model = model_.get();
  if (model) {
    for (const auto& [id, asset] : model->GetImages()) {
      add(ResourceType::kImage, id, asset && asset->IsLoaded(),
          build(asset.get()));
    }
    for (const auto& [id, asset] : model->GetFonts()) {
      add(ResourceType::kFont, id,
          asset && (asset->IsLoaded() ||
                    asset->Model().path_origin == FontPathOrigin::kLocal),
          build(asset.get()));
    }
    if (!config_) {
      for (const auto& [id, asset] : model->GetVideos()) {
        add(ResourceType::kVideo, id, asset && asset->IsValid(),
            build(asset.get()));
      }
      if (enable_audio_) {
        for (const auto& [id, asset] : model->GetAudios()) {
          add(ResourceType::kAudio, id, asset && asset->IsValid(),
              build(asset.get()));
        }
      }
    }
  }
  if (config_) {
    // AlphaPlayer keeps its original default path even after an explicit
    // visual replacement. Replacing video never implicitly replaces audio.
    const auto& path = config_->video_path;
    const auto scheme = ParseUriScheme(path);
    const bool video_ready = model && model->GetVideos().count("0") &&
                             model->GetVideos().at("0") &&
                             model->GetVideos().at("0")->IsValid();
    add(ResourceType::kVideo, "0", video_ready,
        {.type = ResourceRequestType::kDownloadToLocal,
         .uri_info = {.scheme = scheme,
                      .content_type = UriInfo::ContentType::kVideo,
                      .uri = path}});
    if (enable_audio_) {
      auto audio = pending_audio_;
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

void PreloadedComposition::Install(PreloadedAssetResponse& response) {
  const AssetKey key{response.result.type, response.result.id};
  const auto& id = key.second;
  if (response.result.error) {
    const bool prepare = response.stage == PreloadedAssetStage::kPrepare;
    failures_[key] = {prepare ? "prepare" : "load",
                      PreloadFailureCode(response.result.error.code, prepare),
                      std::move(response.result.error.message)};
    return;
  }
  PreloadError error;
  // Image and font requests come from existing model entries, which the
  // caller's serialized operations and the availability check keep until now.
  // AlphaPlayer audio, unlike images and fonts, can arrive before a model.
  if (key.first == ResourceType::kImage) {
    auto& asset = *model_->GetImages().at(id);
    asset.SetBitmap(std::move(response.bitmap));
    // Embedded images already retain their source in the model.
    if (!asset.IsBase64()) {
      asset.SetReloadRequest(std::move(response.image_request));
    }
    image_bytes_[id] = response.payload_bytes;
  } else if (key.first == ResourceType::kFont) {
    model_->GetFonts().at(id)->SetRawData(std::move(response.font_data));
    font_bytes_[id] = response.payload_bytes;
  } else if (key.first == ResourceType::kAudio) {
    if (model_)
      model_->GetAudios().at(id) = std::move(response.audio);
    else
      pending_audio_ = std::move(response.audio);
  } else {
    error = InstallVideo(id, response.video);
  }
  if (error.IsSuccess()) {
    failures_.erase(key);
  } else {
    failures_[key] = {"prepare", std::move(error.code),
                      std::move(error.message)};
  }
}

PreloadAssetReport PreloadedComposition::Report() const {
  PreloadAssetReport report;
  auto add = [&report](ResourceType type, const std::string& id, bool ready) {
    if (ready) report.successes.push_back({type, id});
  };
  if (auto* model = model_.get()) {
    for (const auto& [id, asset] : model->GetImages())
      add(ResourceType::kImage, id, asset && asset->IsLoaded());
    for (const auto& [id, asset] : model->GetFonts())
      add(ResourceType::kFont, id,
          asset && (asset->IsLoaded() ||
                    asset->Model().path_origin == FontPathOrigin::kLocal));
    for (const auto& [id, asset] : model->GetVideos())
      add(ResourceType::kVideo, id, asset && asset->IsValid());
    if (enable_audio_) {
      for (const auto& [id, asset] : model->GetAudios())
        add(ResourceType::kAudio, id, asset && asset->IsValid());
    }
  } else if (pending_audio_) {
    add(ResourceType::kAudio, "1", pending_audio_->IsValid());
  }
  for (const auto& [key, failure] : failures_) {
    report.failures.push_back(
        {key.first, key.second, failure.stage, failure.code, failure.message});
  }
  return report;
}

void PreloadedComposition::Recount() {
  int64_t bytes = pending_audio_ ? pending_audio_->GetMemoryUsageBytes() : 0;
  if (model_) {
    for (const auto& entry : model_->GetAudios()) {
      if (entry.second) bytes += entry.second->GetMemoryUsageBytes();
    }
    for (const auto& entry : model_->GetVideos()) {
      if (entry.second) bytes += entry.second->GetMemoryUsageBytes();
    }
  }
  for (const auto& entry : image_bytes_) bytes += entry.second;
  for (const auto& entry : font_bytes_) bytes += entry.second;
  memory_usage_ = bytes;
}

}  // namespace animax
}  // namespace lynx
