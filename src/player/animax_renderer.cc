// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/player/animax_renderer.h"

#include <algorithm>
#include <sstream>
#include <unordered_set>
#include <utility>

#include "include/player/animax_player.h"
#include "include/player/animax_surface.h"
#include "src/base/log/log.h"
#include "src/base/monitor/animax_metric_names.h"
#include "src/base/monitor/animax_metrics_manager.h"
#include "src/base/monitor/trace_event.h"
#include "src/base/thread/thread_assert.h"
#include "src/base/util/event_warning_checker.h"
#include "src/base/util/memory_calculator.h"
#include "src/layer/composition_layer.h"
#include "src/parser/layer_parser.h"
#include "src/player/animax_ability.h"
#include "src/player/animax_composition_loader.h"
#include "src/player/animax_main_controller.h"
#include "src/player/animax_playback_event_handler.h"
#include "src/player/animax_player_context.h"
#include "src/player/composition_binding_state.h"
#include "src/player/layer_query.h"
#include "src/property/animax_property_updater.h"
#include "src/render/matrix.h"
#include "src/render/real_context.h"
#include "src/render/surface.h"
#include "src/resource/log_util.h"

namespace lynx {
namespace animax {

AnimaXRenderer::AnimaXRenderer(
    std::weak_ptr<AnimaXPlaybackEventHandler> weak_playback_handler)
    : weak_playback_handler_(std::move(weak_playback_handler)) {
  property_updater_ = std::make_unique<AnimaXPropertyUpdater>(*this);
  gpu_thread_recorder_.SetFPSListener(weak_playback_handler_);
}

AnimaXRenderer::~AnimaXRenderer() { Destroy(); }

void AnimaXRenderer::Init(std::shared_ptr<AnimaXPlayerContext> context) {
  DCHECK(context);
  weak_controller_actor_ = context->weak_main_controller;
  disable_render_in_background_ = context->disable_render_in_background;
  weak_context_ = std::move(context);
}

void AnimaXRenderer::UpdateSurfaceInternal(
    std::unique_ptr<AnimaXSurface> surface) {
  auto controller_actor = weak_controller_actor_.lock();
  if (!surface || !surface->Valid()) {
    if (controller_actor) {
      controller_actor->Act([error = EventError::kSurfaceInitError,
                             message = "Failed to update AnimaXSurface.",
                             id = installation_id_](auto& controller) {
        controller->NotifyInstallationError(error, message, id);
      });
    }
    return;
  }

  width_ = surface->Width();
  height_ = surface->Height();
  surface_ = std::move(surface);
  resource_subscription_ =
      surface_->SubscribeRenderEnvironment([this] { OnDeviceLost(); });
  if (recovery_phase_ == RecoveryPhase::kFailed ||
      (recovery_phase_ == RecoveryPhase::kReady && HasImagesToReload())) {
    recovery_phase_ = RecoveryPhase::kAwaitingEnvironment;
    ++recovery_serial_;
  }
  ANIMAX_LOGI("AnimaXRenderer UpdateSurfaceInternal"
              << ", surface: " << surface_);

  // Propagate the chosen backend to the ability so the video subsystem can
  // decide whether to bridge GL video frames to Vulkan via AHardwareBuffer.
  if (surface_) {
    ContextBackend backend = ContextBackend::kOpenGL;
    switch (surface_->Type()) {
      case AnimaXBackend::kVulkan:
        backend = ContextBackend::kVulkan;
        break;
      case AnimaXBackend::kSoftware:
        backend = ContextBackend::kSoftware;
        break;
      default:
        break;
    }
    if (auto context = weak_context_.lock()) {
      if (auto ability = context->weak_ability.lock()) {
        ability->SetBackend(backend);
      }
    }
  }

  if (!has_surface_before_ ||
      (installation_id_ != 0 && !installed_model_initialized_)) {
    // If this is the first surface assigned to the renderer, initiate
    // animation.
    has_surface_before_ = true;
    StartAnimationIfNeeded();
  } else {
    // When the surface changes, seek to the current frame, ensure it is
    // rendered on the new surface.
    if (recovery_phase_ == RecoveryPhase::kReady) {
      OnRerender();
    }
  }
  if (recovery_phase_ == RecoveryPhase::kAwaitingEnvironment) {
    ScheduleRenderEnvironmentRecovery(true);
  }
}

std::unique_ptr<AnimaXSurface> AnimaXRenderer::ReleaseSurface() {
  ANIMAX_LOGI("ReleaseSurface"
              << ", surface: " << surface_);
  return std::move(surface_);
}

void AnimaXRenderer::CreateSurface(SurfaceCreationFactory creation_factory) {
  if (is_destroyed_) {
    return;
  }
  ReleaseSurface();
  ANIMAX_TRACE_EVENT_BEGIN(kCreateSurface);
  auto surface = creation_factory();
  ANIMAX_TRACE_EVENT_END();
  if (surface) {
    UpdateSurfaceInternal(std::move(surface));
  } else {
    ANIMAX_LOGI("CreateSurface failed, surface is null");
  }
}

void AnimaXRenderer::UpdateEstimatedMemoryUsage() {
  MemoryCalculatorParams params;
  params.model = model_;
  params.view_width = width_;
  params.view_height = height_;
  params.scale_factor_x = scale_factor_x_;
  params.scale_factor_y = scale_factor_y_;

  if (params.IsValid()) {
    MemoryUsageInfo info = MemoryCalculator::CalculateMemoryUsage(params);
    if (info.total_memory > 0) {
      auto context = weak_context_.lock();
      if (context) {
        auto player = context->weak_player.lock();
        if (player) {
          player->SetEstimatedMemoryUsage(info.total_memory);
        }
      }
      ANIMAX_RESOURCE_LOGI(info.GetDescription());
    }
  }
}

void AnimaXRenderer::UpdateSurface(SurfaceUpdateFactory update_factory) {
  if (is_destroyed_) {
    return;
  }
  auto old_surface = ReleaseSurface();
  auto old_surface_valid = old_surface && old_surface->Valid();
  std::unique_ptr<AnimaXSurface> new_surface;
  if (old_surface_valid) {
    new_surface = update_factory(std::move(old_surface));
  } else {
    // If the old surface is not valid, means the renderer has not been
    // initialized yet, we need to trace it as the creation of a new surface.
    ANIMAX_TRACE_EVENT_BEGIN(kCreateSurface);
    new_surface = update_factory(nullptr);
    ANIMAX_TRACE_EVENT_END();
  }
  if (new_surface) {
    UpdateSurfaceInternal(std::move(new_surface));
  } else {
    ANIMAX_LOGI("UpdateSurface failed, new_surface is null");
  }
}

void AnimaXRenderer::UpdateComposition(
    int32_t src_index, std::shared_ptr<CompositionModel> model) {
  model_ = std::move(model);
  PrepareCompositionRecovery();
  StartAnimationIfNeeded();
  if (recovery_phase_ == RecoveryPhase::kAwaitingEnvironment) {
    ScheduleRenderEnvironmentRecovery(true);
  }
}

void AnimaXRenderer::SubmitComposition(
    std::shared_ptr<CompositionBindingState> state,
    std::shared_ptr<CompositionBindingRequest> request,
    CompositionBindingCommit commit) {
  CompositionHostGuard guard;
  {
    std::lock_guard<std::mutex> lock(state->mutex);
    guard = state->host_guard;
  }
  if (!guard) {
    request->Fail("UnsupportedCapability", "The component has no preload host");
    return;
  }

  std::shared_ptr<CompositionModel> old_model;
  std::unique_ptr<CompositionLayer> old_layer;
  std::unique_ptr<LayerModel> old_layer_model;
  CompositionBindingRequest::Completion completion;
  CompositionBindingCommitResult result;
  bool committed = false;
  bool host_valid = guard([&] {
    std::lock_guard<std::mutex> lock(state->mutex);
    if (request->phase_ != CompositionBindingRequest::Phase::kPending) {
      return;
    }
    if (request->state_ != state) {
      result.code = "InstanceMismatch";
      result.message = "The request belongs to another player";
    } else if (!state->valid || is_destroyed_) {
      result.code = "Destroyed";
      result.message = "The component has been destroyed";
    } else if (!state->composition_mode) {
      result.code = "SourceConflict";
      result.message = "The component uses src/json loading";
    } else if (state->latest_request_id != request->id_) {
      result.code = "Superseded";
      result.message = "A newer binding request arrived";
    } else {
      // The caller locks Composition data last, validates it and transfers
      // ownership. No initialization or release occurs in this critical
      // section.
      result = commit();
      if (result.code.empty() && result.model) {
        old_model = std::move(model_);
        old_layer = std::move(layer_);
        old_layer_model = std::move(layer_model_);
        model_ = std::move(result.model);
        state->installed_id = request->id_;
        installation_id_ = request->id_;
        installed_model_initialized_ = false;
        has_rendered_first_frame_ = false;
        request->phase_ = CompositionBindingRequest::Phase::kCommitted;
        completion = std::move(request->completion_);
        committed = true;
      } else if (result.code.empty()) {
        result.code = "PreparationFailed";
        result.message = "The Composition has no complete model";
      }
    }
  });
  if (!host_valid) {
    request->Fail("EnvironmentUnavailable", "The preload host is unavailable");
    return;
  }
  if (!committed) {
    if (!result.code.empty()) {
      request->Fail(std::move(result.code), std::move(result.message));
    }
    return;
  }

  PrepareCompositionRecovery();
  // Layer teardown may release platform media and must stay outside all locks.
  OnPause();
  audio_controllers_.clear();
  old_layer.reset();
  old_layer_model.reset();
  old_model.reset();
  layer_playback_handler_.reset();
  canvas_matrix_.reset();
  if (auto controller = weak_controller_actor_.lock()) {
    controller->Act([id = installation_id_](auto& impl) {
      impl->OnCompositionInstalled(id);
    });
  }
  if (completion) {
    completion(true, {}, {});
  }
  // Installation succeeds even with no drawable Surface. Surface restoration
  // initializes this model later; ready and firstframe are separate events.
  StartAnimationIfNeeded();
  if (recovery_phase_ == RecoveryPhase::kAwaitingEnvironment) {
    ScheduleRenderEnvironmentRecovery(true);
  }
}

bool AnimaXRenderer::IsCurrentInstallation(uint64_t installation_id) const {
  if (is_destroyed_ || installation_id != installation_id_) {
    return false;
  }
  auto context = weak_context_.lock();
  auto player = context ? context->weak_player.lock() : nullptr;
  return installation_id == 0 ||
         (player && player->IsCurrentInstallation(installation_id));
}

void AnimaXRenderer::StartAnimationIfNeeded() {
  if (!surface_ || !model_) {
    return;
  }
  if (installation_id_ != 0 &&
      (installed_model_initialized_ || !surface_->Valid() || width_ <= 0 ||
       height_ <= 0 || is_invalid_platform_surface_ ||
       !IsCurrentInstallation(installation_id_))) {
    return;
  }
  if (surface_->Type() == AnimaXBackend::kSoftware &&
      !model_->GetVideos().empty()) {
    // Need to clear it because software didn't ensure the gl environment for
    // alpha video, which causes null pointer error.
    // TODO(lixianruo.cyrus): Support to render video layer when backend is
    // software.
    auto controller_actor = weak_controller_actor_.lock();
    if (controller_actor) {
      controller_actor->Act([id = installation_id_](auto& controller) {
        controller->NotifyInstallationError(
            EventError::kVideoPlayerSoftwareRenderingNotSupported,
            "Video layers can't be rendered in software.", id);
      });
    }
    if (installation_id_ == 0) {
      model_->GetVideos().clear();
    }
    return;
  }
  StartAnimation();
}

void AnimaXRenderer::StartAnimation() {
  // Player teardown can win after the installation check. Keep its context
  // alive through layer initialization instead of locking the weak ref twice.
  auto context = weak_context_.lock();
  if (installation_id_ != 0 && !context) return;
  audio_controllers_.clear();
  has_rendered_first_frame_ = false;
  auto& bounds = model_->GetBounds();
  model_width_ = bounds.GetWidth();
  model_height_ = bounds.GetHeight();

  layer_model_ = LayerParser::Parse(*model_);
  layer_ = std::unique_ptr<CompositionLayer>(
      new CompositionLayer(*layer_model_, *model_));
  layer_->SetLayerModels(model_->GetLayers());
  if (installation_id_ != 0) {
    layer_playback_handler_ = std::make_shared<AnimaXPlaybackEventHandler>();
    layer_playback_handler_->Init(context);
    layer_playback_handler_->SetInstallationId(installation_id_);
    layer_->SetEventListener(layer_playback_handler_);
  } else {
    layer_->SetEventListener(weak_playback_handler_);
  }
  layer_->SetPlayerContext(weak_context_);
  layer_->Init();
  installed_model_initialized_ = true;

  auto controller_actor = weak_controller_actor_.lock();
  if (!controller_actor) {
    return;
  }
  auto meta = CompositionModelMeta{
      .start_frame = model_->GetStartFrame(),
      .end_frame = model_->GetEndFrame(),
      .duration = model_->GetTimelineDurationMs(),
      .frame_rate = model_->GetFrameRate(),
      .has_video_layer = !model_->GetVideos().empty(),
      .image_count = model_->GetImages().size(),
      .video_count = model_->GetVideos().size(),
      .font_count = model_->GetFonts().size(),
      .installation_id = installation_id_,
  };
  controller_actor->Act([meta = std::move(meta)](auto& controller) {
    controller->UpdateProperties(meta);
  });
}

void AnimaXRenderer::Render(double progress) { RenderFrame(progress); }

AnimaXSurface::PresentResult AnimaXRenderer::RenderFrame(double progress) {
  using PresentResult = AnimaXSurface::PresentResult;
  if (disable_render_in_background_ && is_in_background_.load()) {
    return PresentResult::kFailed;
  }
  if (is_destroyed_ || !layer_ || !surface_ || !surface_->Valid() ||
      is_invalid_platform_surface_ ||
      recovery_phase_ != RecoveryPhase::kReady) {
    return PresentResult::kFailed;
  }

  ANIMAX_TRACE_EVENT(kRenderFrame);

  ANIMAX_TRACE_EVENT_BEGIN(kInterpolateFrame);
  Trace(TraceEventType::kRenderFrameStart);
  layer_->SetProgress(progress);
  ANIMAX_TRACE_EVENT_END();

  ANIMAX_TRACE_EVENT_BEGIN(kDrawFrame);
  Canvas* canvas = surface_->Canvas();
  if (!canvas) {
    ANIMAX_TRACE_EVENT_END();
    Trace(TraceEventType::kRenderFrameEnd);
    return PresentResult::kFailed;
  }
  canvas->Save();
  ResizeCanvas(*canvas);
  canvas_matrix_ = canvas->GetMatrix();
  std::unique_ptr<Matrix> matrix = std::make_unique<Matrix>();
  for (auto& weak_controller : audio_controllers_) {
    if (auto controller = weak_controller.lock()) {
      controller->BeginFrame();
    }
  }
  if (!audio_controllers_.empty()) {
    layer_->UpdateAudio();
  }
  for (auto& weak_controller : audio_controllers_) {
    if (auto controller = weak_controller.lock()) {
      controller->EndFrame();
    }
  }
  layer_->Draw(*canvas, *matrix, 255);
  canvas->Restore();

  ANIMAX_TRACE_EVENT_END();
  const auto result = surface_->PresentFrame();
  if (result == PresentResult::kSuccess &&
      recovery_phase_ == RecoveryPhase::kReady) {
    NotifyFirstFrameIfNeeded();
  }

  Trace(TraceEventType::kRenderFrameEnd);
  return result;
}

void AnimaXRenderer::OnDeviceLost() {
  // This resource-phase callback runs after every old window has retired, but
  // before the shared context is destroyed. Release all layer-owned resources
  // here; defer rebuilding until the invalidation stack has returned.
  if (layer_) {
    layer_->ResetRenderEnvironment();
  }
  recovery_phase_ = RecoveryPhase::kAwaitingEnvironment;
  ++recovery_serial_;
  ScheduleRenderEnvironmentRecovery();
}

void AnimaXRenderer::PrepareCompositionRecovery() {
  ++recovery_serial_;
  if (recovery_phase_ != RecoveryPhase::kReady || HasImagesToReload() ||
      (surface_ && !surface_->Valid())) {
    recovery_phase_ = RecoveryPhase::kAwaitingEnvironment;
  }
}

bool AnimaXRenderer::HasImagesToReload() const {
  return model_ &&
         std::any_of(model_->GetImages().begin(), model_->GetImages().end(),
                     [](const auto& entry) {
                       return entry.second && entry.second->RequiresReload();
                     });
}

void AnimaXRenderer::ScheduleRenderEnvironmentRecovery(bool retry_failed) {
  auto context = weak_context_.lock();
  auto actor = context ? context->weak_renderer_actor.lock() : nullptr;
  if (!actor) {
    FailRenderEnvironmentRecovery(EventError::kSurfaceInitError);
    return;
  }
  actor->ActAsync([serial = recovery_serial_, retry_failed](auto& renderer) {
    renderer->RebuildRenderEnvironment(serial, retry_failed);
  });
}

void AnimaXRenderer::RebuildRenderEnvironment(uint64_t serial,
                                              bool retry_failed) {
  if (is_destroyed_ || serial != recovery_serial_ ||
      recovery_phase_ != RecoveryPhase::kAwaitingEnvironment) {
    return;
  }
  if (!surface_) {
    // Resume when a platform surface is attached.
    return;
  }
  // No acquire/empty present is needed to initialize the replacement context.
  const bool prepared = surface_->RecoverRenderEnvironment(retry_failed);
  if (serial != recovery_serial_) {
    return;
  }
  if (!prepared) {
    FailRenderEnvironmentRecovery(EventError::kSurfaceInitError);
    return;
  }
  resource_subscription_ =
      surface_->SubscribeRenderEnvironment([this] { OnDeviceLost(); });
  recovery_phase_ = RecoveryPhase::kLoadingImages;
  std::vector<ImageReloadTarget> targets;
  auto staging =
      std::make_shared<CompositionModel>(model_ ? model_->GetScale() : 1.f);
  if (model_) {
    for (const auto& [id, asset] : model_->GetImages()) {
      if (!asset || !asset->RequiresReload()) {
        continue;
      }
      // Another owner may already have supplied a decoded replacement.
      if (asset->HasBitmap()) {
        continue;
      }
      auto info = asset->Model();
      if (!asset->IsBase64()) {
        if (!asset->ReloadUri().Valid()) {
          FailRenderEnvironmentRecovery(EventError::kResourceNotFound);
          return;
        }
        info.file_name = asset->ReloadUri().uri;
      }
      info.dir_name.clear();
      auto replacement = std::make_shared<ImageAsset>(std::move(info));
      staging->GetImages()[id] = replacement;
      targets.push_back(
          {id, asset, std::move(replacement), asset->ModelRevision()});
    }
  }
  if (targets.empty()) {
    FinishImageReload(serial, {}, {}, {});
    return;
  }
  auto context = weak_context_.lock();
  auto loader_actor = context ? context->weak_loader_actor.lock() : nullptr;
  if (!loader_actor) {
    FailRenderEnvironmentRecovery(EventError::kResourceNotFound);
    return;
  }
  auto on_loaded = [serial, targets = std::move(targets),
                    weak_renderer = context->weak_renderer_actor](
                       CompositionAssetResponse response,
                       LoaderError error) mutable {
    if (auto renderer = weak_renderer.lock()) {
      renderer->Act([serial, targets = std::move(targets),
                     response = std::move(response),
                     error = std::move(error)](auto& renderer) mutable {
        renderer->FinishImageReload(serial, std::move(targets),
                                    std::move(response), std::move(error));
      });
    }
  };
  loader_actor->Act([staging = std::move(staging),
                     on_loaded = std::move(on_loaded)](auto& loader) mutable {
    loader->LoadCompositionModelAsset(std::move(staging), std::move(on_loaded));
  });
}

void AnimaXRenderer::FinishImageReload(uint64_t serial,
                                       std::vector<ImageReloadTarget> targets,
                                       CompositionAssetResponse response,
                                       LoaderError error) {
  if (is_destroyed_ || serial != recovery_serial_ ||
      recovery_phase_ != RecoveryPhase::kLoadingImages) {
    return;
  }
  // Validate all applicable targets before committing any. Dynamic resource
  // changes made during loading own their newer values and are not overwritten.
  std::unordered_set<std::string> failed_ids;
  for (const auto& result : response.asset_responses) {
    if (result.error.code != LoaderErrorCode::kSuccess) {
      failed_ids.insert(result.id);
    }
  }
  std::vector<const ImageReloadTarget*> applicable;
  for (const auto& target : targets) {
    auto it = model_->GetImages().find(target.id);
    if (it == model_->GetImages().end() || it->second != target.original ||
        target.original->ModelRevision() != target.revision ||
        !target.original->RequiresReload()) {
      continue;
    }
    if (error || failed_ids.count(target.replacement->Model().id) ||
        !target.replacement->HasBitmap()) {
      FailRenderEnvironmentRecovery(EventError::kResourceNotFound);
      return;
    }
    applicable.push_back(&target);
  }
  for (const auto* target : applicable) {
    if (target->original->RequiresReload()) {  // IDs can alias the same asset.
      target->original->AcceptReloadedBitmap(*target->replacement);
    }
  }
  recovery_phase_ = RecoveryPhase::kReady;
  // Render also for paused/finished players whose normal frame loop is idle.
  RedrawCurrentProgress(serial);
}

void AnimaXRenderer::RedrawCurrentProgress(uint64_t serial) {
  auto context = weak_context_.lock();
  auto controller = weak_controller_actor_.lock();
  if (!context || !controller) {
    return;
  }
  controller->Act(
      [serial, weak_renderer = context->weak_renderer_actor](auto& controller) {
        const auto progress = controller->GetProgress();
        if (auto actor = weak_renderer.lock()) {
          actor->Act([serial, progress](auto& renderer) {
            if (serial == renderer->recovery_serial_ &&
                renderer->RenderFrame(progress) ==
                    AnimaXSurface::PresentResult::kNeedRecreate) {
              // An idle player may have no next frame. Canvas rebuilds just
              // this window on the retry, using the same context and images.
              renderer->RenderFrame(progress);
            }
          });
        }
      });
}

void AnimaXRenderer::FailRenderEnvironmentRecovery(EventError error) {
  recovery_phase_ = RecoveryPhase::kFailed;
  const std::string message =
      error == EventError::kResourceNotFound
          ? "Failed to reload images after device loss."
          : "Failed to rebuild rendering environment after device loss.";
  ANIMAX_LOGE(message);
  if (auto controller = weak_controller_actor_.lock()) {
    controller->Act([error, message, id = installation_id_](auto& controller) {
      controller->NotifyInstallationError(error, message, id);
    });
  }
}

void AnimaXRenderer::SetInBackground(bool is_in_background) {
  is_in_background_.store(is_in_background);
}

void AnimaXRenderer::OnTap(float x, float y) {
  if (!layer_ || !canvas_matrix_) {
    return;
  }

  // Map x,y click location to scaled location.
  float invert_x = x, invert_y = y;
  auto invert_matrix = std::make_unique<Matrix>();
  if (canvas_matrix_->Invert(*invert_matrix)) {
    float points[2] = {x, y};
    invert_matrix->MapPoints(points, 1);
    invert_x = points[0];
    invert_y = points[1];
  }

  ANIMAX_LOGI("OnTap position x: " << x << ", y:" << y << ", invert_x:"
                                   << invert_x << ", invert_y:" << invert_y);

  std::unordered_set<std::string> hit_layers;
  layer_->HitTest(invert_x, invert_y, hit_layers);
  if (hit_layers.empty()) {
    return;
  }
  auto controller_actor = weak_controller_actor_.lock();
  if (!controller_actor) {
    return;
  }
  // Keep the hit-test result tied to the model that produced it across
  // dispatch.
  controller_actor->Act([hit_layers = std::move(hit_layers),
                         id = installation_id_](auto& controller) {
    controller->NotifyTapEvent(std::move(hit_layers), id);
  });
}

LayerQueryResult AnimaXRenderer::QueryLayer(const std::string& layer_name,
                                            LayerQueryType query,
                                            LayerBoundsSpace bounds_space) {
  if (!layer_ || layer_name.empty()) {
    return {};
  }
  auto* layer = layer_->FindByName(layer_name);
  if (!layer) {
    return {};
  }
  switch (query) {
    case LayerQueryType::kBounds: {
      RectF bounds;
      layer->GetBoundsInSpace(bounds_space, bounds);
      return {true,
              {bounds.GetLeft(), bounds.GetTop()},
              bounds.GetWidth(),
              bounds.GetHeight()};
    }
    case LayerQueryType::kPosition:
      return {true, layer->GetPositionInParent()};
    default:
      return {};
  }
}

void AnimaXRenderer::SetObjectFit(const ObjectFit object_fit) {
  object_fit_ = object_fit;
  OnRerender();
}

void AnimaXRenderer::SetObjectPosition(const ObjectPosition object_position) {
  object_position_ = object_position;
  OnRerender();
}

void AnimaXRenderer::EnsureSubscribeValidOrWarn() {
  auto composition_model = GetComposition();
  if (!composition_model) {
    return;
  }

  auto controller_actor = weak_controller_actor_.lock();
  if (!controller_actor) {
    return;
  }

  auto start_frame = composition_model->GetStartFrame();
  EventWarningChecker::CheckIllegalSubscribedStartFrame(
      start_frame, [controller_actor](EventWarning warning,
                                      const std::string& warning_message) {
        controller_actor->Act([warning, warning_message](auto& controller) {
          controller->NotifyWarning(warning, warning_message);
        });
      });
}

void AnimaXRenderer::Destroy() {
  ANIMAX_LOGI("AnimaXRenderer Destroy");
  ++recovery_serial_;
  recovery_phase_ = RecoveryPhase::kReady;
  surface_ = nullptr;
  if (installation_id_ != 0) {
    OnPause();
    audio_controllers_.clear();
  }
  layer_ = nullptr;
  if (installation_id_ != 0) {
    layer_model_ = nullptr;
    layer_playback_handler_ = nullptr;
  }
  model_ = nullptr;
  resource_subscription_.reset();
}

void AnimaXRenderer::MarkDestroyed() { is_destroyed_ = true; }

void AnimaXRenderer::MarkPlatformSurfaceAsInvalid(bool is_invalid) {
  is_invalid_platform_surface_ = is_invalid;
  if (!is_invalid && installation_id_ != 0 && !installed_model_initialized_) {
    StartAnimationIfNeeded();
  }
}

void AnimaXRenderer::ResizeCanvas(Canvas& canvas) {
  if (model_width_ <= 0 || model_height_ <= 0) {
    return;
  }

  float scale_factor_x = 1.f;
  float scale_factor_y = 1.f;

  // Determine scale factors based on object fit mode
  switch (object_fit_) {
    case ObjectFit::kCover:
      scale_factor_x = std::max(width_ / model_width_, height_ / model_height_);
      scale_factor_y = scale_factor_x;
      break;
    case ObjectFit::kContain:
      scale_factor_x = std::min(width_ / model_width_, height_ / model_height_);
      scale_factor_y = scale_factor_x;
      break;
    case ObjectFit::kFill:
      scale_factor_x = width_ / model_width_;
      scale_factor_y = height_ / model_height_;
      break;
    case ObjectFit::kScaleDown:
      scale_factor_x = std::min(
          1.f, std::min(width_ / model_width_, height_ / model_height_));
      scale_factor_y = scale_factor_x;
    default:
      break;
  }

  if (scale_factor_x_ != scale_factor_x || scale_factor_y_ != scale_factor_y) {
    scale_factor_x_ = scale_factor_x;
    scale_factor_y_ = scale_factor_y;
    UpdateEstimatedMemoryUsage();
  }

  // Default to center alignment
  float dx = (width_ - scale_factor_x * model_width_) / 2.f;
  float dy = (height_ - scale_factor_y * model_height_) / 2.f;

  // Adjust translation based on object position
  switch (object_position_) {
    case ObjectPosition::kLeft:
      dx = 0.f;
      break;
    case ObjectPosition::kRight:
      dx = width_ - scale_factor_x * model_width_;
      break;
    case ObjectPosition::kTop:
      dy = 0.f;
      break;
    case ObjectPosition::kBottom:
      dy = height_ - scale_factor_y * model_height_;
      break;
    case ObjectPosition::kTopLeft:
      dx = dy = 0.f;
      break;
    case ObjectPosition::kTopRight:
      dx = width_ - scale_factor_x * model_width_;
      dy = 0.f;
      break;
    case ObjectPosition::kBottomLeft:
      dx = 0.f;
      dy = height_ - scale_factor_y * model_height_;
      break;
    case ObjectPosition::kBottomRight:
      dx = width_ - scale_factor_x * model_width_;
      dy = height_ - scale_factor_y * model_height_;
      break;
    case ObjectPosition::kCenter:
    default:
      break;
  }

  canvas.ResetMatrix();
  canvas.Translate(dx, dy);
  canvas.Scale(scale_factor_x, scale_factor_y);
}

void AnimaXRenderer::NotifyFirstFrameIfNeeded() {
  if (has_rendered_first_frame_) {
    return;
  }

  auto controller_actor = weak_controller_actor_.lock();
  if (controller_actor) {
    controller_actor->Act([id = installation_id_](auto& controller) {
      controller->NotifyInstallationFrameEvent(Event::kFirstFrame, id);
    });
  }

  has_rendered_first_frame_ = true;
}

void AnimaXRenderer::Reload() {
  if (installation_id_ != 0) {
    if (!installed_model_initialized_) {
      StartAnimationIfNeeded();
      return;
    }
    if (auto controller = weak_controller_actor_.lock()) {
      controller->Act([id = installation_id_](auto& impl) {
        impl->NotifyInstallationFrameEvent(Event::kReady, id);
      });
    }
    return;
  }
  auto controller_actor = weak_controller_actor_.lock();
  if (!controller_actor) {
    return;
  }
  if (!model_) {
    return;
  }
  controller_actor->Act([](auto& controller) {
    controller->NotifyCurrentFrameEvent(Event::kCompositionReady);
  });
  if (!surface_) {
    return;
  }
  controller_actor->Act([](auto& controller) {
    controller->NotifyCurrentFrameEvent(Event::kReady);
  });
}

bool AnimaXRenderer::IsCompositionAssetsLoaded() {
  return model_ != nullptr && model_->IsAssetsLoaded();
}

void AnimaXRenderer::GetKeysForKeyPath(std::unique_ptr<AnimaXKeyPath> key_path,
                                       AnimaXKeyPathCallback callback) {
  property_updater_->GetKeysForKeyPath(std::move(key_path),
                                       std::move(callback));
}

void AnimaXRenderer::UpdateLayerProperty(
    std::unique_ptr<LayerStaticRequest> request) {
  property_updater_->UpdateLayerProperty(std::move(request));
}

void AnimaXRenderer::SetResourceProperty(
    std::unique_ptr<ResourceUpdateRequest> request) {
  auto context = weak_context_.lock();
  auto player = context ? context->weak_player.lock() : nullptr;
  if (player && player->IsCompositionMode()) {
    request->InvokeCallback(
        PropertyUpdateResponse(PropertyUpdateResult::kSourceConflict));
    return;
  }
  property_updater_->SetResourceProperty(std::move(request));
}

void AnimaXRenderer::AddLayerPropertyCallback(
    std::unique_ptr<LayerCallbackRequest> request) {
  property_updater_->AddLayerPropertyCallback(std::move(request));
}

void AnimaXRenderer::SetFpsEventInterval(long interval) {
  gpu_thread_recorder_.SetFPSReportThreshold(interval);
}

void AnimaXRenderer::Trace(TraceEventType type) {
  gpu_thread_recorder_.Trace(type);
}

TimestampArray AnimaXRenderer::ExportTimestamps() const {
  return gpu_thread_recorder_.Export();
}

MetricsMap AnimaXRenderer::ExportMetricsMap() const {
  MetricsMap metrics_to_export;
  auto avg_frame_time = gpu_thread_recorder_.GetAverageFrameTime();
  if (avg_frame_time > 0) {
    metrics_to_export[AnimaXMetricNames::kMeanFrameTime] = avg_frame_time;
  }
  auto max_frame_time = gpu_thread_recorder_.GetMaxFrameTime();
  if (max_frame_time > 0) {
    metrics_to_export[AnimaXMetricNames::kMaxFrameTime] = max_frame_time;
  }
  auto fps = gpu_thread_recorder_.GetFPS();
  if (fps > 0) {
    metrics_to_export[AnimaXMetricNames::kFps] = fps;
  }
  return metrics_to_export;
}

void AnimaXRenderer::AddAudioController(
    std::weak_ptr<AudioController> controller) {
  if (auto audio_controller = controller.lock()) {
    audio_controller->SetMuted(mute_);
    audio_controllers_.push_back(controller);
  }
}

void AnimaXRenderer::OnResume() {
  gpu_thread_recorder_.OnPlaybackStart();
  for (auto weak_controller : audio_controllers_) {
    if (auto controller = weak_controller.lock()) {
      controller->OnResume();
    }
  }
}

void AnimaXRenderer::OnPause() {
  gpu_thread_recorder_.OnPlaybackStop();
  for (auto weak_controller : audio_controllers_) {
    if (auto controller = weak_controller.lock()) {
      controller->OnPause();
    }
  }
}

void AnimaXRenderer::OnEnd() { OnPause(); }

void AnimaXRenderer::OnCancel() { OnPause(); }

void AnimaXRenderer::SetMuted(bool mute) {
  mute_ = mute;
  for (auto weak_controller : audio_controllers_) {
    if (auto controller = weak_controller.lock()) {
      controller->SetMuted(mute_);
    }
  }
}

void AnimaXRenderer::OnRerender() {
  if (has_rendered_first_frame_) {
    auto controller_actor = weak_controller_actor_.lock();
    if (controller_actor) {
      controller_actor->Act([id = installation_id_](auto& controller) {
        if (controller->IsCurrentInstallation(id)) {
          controller->SeekToCurrentFrame();
        }
      });
    }
  }
}

}  // namespace animax
}  // namespace lynx
