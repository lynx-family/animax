// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/layer/alpha_video_layer.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "src/base/monitor/trace_event.h"
#include "src/base/thread/thread_assert.h"
#include "src/base/util/event_warning_checker.h"
#include "src/player/animax_ability.h"
#include "src/resource/asset/video_asset.h"
#include "src/video/video_player.h"
#include "src/video/video_player_service.h"

namespace lynx {
namespace animax {

AlphaVideoLayer::AlphaVideoLayer(LayerModel& layer_model,
                                 CompositionModel& composition)
    : BaseLayer(layer_model, composition),
      paint_(std::make_unique<Paint>()),
      scale_(composition.GetScale()) {
  paint_->SetAntiAlias(true);

  auto id = layer_model_.GetRefId();
  std::shared_ptr<VideoAsset> video = composition.GetVideos()[id];
  if (video) {
    video_asset_ = video;
    if (IsIndependentVideo()) {
      auto& images = composition.GetImages();
      auto poster = images.find(video_asset_->Model().poster_id);
      if (poster != images.end()) {
        poster_ = poster->second;
      }
    }
  } else {
    ANIMAX_LOGE("video " << id << " is null");
  }
}

void AlphaVideoLayer::Init() {
  BaseLayer::Init();
  if (!IsIndependentVideo()) {
    AttachAssetOnce();
  } else if (GetBlurEffect()) {
    blur_ = std::make_unique<BlurElement>(*this);
    blur_->Init();
    if (video_asset_->Model().composition_space_blur) {
      projection_paint_ = std::make_unique<Paint>();
    }
  }
}

bool AlphaVideoLayer::IsIndependentVideo() const {
  return video_asset_ && video_asset_->Model().independent_playback;
}

void AlphaVideoLayer::SetPlaybackSource(AlphaVideoLayer* source) {
  playback_source_ = source;
  if (source == this) {
    auto context = weak_context_.lock();
    auto ability = context ? context->weak_ability.lock() : nullptr;
    enable_downsample_ = ability && ability->IsDownsampleVideoEnabled();
  }
  if (!source->enable_downsample_) return;

  // Size a shared texture before projection. A layer may first appear edge-on.
  // Use the largest authored scale across aliases, never a transient pose.
  float scale = 1.f;
  auto* size = layer_model_.GetTransform()->GetScale();
  if (size && size->IsStatic() && !size->GetKeyframes().empty()) {
    if (auto* value = size->GetKeyframes().front()->GetStartValue<ScaleF>()) {
      scale = std::max(std::abs(value->GetX()), std::abs(value->GetY()));
    }
  }
  source->shared_scale_ = std::max(source->shared_scale_, scale);
}

AlphaVideoLayer::VideoTiming AlphaVideoLayer::GetVideoTiming() const {
  if (!video_asset_ || !video_asset_->IsValid()) return {};
  return {video_asset_->GetFrameCount(), video_asset_->GetFrameRate()};
}

bool AlphaVideoLayer::RequestIndependentFrame(int32_t frame) {
  // The clock clamps the target. Retry until the texture matches it.
  if (frame == requested_frame_ && frame == presented_frame_) return false;
  requested_frame_ = frame;
  return true;
}

void AlphaVideoLayer::PauseIndependentVideo() {
  requested_frame_ = -1;
  // The RGBA output belongs to the shader, not the platform decoder. It can
  // keep drawing at any orbit position while another asset takes the decoder.
  if (video_player_) {
    ANIMAX_TRACE_EVENT(kReleaseVideoDecoder);
    video_player_.reset();
  }
  has_attach_ = false;
}

void AlphaVideoLayer::AttachAssetOnce() {
  ThreadAssert::Assert(ThreadAssert::Type::kGPU);
  auto context = weak_context_.lock();
  if (!context) {
    return;
  }
  auto ability = context->weak_ability.lock();
  auto player = context->weak_player.lock();
  if (!player || !video_asset_ || has_attach_ || !video_asset_->IsValid()) {
    return;
  }

  if (ability) {
    enable_downsample_ = ability->IsDownsampleVideoEnabled();
  }

  ANIMAX_LOGI("AttachAssetOnce on video: " << video_asset_->Model().id);
  auto provider =
      VideoPlayerService::GetInstance().GetProvider(ability, video_asset_);
  if (!provider) {
    return;
  }
  const bool is_downsample_size_valid =
      enable_downsample_ && downsample_width_ > 0 && downsample_height_ > 0;
  if (!video_shader_ || shader_provider_ != provider ||
      !video_shader_->Valid()) {
    auto shader = provider->CreateVideoShader(ability);
    if (!shader) {
      return;
    }
    // A paused layer can reuse its output only with the same provider.
    image_.reset();
    presented_frame_ = -1;
    video_shader_ = std::move(shader);
    shader_provider_ = provider;
    InitVideoShader(is_downsample_size_valid);
  }

  video_player_ = provider->CreateVideoPlayer(std::move(ability));
  if (!video_player_) {
    return;
  }
  video_player_->SetListener(weak_listener_);
  video_player_->AttachAsset(video_asset_);

  if (is_downsample_size_valid) {
    video_player_->UpdateOutputFrameSize(downsample_width_, downsample_height_);
  }

  has_attach_ = true;
}

void AlphaVideoLayer::InitVideoShader(bool is_downsample_size_valid) {
  int32_t video_width = video_asset_->GetVideoWidth();
  int32_t video_height = video_asset_->GetVideoHeight();
  EventWarningChecker::CheckIllegalAlphaVideoSize(
      video_width, video_height,
      [this](EventWarning warning, const std::string& warning_msg) {
        if (auto listener = weak_listener_.lock()) {
          listener->OnLayerWarning(warning, warning_msg);
        }
      });

  std::array<float, 4> rgb_frame{
      float(video_asset_->GetRgbX()) / video_width,
      float(video_asset_->GetRgbY()) / video_height,
      float(video_asset_->GetRgbWidth()) / video_width,
      float(video_asset_->GetRgbHeight()) / video_height};
  std::array<float, 4> a_frame{
      float(video_asset_->GetAlphaX()) / video_width,
      float(video_asset_->GetAlphaY()) / video_height,
      float(video_asset_->GetAlphaWidth()) / video_width,
      float(video_asset_->GetAlphaHeight()) / video_height};
  int32_t composite_texture_width = video_asset_->GetRgbWidth();
  int32_t composite_texture_height = video_asset_->GetRgbHeight();

  if (is_downsample_size_valid) {
    composite_texture_width = downsample_width_;
    composite_texture_height = downsample_height_;
  }

  // VideoShader / VideoPlayer ensure any backend-specific rendering context
  // (e.g. the Vulkan path's offscreen EGL context) themselves around their GL
  // resource creation, so no scope is needed here.
  video_shader_->Init(composite_texture_width, composite_texture_height,
                      rgb_frame, a_frame);
#if !defined(OS_WIN) && !defined(OS_LINUX)
  // On Windows and Linux, shader init is asynchronous, so validity cannot be
  // checked here.
  if (!video_shader_->Valid()) {
    ANIMAX_LOGE("OnLayerError, code: "
                << static_cast<int32_t>(EventError::kVideoPlayerError)
                << ", message: video shader init error");
    if (auto listener = weak_listener_.lock()) {
      listener->OnLayerError(EventError::kVideoPlayerError,
                             "video shader init error");
    }
  }
#endif
}

void AlphaVideoLayer::GetBounds(RectF& out_bounds, Matrix& parent_matrix,
                                bool apply_parent) {
  BaseLayer::GetBounds(out_bounds, parent_matrix, apply_parent);
  if (video_asset_) {
    out_bounds.Set(0, 0, video_asset_->GetRgbWidth() * scale_,
                   video_asset_->GetRgbHeight() * scale_);
    bounds_matrix_->MapRect(out_bounds);
  }
}

void AlphaVideoLayer::UpdateDownsampleSize(int32_t canvas_width,
                                           int32_t canvas_height) {
  if (canvas_width <= 0 || canvas_height <= 0 || !video_asset_) {
    return;
  }

  int32_t video_width = video_asset_->GetRgbWidth();
  int32_t video_height = video_asset_->GetRgbHeight();
  int32_t downsample_width = 0;
  int32_t downsample_height = 0;
  if (canvas_width < video_width && canvas_height < video_height) {
    downsample_width = canvas_width;
    downsample_height = canvas_height;
  }

  if (downsample_width != downsample_width_ ||
      downsample_height != downsample_height_) {
    downsample_width_ = downsample_width;
    downsample_height_ = downsample_height;
    has_attach_ = false;
    presented_frame_ = -1;
    image_.reset();
    video_shader_.reset();
    video_player_.reset();

    ANIMAX_LOGI("UpdateDownsampleSize: " << downsample_width_ << "*"
                                         << downsample_height_);
  }
}

void AlphaVideoLayer::DrawLayer(Canvas& canvas, Matrix& parent_matrix,
                                int32_t parent_alpha) {
  if (!video_asset_) return;
  const bool independent = IsIndependentVideo();
  auto* real_context = canvas.GetRealContext();
  auto* image = independent
                    ? playback_source_->IndependentImage(canvas, real_context)
                    : UpdateCompositeImage(canvas, real_context);
  std::shared_ptr<Image> poster;
  if (!image && independent && poster_) {
    auto* uploads = canvas.GetUploadedImages();
    poster = uploads ? uploads->GetImage(poster_, real_context)
                     : poster_->GetImage(real_context);
    image = poster.get();
  }
  if (image == nullptr) {
    return;
  }

  paint_->SetAlpha(parent_alpha);
  if (blur_ && !projection_paint_) {
    blur_->Draw(*paint_, *this, false);
  }

  canvas.Save();
  canvas.Concat(parent_matrix);

  auto dst_width = static_cast<int>(video_asset_->GetRgbWidth() * scale_);
  auto dst_height = static_cast<int>(video_asset_->GetRgbHeight() * scale_);
  if (enable_downsample_ && !independent) {
    if (canvas_width_ != canvas.GetWidth() ||
        canvas_height_ != canvas.GetHeight()) {
      canvas_width_ = canvas.GetWidth();
      canvas_height_ = canvas.GetHeight();

      auto current_matrix = canvas.GetMatrix();
      RectF video_canvas_rect(0, 0, dst_width, dst_height);
      current_matrix->MapRect(video_canvas_rect);

      UpdateDownsampleSize(video_canvas_rect.GetWidth(),
                           video_canvas_rect.GetHeight());
      image = UpdateCompositeImage(canvas, canvas.GetRealContext());
      if (image == nullptr) {
        canvas.Restore();
        return;
      }
    }
  }

  src_.Set(0, 0, static_cast<int>(image->GetWidth()),
           static_cast<int>(image->GetHeight()));
  dst_.Set(0, 0, dst_width, dst_height);

  if (projection_paint_ && blur_->GetBlurRadius() > 0.f) {
    DrawProjectedBlur(canvas, *image, blur_->GetBlurRadius());
  } else {
    canvas.DrawImageRect(*image, src_, dst_, *paint_);
  }
  canvas.Restore();
}

namespace {
float BlurOutset(float strength) { return std::ceil(strength * .5f) + 1.f; }
}  // namespace

void AlphaVideoLayer::GetDrawBounds(RectF& bounds, Matrix& parent_matrix,
                                    bool apply_parent,
                                    float composition_scale) {
  GetBounds(bounds, parent_matrix, apply_parent);
  if (!projection_paint_ || composition_scale <= 0.f || bounds.IsEmpty()) {
    return;
  }
  const float strength = blur_->GetBlurRadius() * composition_scale;
  if (strength > 0.f) {
    const float halo = BlurOutset(strength) / composition_scale;
    bounds.Set(bounds.GetLeft() - halo, bounds.GetTop() - halo,
               bounds.GetRight() + halo, bounds.GetBottom() + halo);
  }
}

void AlphaVideoLayer::DrawProjectedBlur(Canvas& canvas, Image& image,
                                        float blurriness) {
  auto transform = canvas.GetMatrix();
  RectF bounds = dst_;
  transform->MapRect(bounds);
  // Capture the projected card in surface pixels. Keep a halo outside the
  // viewport so offscreen source pixels can contribute to the visible blur.
  const float strength = blurriness * canvas.GetCompositionScale();
  const float halo = BlurOutset(strength);
  bounds.Set(bounds.GetLeft() - halo, bounds.GetTop() - halo,
             bounds.GetRight() + halo, bounds.GetBottom() + halo);
  if (!bounds.Intersect(-halo, -halo, canvas.GetWidth() + halo,
                        canvas.GetHeight() + halo)) {
    return;
  }

  canvas.ResetMatrix();
  projection_paint_->SetMaskFilter(GetBlurMaskFilter(strength));
  canvas.SaveLayer(bounds, *projection_paint_);
  canvas.Concat(*transform);
  canvas.DrawImageRect(image, src_, dst_, *paint_);
  canvas.Restore();
}

Image* AlphaVideoLayer::IndependentImage(Canvas& canvas,
                                         RealContext* real_context) {
  // Even a failed attempt is shared by all instances in this composition pass.
  if (!visited_in_frame_ && requested_frame_ >= 0 &&
      requested_frame_ != presented_frame_) {
    // Never replace a paused frame or resize between draws of the same frame.
    if (enable_downsample_ && (canvas_width_ != canvas.GetWidth() ||
                               canvas_height_ != canvas.GetHeight())) {
      canvas_width_ = canvas.GetWidth();
      canvas_height_ = canvas.GetHeight();
      const float scale =
          std::min(1.f, shared_scale_ * scale_ * canvas.GetCompositionScale());
      UpdateDownsampleSize(std::ceil(video_asset_->GetRgbWidth() * scale),
                           std::ceil(video_asset_->GetRgbHeight() * scale));
    }
    UpdateCompositeImage(canvas, real_context);
  }
  visited_in_frame_ = true;
  if (presented_frame_ >= 0 && image_) {
    return image_.get();
  }
  return nullptr;
}

Image* AlphaVideoLayer::UpdateCompositeImage(Canvas& canvas,
                                             RealContext* real_context) {
  AttachAssetOnce();
  auto composite_image = GetCompositeImage(real_context);
  if (!composite_image || !video_shader_ || !video_player_) {
    return nullptr;
  }

  const int32_t frame =
      IsIndependentVideo() ? requested_frame_ : GetCurrentFrame();
  // BeginFrame returns a scope that holds any backend rendering context current
  // for the GL work below and commits the frame on destruction. The scope is
  // destroyed as this function returns, after the texture has been composed, so
  // GL completion is bridged to the active backend surface before the caller
  // draws the composite image.
  auto frame_scope = video_shader_->BeginFrame(&canvas, real_context);
  if (frame_scope && frame_scope->Ready()) {
    // update video texture
    auto video_texture = video_player_->UpdateTexture(frame);
    // compose video texture into composite texture
    if (video_texture) {
      video_shader_->Draw(std::move(video_texture),
                          video_player_->GetTransform());
      if (IsIndependentVideo()) {
        presented_frame_ = frame;
      }
    }
  }

  return composite_image;
}

int32_t AlphaVideoLayer::GetCurrentFrame() {
  auto& keyframe = in_out_animation_->GetCurrentKeyframe();
  float progress_into_frame =
      in_out_animation_->GetProgress() - keyframe.GetStartProgress();
  int32_t frame = std::round(progress_into_frame * keyframe.GetDurationMs() *
                             video_asset_->GetFrameRate() / 1000);
  const int32_t frame_count = video_asset_->GetFrameCount();
  if (frame >= frame_count) {
    frame = frame_count - 1;
  } else if (frame < 0) {
    frame = 0;
  }
  return frame;
}

Image* AlphaVideoLayer::GetCompositeImage(RealContext* real_context) {
  if (!video_asset_ || !video_asset_->IsValid() || !video_shader_ ||
      !video_shader_->Valid()) {
    return nullptr;
  }
  if (!image_) {
    image_ = video_shader_->GetOutputImage(real_context);
  }
  return image_.get();
}

}  // namespace animax
}  // namespace lynx
