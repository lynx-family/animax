// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_PLAYER_ANIMAX_RENDERER_H_
#define ANIMAX_SRC_PLAYER_ANIMAX_RENDERER_H_

#include <atomic>
#include <memory>
#include <string>
#include <unordered_map>

#include "base/include/lynx_actor.h"
#include "include/base/visibility_state.h"
#include "include/player/animax_fit_position.h"
#include "include/player/animax_surface.h"
#include "include/player/composition_binding.h"
#include "include/property/layer_property_animation.h"
#include "src/base/monitor/metrics_data_source.h"
#include "src/base/monitor/timestamp_recorder.h"
#include "src/model/rect_model.h"
#include "src/player/independent_video_clock.h"
#include "src/property/property_updater.h"

namespace lynx {
namespace animax {

struct AnimaXPlayerContext;
class AnimaXPlayer;
class AnimaXMainController;
class AnimaXPlaybackEventHandler;
class CompositionModel;
class CompositionLayer;
class KeyPathElement;
class LayerModel;
class Matrix;
enum class LayerQueryType;
struct LayerQueryResult;
class AnimaXMetricsManager;
class Canvas;
class AnimaXPropertyUpdater;
class AlphaVideoLayer;
class AudioController;

class AnimaXRenderer : public MetricsDataSource {
 public:
  explicit AnimaXRenderer(
      std::weak_ptr<AnimaXPlaybackEventHandler> weak_playback_handler);
  ~AnimaXRenderer();

  void Init(std::shared_ptr<AnimaXPlayerContext>);

  // Surface management
  void CreateSurface(SurfaceCreationFactory creation_factory);
  void UpdateSurface(SurfaceUpdateFactory update_factory);
  double GetWidth() const { return width_; }
  double GetHeight() const { return height_; }

  // Composition management
  void UpdateComposition(int32_t src_index,
                         std::shared_ptr<CompositionModel> model);
  void SubmitComposition(std::shared_ptr<CompositionBindingState> state,
                         std::shared_ptr<CompositionBindingRequest> request,
                         CompositionBindingCommit commit);
  bool IsCurrentInstallation(uint64_t installation_id) const;
  CompositionLayer* GetCompositionLayer() const { return layer_.get(); }
  std::shared_ptr<CompositionModel> GetComposition() const { return model_; }
  bool IsCompositionAssetsLoaded();
  void EnsureSubscribeValidOrWarn();

  // Rendering operation
  void Render(double progress);
  void AnimateLayerProperties(
      const std::vector<LayerPropertyAnimationTrack>& tracks,
      double duration_ms, LayerPropertyAnimationCallback completion);
  void CancelLayerPropertyAnimation();
  void SetLayerPropertyAnimationVisibility(VisibilityState state, bool visible);
  enum class VideoRequest { kRejected, kAccepted, kLoadAssets };
  VideoRequest SetVideoLayerPlayback(const std::string& asset_id, bool playing,
                                     int32_t src_index,
                                     uint64_t installation_id = 0);
  void OnVideoAssetsLoaded(int32_t src_index, bool success);
  void SetVideoMaxFrameRate(double fps) { video_max_fps_ = fps; }
  void OnReceiverRenewed();
  void SetInBackground(bool is_in_background);

  // Tap event handler
  void OnTap(float x, float y);
  LayerQueryResult QueryLayer(const std::string& layer_name,
                              LayerQueryType query,
                              LayerBoundsSpace bounds_space);

  // Object fit and position
  void SetObjectFit(const ObjectFit object_fit);
  void SetObjectPosition(const ObjectPosition object_position);

  // Utility methods
  void Reload();
  void Destroy();
  // Marks the renderer as destroyed. May be called from the main thread.
  // Synchronously flags destroyed to prevent previously dispatched tasks
  // from accessing main-thread resources that no longer exist.
  void MarkDestroyed();
  void MarkPlatformSurfaceAsInvalid(bool is_invalid);

  // Property update
  void GetKeysForKeyPath(std::unique_ptr<AnimaXKeyPath> key_path,
                         AnimaXKeyPathCallback callback);
  void UpdateLayerProperty(std::unique_ptr<LayerStaticRequest> request);
  void SetResourceProperty(std::unique_ptr<ResourceUpdateRequest> request);
  void AddLayerPropertyCallback(std::unique_ptr<LayerCallbackRequest> request);
  void RemoveLayerAnimationTarget(const KeyPathElement* element,
                                  LayerPropertyType property);

  // FPS event handling
  void SetFpsEventInterval(long interval);

  // MetricsDataSource implementation
  void Trace(TraceEventType type) override;
  TimestampArray ExportTimestamps() const override;
  MetricsMap ExportMetricsMap() const override;

  // audio
  void AddAudioController(std::weak_ptr<AudioController> controller);
  void OnResume();
  void OnPause();
  void OnEnd();
  void OnCancel();
  void SetMuted(bool mute);
  void OnRerender();

 private:
  struct LayerPropertyAnimation;
  static constexpr int kPendingLayerFrameRetryCount = 2;

  bool CanRender() const;
  bool CanRenderLayerAnimation() const;
  bool DrawFrame(double progress, std::optional<double> property_progress);
  void RequestLayerPropertyFrame(
      int redraw_attempts = kPendingLayerFrameRetryCount);
  void RenderLayerPropertyFrame(uint64_t generation, int64_t timestamp_ns,
                                int redraw_attempts);
  LayerPropertyAnimationCallback TakeLayerPropertyAnimationCallback();
  LayerPropertyAnimationCallback TakeInterruptedLayerPropertyAnimation();
  void FinishLayerPropertyAnimation(LayerPropertyAnimationResult result);
  void InterruptLayerPropertyAnimation();
  void DrawPendingLayerState(
      int redraw_attempts = 1 + kPendingLayerFrameRetryCount);

  std::unique_ptr<AnimaXSurface> ReleaseSurface();
  void UpdateSurfaceInternal(std::unique_ptr<AnimaXSurface> surface);
  void UpdateEstimatedMemoryUsage();
  void ResizeCanvas(Canvas& canvas);
  void NotifyFirstFrameIfNeeded();

  void ResetIndependentVideos();
  void StartVideoClock();
  void StopVideoClock();
  void RequestVideoFrame();
  void OnVideoVSync(uint64_t generation, int64_t timestamp_ns);

  void StartAnimationIfNeeded();
  void StartAnimation();

  std::unique_ptr<AnimaXSurface> surface_;
  bool has_surface_before_ = false;

  /**
   * Indicates if the platform surface was invalid at creation (e.g., size 0x0
   * on Android). This flag prevents flush operations for fake surfaces,
   * avoiding rendered artifacts.
   */
  bool is_invalid_platform_surface_ = false;

  uint64_t installation_id_ = 0;
  bool installed_model_initialized_ = false;
  // Fixed to the layer's installation, unlike the animator's current handler.
  std::shared_ptr<AnimaXPlaybackEventHandler> layer_playback_handler_;
  std::shared_ptr<CompositionModel> model_;
  std::unique_ptr<CompositionLayer> layer_;
  std::unique_ptr<LayerModel> layer_model_;
  std::unique_ptr<Matrix> canvas_matrix_;

  ObjectFit object_fit_ = ObjectFit::kContain;
  ObjectPosition object_position_ = ObjectPosition::kCenter;

  std::weak_ptr<AnimaXPlayerContext> weak_context_;
  std::weak_ptr<shell::LynxActor<AnimaXMainController>> weak_controller_actor_;
  std::weak_ptr<AnimaXPlaybackEventHandler> weak_playback_handler_;

  // State variables
  float width_ = 0.f;
  float height_ = 0.f;
  int32_t model_width_ = 0;
  int32_t model_height_ = 0;
  float scale_factor_x_ = 0.f;
  float scale_factor_y_ = 0.f;

  bool has_rendered_first_frame_ = false;
  bool disable_render_in_background_ = false;
  std::atomic<bool> is_destroyed_ = false;
  std::atomic<bool> is_in_background_ = false;
  bool memory_usage_dirty_ = false;

  double latest_progress_ = 0;
  bool has_pending_layer_frame_ = false;
  uint8_t layer_animation_hidden_flags_ = 0;
  uint64_t next_layer_animation_generation_ = 0;
  std::unique_ptr<LayerPropertyAnimation> layer_animation_;
  std::unique_ptr<AnimaXPropertyUpdater> property_updater_;
  PeriodicalTimestampRecorder gpu_thread_recorder_;

  // All fields below are owned by the render actor. Repeated layers referencing
  // one video asset share its decoder and last composited frame.
  std::unordered_map<std::string, AlphaVideoLayer*> independent_videos_;
  int32_t src_index_ = 0;
  double video_max_fps_ = 0;
  bool loading_video_assets_ = false;
  AlphaVideoLayer* selected_video_ = nullptr;
  AlphaVideoLayer* playing_video_ = nullptr;
  uint64_t video_generation_ = 0;
  uint64_t pending_video_vsync_ = 0;
  IndependentVideoClock video_clock_;

  // audio
  std::vector<std::weak_ptr<AudioController>> audio_controllers_;
  bool mute_ = false;
};

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_PLAYER_ANIMAX_RENDERER_H_
