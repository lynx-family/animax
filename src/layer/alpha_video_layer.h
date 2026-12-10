// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_LAYER_ALPHA_VIDEO_LAYER_H_
#define ANIMAX_SRC_LAYER_ALPHA_VIDEO_LAYER_H_

#include <cmath>

#include "src/animation/base_keyframe_animation.h"
#include "src/content/effect/blur_element.h"
#include "src/layer/base_layer.h"
#include "src/model/value/base_value.h"
#include "src/render/image.h"
#include "src/render/paint.h"
#include "src/resource/asset/image_asset.h"
#include "src/resource/asset/video_asset.h"
#include "src/video/video_player.h"
#include "src/video/video_shader.h"

namespace lynx {
namespace animax {
class VideoShader;
class VideoPlayer;
class VideoPlayerProvider;

class AlphaVideoLayer : public BaseLayer {
 public:
  AlphaVideoLayer(LayerModel& layer_model, CompositionModel& composition);
  ~AlphaVideoLayer() override = default;

  void Init() override;

  bool IsIndependentVideo() const;
  struct VideoTiming {
    int32_t frame_count;
    float fps;
    bool IsValid() const {
      return frame_count > 0 && fps > 0 && std::isfinite(fps);
    }
  };
  VideoTiming GetVideoTiming() const;
  int32_t GetLastPresentedVideoFrame() const { return presented_frame_; }
  // All layers sharing an independently controlled asset in one composition
  // draw the same surface, even across authored layer visibility intervals.
  void SetPlaybackSource(AlphaVideoLayer* source);
  bool RequestIndependentFrame(int32_t frame);
  void PauseIndependentVideo();
  void BeginVideoFrame() { visited_in_frame_ = false; }
  bool VisitedInFrame() const { return visited_in_frame_; }

  void GetBounds(RectF& out_bounds, Matrix& parent_matrix,
                 bool apply_parent) override;
  void DrawLayer(Canvas& canvas, Matrix& matrix, int32_t alpha) override;

 private:
  void AttachAssetOnce();
  void InitVideoShader(bool use_downsample_size);
  void GetDrawBounds(RectF& bounds, Matrix& parent_matrix, bool apply_parent,
                     float composition_scale) override;
  void DrawProjectedBlur(Canvas& canvas, Image& image, float blurriness);
  void UpdateDownsampleSize(int32_t canvas_width, int32_t canvas_height);

  Image* UpdateCompositeImage(Canvas& canvas, RealContext* real_context);
  Image* GetCompositeImage(RealContext* real_context);
  Image* IndependentImage(Canvas& canvas, RealContext* real_context);
  int32_t GetCurrentFrame();

  std::unique_ptr<Paint> paint_;
  float scale_ = 1.0;
  RectF src_;
  RectF dst_;
  int32_t canvas_width_ = 0;
  int32_t canvas_height_ = 0;
  int32_t downsample_width_ = 0;
  int32_t downsample_height_ = 0;
  bool enable_downsample_ = false;

  std::unique_ptr<BlurElement> blur_;
  std::unique_ptr<Paint> projection_paint_;
  std::shared_ptr<ImageAsset> poster_;
  AlphaVideoLayer* playback_source_ = this;
  float shared_scale_ = 0.f;
  int32_t requested_frame_ = -1;
  int32_t presented_frame_ = -1;
  bool visited_in_frame_ = false;
  std::shared_ptr<VideoAsset> video_asset_;
  std::shared_ptr<VideoPlayerProvider> shader_provider_;
  std::unique_ptr<VideoShader> video_shader_;
  std::unique_ptr<VideoPlayer> video_player_;

  std::unique_ptr<Image> image_;

  bool has_attach_ = false;
};

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_LAYER_ALPHA_VIDEO_LAYER_H_
