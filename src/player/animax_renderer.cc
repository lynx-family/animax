// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/player/animax_renderer.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <utility>

#include "include/player/animax_player.h"
#include "include/player/animax_surface.h"
#include "src/base/log/log.h"
#include "src/base/monitor/animax_metric_names.h"
#include "src/base/monitor/animax_metrics_manager.h"
#include "src/base/monitor/trace_event.h"
#include "src/base/thread/task_runner.h"
#include "src/base/thread/thread_assert.h"
#include "src/base/util/event_warning_checker.h"
#include "src/base/util/memory_calculator.h"
#include "src/layer/alpha_video_layer.h"
#include "src/layer/composition_layer.h"
#include "src/parser/layer_parser.h"
#include "src/player/animax_ability.h"
#include "src/player/animax_main_controller.h"
#include "src/player/animax_playback_event_handler.h"
#include "src/player/animax_player_context.h"
#include "src/player/composition_binding_state.h"
#include "src/player/layer_query.h"
#include "src/player/vsync_dispatcher.h"
#include "src/property/animax_property_updater.h"
#include "src/render/matrix.h"
#include "src/render/real_context.h"
#include "src/render/surface.h"
#include "src/resource/log_util.h"

namespace lynx {
namespace animax {

namespace {

bool IsValidAnimationTrack(const LayerPropertyAnimationTrack& track) {
  if (track.key_path.empty() || !std::isfinite(track.from) ||
      !std::isfinite(track.to) ||
      std::abs(track.from) > std::numeric_limits<float>::max() ||
      std::abs(track.to) > std::numeric_limits<float>::max()) {
    return false;
  }
  if (track.step_at && !(*track.step_at >= 0 && *track.step_at <= 1)) {
    return false;
  }
  if (track.property == LayerPropertyType::kVisibility) {
    return track.step_at && (track.from == 0 || track.from == 1) &&
           (track.to == 0 || track.to == 1);
  }
  if (track.property == LayerPropertyType::kTransformOpacity) {
    return track.from >= 0 && track.from <= 100 && track.to >= 0 &&
           track.to <= 100;
  }
  return true;
}

void PostLayerPropertyCompletion(LayerPropertyAnimationCallback completion,
                                 LayerPropertyAnimationResult result) {
  if (completion) {
    GetAnimaXMainThread()->PostTask([completion = std::move(completion),
                                     result]() mutable { completion(result); });
  }
}

}  // namespace

struct AnimaXRenderer::LayerPropertyAnimation {
  struct Target {
    BaseLayer* layer;
    std::optional<double> previous_value;
  };

  struct Track {
    LayerPropertyType property;
    double from;
    double to;
    std::optional<double> step_at;
    std::vector<Target> targets;

    double Sample(double progress) const {
      if (step_at) {
        return progress < *step_at ? from : to;
      }
      return from * (1 - progress) + to * progress;
    }
  };

  std::vector<Track> tracks;
  LayerPropertyAnimationCallback completion;
  double duration_ms = 0;
  uint64_t generation = 0;
  std::optional<int64_t> start_ns;
  bool applied_pose = false;
};

AnimaXRenderer::AnimaXRenderer(
    std::weak_ptr<AnimaXPlaybackEventHandler> weak_playback_handler)
    : weak_playback_handler_(std::move(weak_playback_handler)) {
  property_updater_ = std::make_unique<AnimaXPropertyUpdater>(*this);
  gpu_thread_recorder_.SetFPSListener(weak_playback_handler_);
}

AnimaXRenderer::~AnimaXRenderer() {
  FinishLayerPropertyAnimation(LayerPropertyAnimationResult::kCancelled);
}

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

  const float width = surface->Width();
  const float height = surface->Height();
  if (width_ != width || height_ != height) {
    memory_usage_dirty_ = true;
  }
  width_ = width;
  height_ = height;
  surface_ = std::move(surface);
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
    if (has_pending_layer_frame_) {
      DrawPendingLayerState();
    } else {
      OnRerender();
    }
    StartVideoClock();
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
  auto completion = TakeInterruptedLayerPropertyAnimation();
  ReleaseSurface();
  ANIMAX_TRACE_EVENT_BEGIN(kCreateSurface);
  auto surface = creation_factory();
  ANIMAX_TRACE_EVENT_END();
  if (surface) {
    UpdateSurfaceInternal(std::move(surface));
  } else {
    ANIMAX_LOGI("CreateSurface failed, surface is null");
  }
  PostLayerPropertyCompletion(std::move(completion),
                              LayerPropertyAnimationResult::kCancelled);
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
  LayerPropertyAnimationCallback completion;
  if (!old_surface_valid || !new_surface || !new_surface->Valid()) {
    completion = TakeInterruptedLayerPropertyAnimation();
  }
  if (new_surface) {
    UpdateSurfaceInternal(std::move(new_surface));
  } else {
    ANIMAX_LOGI("UpdateSurface failed, new_surface is null");
  }
  PostLayerPropertyCompletion(std::move(completion),
                              LayerPropertyAnimationResult::kCancelled);
}

void AnimaXRenderer::UpdateComposition(
    int32_t src_index, std::shared_ptr<CompositionModel> model) {
  src_index_ = src_index;
  auto completion = TakeLayerPropertyAnimationCallback();
  if (model_) {
    ResetIndependentVideos();
  }
  audio_controllers_.clear();
  layer_.reset();
  layer_model_.reset();
  canvas_matrix_.reset();
  has_rendered_first_frame_ = false;
  model_ = std::move(model);
  memory_usage_dirty_ = true;
  latest_progress_ = 0;
  has_pending_layer_frame_ = false;
  StartAnimationIfNeeded();
  PostLayerPropertyCompletion(std::move(completion),
                              LayerPropertyAnimationResult::kCancelled);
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
        memory_usage_dirty_ = true;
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

  auto layer_completion = TakeLayerPropertyAnimationCallback();
  latest_progress_ = 0;
  has_pending_layer_frame_ = false;
  // Layer teardown may release platform media and must stay outside all locks.
  if (old_model) {
    ResetIndependentVideos();
  }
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
  PostLayerPropertyCompletion(std::move(layer_completion),
                              LayerPropertyAnimationResult::kCancelled);
}

bool AnimaXRenderer::IsCurrentInstallation(uint64_t installation_id) const {
  if (is_destroyed_ || installation_id != installation_id_) {
    return false;
  }
  // src/json content has no installation; skip the per-frame lookups.
  if (installation_id == 0) {
    return true;
  }
  auto context = weak_context_.lock();
  auto player = context ? context->weak_player.lock() : nullptr;
  return player && player->IsCurrentInstallation(installation_id);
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
  if (!model_->GetVideos().empty()) {
    layer_->BindIndependentVideos(independent_videos_);
  }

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

bool AnimaXRenderer::CanRender() const {
  return !(disable_render_in_background_ && is_in_background_.load()) &&
         !is_destroyed_ && layer_ && surface_ && surface_->Valid() &&
         !is_invalid_platform_surface_;
}

bool AnimaXRenderer::CanRenderLayerAnimation() const {
  return layer_animation_hidden_flags_ == 0 && !is_in_background_.load() &&
         CanRender();
}

void AnimaXRenderer::OnReceiverRenewed() {
  // A replacement may already have committed while the old binding was
  // cancelled.
  if (installation_id_ && IsCurrentInstallation(installation_id_)) {
    return;
  }
  ResetIndependentVideos();
  OnPause();
}

void AnimaXRenderer::ResetIndependentVideos() {
  StopVideoClock();
  selected_video_ = nullptr;
  loading_video_assets_ = false;
  independent_videos_.clear();
}

AnimaXRenderer::VideoRequest AnimaXRenderer::SetVideoLayerPlayback(
    const std::string& asset_id, bool playing, int32_t src_index,
    uint64_t installation_id) {
  const auto it = independent_videos_.find(asset_id);
  if (!layer_ || asset_id.empty() || it == independent_videos_.end() ||
      !IsCurrentInstallation(installation_id) || src_index != src_index_ ||
      (!playing && selected_video_ != it->second)) {
    return VideoRequest::kRejected;
  }

  auto* video = it->second;
  bool needs_assets = false;
  if (playing && !loading_video_assets_) {
    const auto timing = video->GetVideoTiming();
    needs_assets = timing.frame_count <= 0 && !installation_id_ &&
                   !IsCompositionAssetsLoaded();
    if (!needs_assets && !timing.IsValid()) return VideoRequest::kRejected;
  }
  StopVideoClock();
  selected_video_ = playing ? video : nullptr;
  video_clock_ = {};
  if (needs_assets) {
    loading_video_assets_ = true;
    return VideoRequest::kLoadAssets;
  }
  StartVideoClock();
  if (!playing_video_) {
    DrawPendingLayerState();
  }
  return VideoRequest::kAccepted;
}

void AnimaXRenderer::OnVideoAssetsLoaded(int32_t src_index, bool success) {
  if (src_index != src_index_ || !loading_video_assets_) {
    return;
  }
  loading_video_assets_ = false;
  // The selection may have changed or been paused while assets were loading.
  if (!success) {
    selected_video_ = nullptr;
    return;
  }
  StartVideoClock();
}

void AnimaXRenderer::StartVideoClock() {
  if (playing_video_ || !selected_video_ || loading_video_assets_ ||
      !CanRenderLayerAnimation() || !IsCurrentInstallation(installation_id_) ||
      !selected_video_->GetVideoTiming().IsValid()) {
    return;
  }
  playing_video_ = selected_video_;
  RequestVideoFrame();
}

void AnimaXRenderer::StopVideoClock() {
  ++video_generation_;
  if (pending_video_vsync_) {
    VSyncDispatcher::Instance().Cancel(pending_video_vsync_);
    pending_video_vsync_ = 0;
  }
  if (playing_video_) {
    video_clock_.Suspend(playing_video_->GetLastPresentedVideoFrame());
    playing_video_->PauseIndependentVideo();
    playing_video_ = nullptr;
  }
}

void AnimaXRenderer::RequestVideoFrame() {
  auto context = weak_context_.lock();
  if (!context || !playing_video_ || pending_video_vsync_) {
    return;
  }
  pending_video_vsync_ = VSyncDispatcher::Instance().SubscribeOnce(
      [weak_renderer = context->weak_renderer_actor,
       generation = video_generation_](int64_t timestamp_ns) {
        if (auto actor = weak_renderer.lock()) {
          actor->Act([generation, timestamp_ns](auto& renderer) {
            renderer->OnVideoVSync(generation, timestamp_ns);
          });
        }
      });
}

void AnimaXRenderer::OnVideoVSync(uint64_t generation, int64_t timestamp_ns) {
  if (generation != video_generation_ || !playing_video_) {
    return;
  }
  pending_video_vsync_ = 0;
  if (!CanRenderLayerAnimation() || !IsCurrentInstallation(installation_id_)) {
    StopVideoClock();
    return;
  }
  auto* video = playing_video_;
  const auto timing = video->GetVideoTiming();
  if (!timing.IsValid()) {
    StopVideoClock();
    selected_video_ = nullptr;
    DrawPendingLayerState();
    return;
  }
  const int32_t last_frame = timing.frame_count - 1;
  const auto frame =
      video_clock_.Target(timestamp_ns, timing.fps, last_frame, video_max_fps_);
  if (!frame) {
    // Leave the latest main progress pending until the next allowed VSync.
    RequestVideoFrame();
    return;
  }
  if (video->RequestIndependentFrame(*frame)) {
    has_pending_layer_frame_ = true;
  }
  // An active property animation draws the pending video and progress together.
  // The video clock owns retries while it is running.
  DrawPendingLayerState(1);
  if (generation != video_generation_ || !playing_video_) {
    return;
  }
  if (video_clock_.Finished(timestamp_ns, timing.fps, last_frame, *frame,
                            video->GetLastPresentedVideoFrame())) {
    StopVideoClock();
    selected_video_ = nullptr;
    DrawPendingLayerState();
    return;
  }
  RequestVideoFrame();
}

void AnimaXRenderer::Render(double progress) {
  latest_progress_ = progress;
  if (layer_animation_ || playing_video_) {
    has_pending_layer_frame_ = true;
  } else if (DrawFrame(progress, std::nullopt)) {
    has_pending_layer_frame_ = false;
  }
}

bool AnimaXRenderer::DrawFrame(double progress,
                               std::optional<double> property_progress) {
  if (!CanRender()) {
    return false;
  }

  const uint64_t generation =
      property_progress ? layer_animation_->generation : 0;
  ANIMAX_TRACE_EVENT(kRenderFrame);

  ANIMAX_TRACE_EVENT_BEGIN(kInterpolateFrame);
  Trace(TraceEventType::kRenderFrameStart);
  layer_->SetProgress(progress);
  ANIMAX_TRACE_EVENT_END();

  if (property_progress &&
      (!layer_animation_ || layer_animation_->generation != generation ||
       !CanRenderLayerAnimation())) {
    Trace(TraceEventType::kRenderFrameEnd);
    return false;
  }

  ANIMAX_TRACE_EVENT_BEGIN(kDrawFrame);
  Canvas* canvas = surface_->Canvas();
  if (!canvas) {
    ANIMAX_TRACE_EVENT_END();
    Trace(TraceEventType::kRenderFrameEnd);
    return false;
  }
  if (property_progress) {
    for (auto& track : layer_animation_->tracks) {
      const double value = track.Sample(*property_progress);
      for (auto& target : track.targets) {
        if (!layer_animation_->applied_pose) {
          target.previous_value =
              target.layer->GetLayerAnimationValue(track.property);
        }
        target.layer->ApplyLayerAnimationValue(track.property, value);
      }
    }
    layer_animation_->applied_pose = true;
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
  if (selected_video_) {
    selected_video_->BeginVideoFrame();
  }
  layer_->Draw(*canvas, *matrix, 255);
  canvas->Restore();

  // A hidden layer has no decoder work to do. Keep the selection dormant
  // until a timeline or property update draws one of its instances again.
  if (playing_video_ && !playing_video_->VisitedInFrame()) {
    StopVideoClock();
  } else if (!playing_video_ && selected_video_ &&
             selected_video_->VisitedInFrame()) {
    StartVideoClock();
  }

  ANIMAX_TRACE_EVENT_END();
  surface_->Flush();
  NotifyFirstFrameIfNeeded();

  Trace(TraceEventType::kRenderFrameEnd);
  return true;
}

void AnimaXRenderer::AnimateLayerProperties(
    const std::vector<LayerPropertyAnimationTrack>& tracks, double duration_ms,
    LayerPropertyAnimationCallback completion) {
  const auto invalid = [&completion]() {
    PostLayerPropertyCompletion(std::move(completion),
                                LayerPropertyAnimationResult::kInvalid);
  };
  if (!CanRenderLayerAnimation() || !has_rendered_first_frame_ ||
      tracks.empty() || !std::isfinite(duration_ms) || duration_ms < 0) {
    invalid();
    return;
  }

  std::unordered_map<BaseLayer*, std::unordered_map<LayerPropertyType, size_t>>
      track_indices;
  auto animation = std::make_unique<LayerPropertyAnimation>();
  for (const auto& track : tracks) {
    if (!IsValidAnimationTrack(track)) {
      invalid();
      return;
    }

    ResolvedKeyPathElements matches;
    layer_->ResolveKeyPath(AnimaXKeyPath(track.key_path), 0, matches,
                           AnimaXKeyPath());
    if (matches.empty()) {
      invalid();
      return;
    }

    LayerPropertyAnimation::Track bound{
        track.property, track.from, track.to, track.step_at, {}};
    const size_t track_index = animation->tracks.size();
    for (const auto& match : matches) {
      auto* layer = match.second->AsBaseLayer();
      if (!layer || !layer->CanAnimateLayerProperty(track.property)) {
        invalid();
        return;
      }
      const auto [owner, inserted] =
          track_indices[layer].try_emplace(track.property, track_index);
      if (!inserted && owner->second != track_index) {
        invalid();
        return;
      }
      // Multiple layers can resolve the same shared matte within one track.
      if (inserted) {
        bound.targets.push_back({layer, std::nullopt});
      }
    }
    animation->tracks.push_back(std::move(bound));
  }

  auto previous = TakeLayerPropertyAnimationCallback();
  animation->completion = std::move(completion);
  animation->duration_ms = duration_ms;
  animation->generation = ++next_layer_animation_generation_;
  layer_animation_ = std::move(animation);
  RequestLayerPropertyFrame();
  PostLayerPropertyCompletion(std::move(previous),
                              LayerPropertyAnimationResult::kCancelled);
}

void AnimaXRenderer::RequestLayerPropertyFrame(int redraw_attempts) {
  if (!layer_animation_ &&
      (!has_pending_layer_frame_ || !CanRenderLayerAnimation())) {
    return;
  }
  auto context = weak_context_.lock();
  auto controller = weak_controller_actor_.lock();
  if (!context || !controller) {
    InterruptLayerPropertyAnimation();
    return;
  }

  const auto generation = next_layer_animation_generation_;
  controller->Act([weak_renderer = context->weak_renderer_actor, generation,
                   redraw_attempts](auto& main) {
    main->RequestLayerPropertyFrame([weak_renderer, generation,
                                     redraw_attempts](int64_t timestamp_ns) {
      if (auto actor = weak_renderer.lock()) {
        actor->Act([generation, timestamp_ns, redraw_attempts](auto& renderer) {
          renderer->RenderLayerPropertyFrame(generation, timestamp_ns,
                                             redraw_attempts);
        });
      }
    });
  });
}

void AnimaXRenderer::RenderLayerPropertyFrame(uint64_t generation,
                                              int64_t timestamp_ns,
                                              int redraw_attempts) {
  if (next_layer_animation_generation_ != generation) {
    return;
  }
  if (!layer_animation_) {
    DrawPendingLayerState(redraw_attempts);
    return;
  }
  if (layer_animation_->tracks.empty()) {
    has_pending_layer_frame_ = true;
    CancelLayerPropertyAnimation();
    return;
  }
  auto& animation = *layer_animation_;
  if (!animation.start_ns) {
    animation.start_ns = timestamp_ns;
  }
  const double elapsed_ms =
      static_cast<double>(timestamp_ns - *animation.start_ns) / 1e6;
  const double progress =
      animation.duration_ms == 0
          ? 1
          : std::clamp(elapsed_ms / animation.duration_ms, 0.0, 1.0);
  const bool pending = std::exchange(has_pending_layer_frame_, false);
  const bool drew_frame = DrawFrame(latest_progress_, progress);
  if (!drew_frame) {
    has_pending_layer_frame_ |= pending;
  }
  if (!layer_animation_ || layer_animation_->generation != generation) {
    return;
  }
  if (!drew_frame) {
    if (redraw_attempts > 0 && CanRenderLayerAnimation()) {
      RequestLayerPropertyFrame(redraw_attempts - 1);
      return;
    }
    InterruptLayerPropertyAnimation();
    RequestLayerPropertyFrame();
  } else if (progress == 1 && !layer_animation_->tracks.empty()) {
    FinishLayerPropertyAnimation(LayerPropertyAnimationResult::kFinished);
  } else {
    // Schedule the next tick only after the GPU thread handled this one.
    RequestLayerPropertyFrame();
  }
}

LayerPropertyAnimationCallback
AnimaXRenderer::TakeLayerPropertyAnimationCallback() {
  if (!layer_animation_) {
    return nullptr;
  }
  auto animation = std::move(layer_animation_);
  return std::move(animation->completion);
}

void AnimaXRenderer::FinishLayerPropertyAnimation(
    LayerPropertyAnimationResult result) {
  PostLayerPropertyCompletion(TakeLayerPropertyAnimationCallback(), result);
}

void AnimaXRenderer::CancelLayerPropertyAnimation() {
  auto completion = TakeLayerPropertyAnimationCallback();
  DrawPendingLayerState();
  PostLayerPropertyCompletion(std::move(completion),
                              LayerPropertyAnimationResult::kCancelled);
}

void AnimaXRenderer::RemoveLayerAnimationTarget(const KeyPathElement* element,
                                                LayerPropertyType property) {
  if (!layer_animation_) {
    return;
  }
  auto& tracks = layer_animation_->tracks;
  for (auto& track : tracks) {
    if (track.property != property) {
      continue;
    }
    // A newer property update owns this value, including after interruption.
    auto& targets = track.targets;
    targets.erase(std::remove_if(targets.begin(), targets.end(),
                                 [element](const auto& target) {
                                   return target.layer == element;
                                 }),
                  targets.end());
  }
  tracks.erase(
      std::remove_if(tracks.begin(), tracks.end(),
                     [](const auto& track) { return track.targets.empty(); }),
      tracks.end());
}

LayerPropertyAnimationCallback
AnimaXRenderer::TakeInterruptedLayerPropertyAnimation() {
  if (layer_animation_ && layer_animation_->applied_pose) {
    for (const auto& track : layer_animation_->tracks) {
      for (const auto& target : track.targets) {
        target.layer->RestoreLayerAnimationValue(track.property,
                                                 target.previous_value);
      }
    }
    has_pending_layer_frame_ = true;
  }
  return TakeLayerPropertyAnimationCallback();
}

void AnimaXRenderer::InterruptLayerPropertyAnimation() {
  PostLayerPropertyCompletion(TakeInterruptedLayerPropertyAnimation(),
                              LayerPropertyAnimationResult::kCancelled);
}

void AnimaXRenderer::DrawPendingLayerState(int redraw_attempts) {
  if (layer_animation_ || !has_pending_layer_frame_ ||
      !CanRenderLayerAnimation()) {
    return;
  }
  has_pending_layer_frame_ = false;
  if (!DrawFrame(latest_progress_, std::nullopt)) {
    has_pending_layer_frame_ = true;
    // A recovery event may arrive before a canvas is available. Retry even if
    // the main timeline is paused, then leave the frame pending.
    if (redraw_attempts > 1) {
      RequestLayerPropertyFrame(redraw_attempts - 1);
    }
  }
}

void AnimaXRenderer::SetLayerPropertyAnimationVisibility(VisibilityState state,
                                                         bool visible) {
  const auto flag = static_cast<uint8_t>(state);
  if (visible) {
    layer_animation_hidden_flags_ &= ~flag;
    DrawPendingLayerState();
    StartVideoClock();
  } else {
    layer_animation_hidden_flags_ |= flag;
    StopVideoClock();
    InterruptLayerPropertyAnimation();
  }
}

void AnimaXRenderer::SetInBackground(bool is_in_background) {
  is_in_background_.store(is_in_background);
  if (is_in_background) {
    StopVideoClock();
    InterruptLayerPropertyAnimation();
  } else {
    DrawPendingLayerState();
    StartVideoClock();
  }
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
  ResetIndependentVideos();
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
  has_pending_layer_frame_ = false;
  FinishLayerPropertyAnimation(LayerPropertyAnimationResult::kCancelled);
}

void AnimaXRenderer::MarkDestroyed() { is_destroyed_ = true; }

void AnimaXRenderer::MarkPlatformSurfaceAsInvalid(bool is_invalid) {
  is_invalid_platform_surface_ = is_invalid;
  if (!is_invalid && installation_id_ != 0 && !installed_model_initialized_) {
    StartAnimationIfNeeded();
  }
  if (is_invalid) {
    StopVideoClock();
    InterruptLayerPropertyAnimation();
  } else {
    DrawPendingLayerState();
    StartVideoClock();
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

  if (memory_usage_dirty_ || scale_factor_x_ != scale_factor_x ||
      scale_factor_y_ != scale_factor_y) {
    scale_factor_x_ = scale_factor_x;
    scale_factor_y_ = scale_factor_y;
    UpdateEstimatedMemoryUsage();
    memory_usage_dirty_ = false;
  }

  canvas.SetCompositionScale(std::min(scale_factor_x, scale_factor_y));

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
  auto completion = TakeInterruptedLayerPropertyAnimation();
  if (installation_id_ != 0) {
    if (!installed_model_initialized_) {
      StartAnimationIfNeeded();
    } else if (auto controller = weak_controller_actor_.lock()) {
      controller->Act([id = installation_id_](auto& impl) {
        impl->NotifyInstallationFrameEvent(Event::kReady, id);
      });
    }
    PostLayerPropertyCompletion(std::move(completion),
                                LayerPropertyAnimationResult::kCancelled);
    return;
  }
  auto controller_actor = weak_controller_actor_.lock();
  if (controller_actor && model_) {
    controller_actor->Act([](auto& controller) {
      controller->NotifyCurrentFrameEvent(Event::kCompositionReady);
    });
    if (surface_) {
      controller_actor->Act([](auto& controller) {
        controller->NotifyCurrentFrameEvent(Event::kReady);
      });
    }
  }
  PostLayerPropertyCompletion(std::move(completion),
                              LayerPropertyAnimationResult::kCancelled);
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
