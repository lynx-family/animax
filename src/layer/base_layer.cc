// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/layer/base_layer.h"

#include <algorithm>
#include <cmath>
#include <memory>

#include "src/base/log/log.h"
#include "src/layer/alpha_video_layer.h"
#include "src/layer/composition_layer.h"
#include "src/layer/image_layer.h"
#include "src/layer/null_layer.h"
#include "src/layer/shape_layer.h"
#include "src/layer/solid_layer.h"
#include "src/layer/text_layer.h"
#include "src/model/animatable/animatable_transform_model.h"
#include "src/property/key_path_resolve_util.h"

namespace lynx {
namespace animax {

namespace {
constexpr int32_t kDefaultLayerOpacity = 100;
}  // namespace

BaseLayer::BaseLayer(LayerModel& layer_model, CompositionModel& model)
    : layer_model_(layer_model),
      composition_(model),
      matrix_(std::make_unique<Matrix>()),
      parent_matrix_(std::make_unique<Matrix>()),
      path_(std::make_unique<Path>()),
      bounds_matrix_(std::make_unique<Matrix>()),
      content_paint_(std::make_unique<Paint>()),
      dst_in_paint_(std::make_unique<Paint>()),
      dst_out_paint_(std::make_unique<Paint>()),
      matte_paint_(std::make_unique<Paint>()),
      clear_paint_(std::make_unique<Paint>()),
      blend_paint_(std::make_unique<Paint>()) {
  content_paint_->SetAntiAlias(true);

  dst_in_paint_->SetAntiAlias(true);
  dst_in_paint_->SetBlendMode(BlendModeType::kDstIn);

  dst_out_paint_->SetAntiAlias(true);
  dst_out_paint_->SetBlendMode(BlendModeType::kDstOut);

  matte_paint_->SetAntiAlias(true);

  clear_paint_->SetBlendMode(BlendModeType::kClear);

  blend_paint_->SetAntiAlias(true);
}

void BaseLayer::Init() {
  if (layer_model_.GetMatteType() == MatteType::kAlphaInverted) {
    matte_paint_->SetBlendMode(BlendModeType::kDstOut);
  } else {
    matte_paint_->SetBlendMode(BlendModeType::kDstIn);
  }

  transform_ = layer_model_.GetTransform()->CreateAnimation();
  transform_->AddAnimationToLayer(*this);
  transform_->AddListener(this);

  auto& masks = layer_model_.GetMasks();
  if (!masks.empty()) {
    mask_ = std::unique_ptr<MaskKeyframeAnimation>(
        new MaskKeyframeAnimation(masks));
    for (auto& animation : mask_->GetMaskAnimations()) {
      animation->AddUpdateListener(this);
    }
    for (auto& animation : mask_->GetOpacityAnimations()) {
      AddAnimation(animation.get());
      animation->AddUpdateListener(this);
    }
  }

  SetUpInOutAnimations();
}

void BaseLayer::SetUpInOutAnimations() {
  if (!layer_model_.GetInOutFrames().empty()) {
    in_out_animation_ = std::unique_ptr<FloatKeyframeAnimation>(
        new FloatKeyframeAnimation(layer_model_.GetSharedInOutFrames()));
    in_out_animation_->SetIsDiscrete();
    in_out_listener_ = std::unique_ptr<InOutAnimationListener>(
        new InOutAnimationListener(*this));
    in_out_animation_->AddUpdateListener(in_out_listener_.get());
    SetVisible(in_out_animation_->GetValue().Get() == 1.0);
    AddAnimation(in_out_animation_.get());
  } else {
    SetVisible(true);
  }
}

void BaseLayer::Draw(Canvas& canvas, Matrix& parent_matrix,
                     int32_t parent_alpha) {
  if (!visible_ || IsHidden()) {
    return;
  }

  BuildParentLayerListIfNeeded();

  matrix_->Set(parent_matrix);

  for (auto it = parent_layers_.rbegin(); it != parent_layers_.rend(); it++) {
    matrix_->PreConcat((*it)->transform_->GetMatrix());
  }

  parent_matrix_->Set(*matrix_);

  int32_t opacity = kDefaultLayerOpacity;
  if (auto override_opacity = transform_->GetLayerAnimationValue(
          LayerPropertyType::kTransformOpacity)) {
    opacity = static_cast<int32_t>(*override_opacity);
  } else if (auto* opacity_animation = transform_->GetOpacity()) {
    auto opacity_value = opacity_animation->GetValue().Get();
    if (opacity_value != Integer::kMin) {
      opacity = opacity_value;
    }
  }

  auto alpha = (parent_alpha / 255.0 * (opacity / 100.0) * 255.0);
  auto blend_mode = layer_model_.GetBlendMode();

  if (!HasMatteOnThisLayer() && !HasMaskOnThisLayer() &&
      blend_mode == BlendModeType::kNormal) {
    matrix_->PreConcat(transform_->GetMatrix());
    DrawLayer(canvas, *matrix_, alpha);
    return;
  }

  GetDrawBounds(rect_, *matrix_, false, canvas.GetCompositionScale());

  IntersectBoundsWithMatte(rect_, parent_matrix);

  matrix_->PreConcat(transform_->GetMatrix());
  IntersectBoundsWithMask(rect_, *matrix_);

  canvas_bounds_.Set(0, 0, canvas.GetWidth(), canvas.GetHeight());
  canvas_matrix_ = canvas.GetMatrix();

  bool can_intersect_canvas_bounds = true;
  if (!canvas_matrix_->IsIdentity()) {
    Matrix inverse_canvas_matrix;
    if (canvas_matrix_->InvertZ0Plane(inverse_canvas_matrix)) {
      inverse_canvas_matrix.MapRect(canvas_bounds_);
    } else {
      // Canvas bounds clipping is only an optimization. If the z=0 plane is
      // edge-on or otherwise non-invertible, keep the layer bounds unchanged.
      can_intersect_canvas_bounds = false;
    }
  }
  if (can_intersect_canvas_bounds && !rect_.Intersect(canvas_bounds_)) {
    rect_.Set(0, 0, 0, 0);
  }

  if (rect_.GetWidth() >= 1 && rect_.GetHeight() >= 1) {
    blend_paint_->SetAlpha(255);
    blend_paint_->SetBlendMode(blend_mode);

    canvas.SaveLayer(rect_, *blend_paint_);

    ClearCanvas(canvas);

    DrawLayer(canvas, *matrix_, alpha);

    if (HasMaskOnThisLayer()) {
      ApplyMasks(canvas, *matrix_);
    }

    if (HasMatteOnThisLayer()) {
      canvas.SaveLayer(rect_, *matte_paint_);

      ClearCanvas(canvas);
      matte_layer_->Draw(canvas, parent_matrix, alpha);
      canvas.Restore();
    }

    canvas.Restore();
  }

  if (outline_maks_and_mattes_ && outline_masks_and_mattes_paint_) {
    // stroke
    outline_masks_and_mattes_paint_->SetStyle(PaintStyle::kStroke);
    outline_masks_and_mattes_paint_->SetColor(Color(0xFFFC2803));
    outline_masks_and_mattes_paint_->SetStrokeWidth(4);
    canvas.DrawRect(rect_, *outline_masks_and_mattes_paint_);

    // fill
    outline_masks_and_mattes_paint_->SetStyle(PaintStyle::kFill);
    outline_masks_and_mattes_paint_->SetColor(Color(0x50EBEBEB));
    canvas.DrawRect(rect_, *outline_masks_and_mattes_paint_);
  }
}

void BaseLayer::ApplyMasks(Canvas& canvas, Matrix& matrix) {
  canvas.SaveLayer(rect_, *dst_in_paint_);

  auto& masks = mask_->GetMasks();
  for (auto i = 0; i < masks.size(); i++) {
    auto& mask = masks[i];
    auto& mask_animation = *mask_->GetMaskAnimations()[i];
    auto& opacity_animation = *mask_->GetOpacityAnimations()[i];
    switch (mask->mask_mode_) {
      case MaskMode::kNone:
        if (AreAllMasksNone()) {
          content_paint_->SetAlpha(255);
          canvas.DrawRect(rect_, *content_paint_);
        }
        break;
      case MaskMode::kAdd:
        if (mask->inverted_) {
          ApplyInvertedAddMask(canvas, matrix, mask_animation,
                               opacity_animation);
        } else {
          ApplyAddMask(canvas, matrix, mask_animation, opacity_animation);
        }
        break;
      case MaskMode::kSubtract:
        if (i == 0) {
          content_paint_->SetColor(Color(255, 0, 0, 0));
          content_paint_->SetAlpha(255);
          canvas.DrawRect(rect_, *content_paint_);
        }
        if (mask->inverted_) {
          ApplyInvertedSubtractMask(canvas, matrix, mask_animation,
                                    opacity_animation);
        } else {
          ApplySubtractMask(canvas, matrix, mask_animation, opacity_animation);
        }
        break;
      case MaskMode::kIntersect:
        if (mask->inverted_) {
          ApplyInvertedIntersectMask(canvas, matrix, mask_animation,
                                     opacity_animation);
        } else {
          ApplyIntersectMask(canvas, matrix, mask_animation, opacity_animation);
        }
        break;
    }
  }
  canvas.Restore();
}

bool BaseLayer::AreAllMasksNone() {
  if (mask_->GetMaskAnimations().empty()) {
    return false;
  }
  for (auto& mask : mask_->GetMasks()) {
    if (mask->mask_mode_ != MaskMode::kNone) {
      return false;
    }
  }
  return true;
}

void BaseLayer::GetBounds(RectF& out_bounds, Matrix& parent_matrix,
                          bool apply_parent) {
  rect_.Set(0, 0, 0, 0);
  BuildParentLayerListIfNeeded();
  bounds_matrix_->Set(parent_matrix);

  if (apply_parent) {
    if (!parent_layers_.empty()) {
      for (auto it = parent_layers_.rbegin(); it != parent_layers_.rend();
           it++) {
        bounds_matrix_->PreConcat((*it)->transform_->GetMatrix());
      }
    } else if (parent_layer_) {
      bounds_matrix_->PreConcat(parent_layer_->transform_->GetMatrix());
    }
  }

  bounds_matrix_->PreConcat(transform_->GetMatrix());
}

void BaseLayer::SetVisible(bool visible) {
  if (visible_ != visible) {
    visible_ = visible;
  }
}

void BaseLayer::SetProgress(float progress) {
  transform_->SetProgress(progress);

  if (mask_) {
    for (auto& animation : mask_->GetMaskAnimations()) {
      animation->SetProgress(progress);
    }
  }

  if (in_out_animation_) {
    in_out_animation_->SetProgress(progress);
  }

  if (matte_layer_) {
    matte_layer_->SetProgress(progress);
  }

  for (auto& animation : animations_) {
    animation->SetProgress(progress);
  }
}

void BaseLayer::BuildParentLayerListIfNeeded() {
  if (parent_layer_ == nullptr) {
    return;
  }

  if (!parent_layers_.empty()) {
    return;
  }

  auto layer = parent_layer_;
  while (layer) {
    parent_layers_.push_back(layer);
    layer = layer->parent_layer_;
  }
}

BlurEffectModel* BaseLayer::GetBlurEffect() {
  auto effect = layer_model_.GetBlurEffect();
  if (effect) {
    return effect;
  }
  if (composition_layer_) {
    return composition_layer_->GetBlurEffect();
  }
  return nullptr;
}

DropShadowEffectModel* BaseLayer::GetDropEffect() {
  auto* effect = layer_model_.GetDropEffect();
  if (effect) {
    return effect;
  }
  if (composition_layer_) {
    return composition_layer_->GetDropEffect();
  }
  return nullptr;
}

void BaseLayer::IntersectBoundsWithMatte(RectF& rect, Matrix& matrix) {
  if (!HasMatteOnThisLayer()) {
    return;
  }

  if (layer_model_.GetMatteType() == MatteType::kAlphaInverted) {
    return;
  }

  matte_bounds_rect_.Set(0, 0, 0, 0);
  matte_layer_->GetRenderBounds(matte_bounds_rect_, matrix, true);
  bool intersect = rect.Intersect(matte_bounds_rect_);
  if (!intersect) {
    rect.Set(0, 0, 0, 0);
  }
}

void BaseLayer::IntersectBoundsWithMask(RectF& rect, Matrix& matrix) {
  mask_bounds_rect_.Set(0, 0, 0, 0);
  if (!HasMaskOnThisLayer()) {
    return;
  }
  auto& masks = mask_->GetMasks();
  for (auto i = 0; i < masks.size(); i++) {
    auto& mask = masks[i];
    auto& mask_animation = mask_->GetMaskAnimations()[i];
    auto& mask_path = mask_animation->GetValue();
    if (mask_path.IsEmpty()) {
      continue;
    }

    path_->Set(mask_path);
    path_->Transform(matrix);

    switch (mask->mask_mode_) {
      case MaskMode::kNone:
        return;
      case MaskMode::kSubtract:
        return;
      case MaskMode::kIntersect:
      case MaskMode::kAdd:
        if (mask->inverted_) {
          return;
        }
      default:
        path_->ComputeBounds(temp_mask_bounds_rect_, false);
        if (i == 0) {
          mask_bounds_rect_.Set(temp_mask_bounds_rect_);
        } else {
          mask_bounds_rect_.Set(std::min(mask_bounds_rect_.GetLeft(),
                                         temp_mask_bounds_rect_.GetLeft()),
                                std::min(mask_bounds_rect_.GetTop(),
                                         temp_mask_bounds_rect_.GetTop()),
                                std::max(mask_bounds_rect_.GetRight(),
                                         temp_mask_bounds_rect_.GetRight()),
                                std::max(mask_bounds_rect_.GetBottom(),
                                         temp_mask_bounds_rect_.GetBottom()));
        }
    }
  }

  bool intersects = rect.Intersect(mask_bounds_rect_);
  if (!intersects) {
    rect.Set(0, 0, 0, 0);
  }
}

void BaseLayer::ClearCanvas(Canvas& canvas) {
  canvas.DrawRect(rect_.GetLeft() - 1, rect_.GetTop() - 1, rect_.GetRight() + 1,
                  rect_.GetBottom() + 1, *clear_paint_);
}

void BaseLayer::ApplyInvertedAddMask(
    Canvas& canvas, Matrix& matrix, ShapeKeyframeAnimation& mask_animation,
    IntegerKeyframeAnimation& opacity_animation) {
  BaseLayer::ApplyInvertedMask(canvas, matrix, mask_animation,
                               opacity_animation, *content_paint_,
                               *content_paint_);
}

void BaseLayer::ApplyAddMask(Canvas& canvas, Matrix& matrix,
                             ShapeKeyframeAnimation& mask_animation,
                             IntegerKeyframeAnimation& opacity_animation) {
  auto& mask_path = mask_animation.GetValue();
  path_->Set(mask_path);
  path_->Transform(matrix);
  content_paint_->SetAlpha(opacity_animation.GetValue().Get() * 2.55);
  canvas.DrawPath(*path_, *content_paint_);
}

void BaseLayer::ApplyInvertedSubtractMask(
    Canvas& canvas, Matrix& matrix, ShapeKeyframeAnimation& mask_animation,
    IntegerKeyframeAnimation& opacity_animation) {
  BaseLayer::ApplyInvertedMask(canvas, matrix, mask_animation,
                               opacity_animation, *dst_out_paint_,
                               *dst_out_paint_);
}

void BaseLayer::ApplySubtractMask(Canvas& canvas, Matrix& matrix,
                                  ShapeKeyframeAnimation& mask_animation,
                                  IntegerKeyframeAnimation& opacity_animation) {
  auto& mask_path = mask_animation.GetValue();
  path_->Set(mask_path);
  path_->Transform(matrix);
  canvas.DrawPath(*path_, *dst_out_paint_);
}

void BaseLayer::ApplyInvertedIntersectMask(
    Canvas& canvas, Matrix& matrix, ShapeKeyframeAnimation& mask_animation,
    IntegerKeyframeAnimation& opacity_animation) {
  BaseLayer::ApplyInvertedMask(canvas, matrix, mask_animation,
                               opacity_animation, *dst_in_paint_,
                               *dst_out_paint_);
}

void BaseLayer::ApplyIntersectMask(
    Canvas& canvas, Matrix& matrix, ShapeKeyframeAnimation& mask_animation,
    IntegerKeyframeAnimation& opacity_animation) {
  canvas.SaveLayer(rect_, *dst_in_paint_);
  auto& mask_path = mask_animation.GetValue();
  path_->Set(mask_path);
  path_->Transform(matrix);
  content_paint_->SetAlpha(opacity_animation.GetValue().Get() * 2.55);
  canvas.DrawPath(*path_, *content_paint_);
  canvas.Restore();
}

void BaseLayer::ApplyInvertedMask(Canvas& canvas, Matrix& matrix,
                                  ShapeKeyframeAnimation& mask_animation,
                                  IntegerKeyframeAnimation& opacity_animation,
                                  Paint& save_paint, Paint& alpha_paint) {
  canvas.SaveLayer(rect_, save_paint);
  canvas.DrawRect(rect_, *content_paint_);
  alpha_paint.SetAlpha(opacity_animation.GetValue().Get() * 2.55);
  auto& mask_path = mask_animation.GetValue();
  path_->Set(mask_path);
  path_->Transform(matrix);
  canvas.DrawPath(*path_, *dst_out_paint_);
  canvas.Restore();
}

MaskFilter* BaseLayer::GetBlurMaskFilter(float radius) {
  if (blur_mask_filter_radius_ == radius) {
    return blur_mask_filter_.get();
  }
  blur_mask_filter_ = MaskFilter::MakeBlur(radius / 2.f);
  blur_mask_filter_radius_ = radius;
  return blur_mask_filter_.get();
}

void BaseLayer::ResolveKeyPath(const AnimaXKeyPath& path, int32_t depth,
                               ResolvedKeyPathElements& match_elements,
                               const AnimaXKeyPath& current_partial_path) {
  // Handle matte layer if present
  if (matte_layer_) {
    auto result = KeyPathResolveUtil::ResolveElement(
        *matte_layer_, path, depth, match_elements, current_partial_path);
    if (result.should_propagate_to_child_) {
      matte_layer_->ResolveChildKeyPath(
          path, result.child_depth_, match_elements, result.updated_key_path_);
    }
  }

  // Handle current layer
  auto result = KeyPathResolveUtil::ResolveElement(
      *this, path, depth, match_elements, current_partial_path);
  if (result.should_propagate_to_child_) {
    ResolveChildKeyPath(path, result.child_depth_, match_elements,
                        result.updated_key_path_);
  }
}

void BaseLayer::ResolveChildKeyPath(const AnimaXKeyPath& path, int32_t depth,
                                    ResolvedKeyPathElements& match_elements,
                                    const AnimaXKeyPath& current_partial_path) {
}

bool BaseLayer::IsHidden() const {
  return animated_visibility_ ? !*animated_visibility_
                              : layer_model_.IsHidden();
}

bool BaseLayer::CanAnimateLayerProperty(LayerPropertyType property) const {
  if (!transform_) {
    return false;
  }
  switch (property) {
    case LayerPropertyType::kVisibility:
    case LayerPropertyType::kTransformOpacity:
      return true;
    case LayerPropertyType::kTransformRotation:
      // Creating a 2D rotation would mask existing axis rotations even after
      // the property override is cleared.
      return !layer_model_.GetEnable3D() && !transform_->auto_orient_ &&
             (transform_->rotation_ ||
              !(transform_->x_rotation_ || transform_->y_rotation_ ||
                transform_->z_rotation_ || transform_->orientation_));
    case LayerPropertyType::kTransformRotationX:
    case LayerPropertyType::kTransformRotationY:
    case LayerPropertyType::kTransformRotationZ:
      return layer_model_.GetEnable3D() && !transform_->auto_orient_ &&
             !transform_->rotation_;
    default:
      return false;
  }
}

void BaseLayer::ApplyLayerAnimationValue(LayerPropertyType property,
                                         double value) {
  if (!CanAnimateLayerProperty(property)) {
    return;
  }
  if (property == LayerPropertyType::kVisibility) {
    animated_visibility_ = value != 0.0;
    return;
  }
  if (property == LayerPropertyType::kTransformOpacity) {
    // Preserve the implicit opacity when the animation override is cleared.
    if (!transform_->GetOpacity()) {
      transform_->opacity_ =
          AnimationFactory::Make<IntegerKeyframeAnimation, Integer>(
              kDefaultLayerOpacity);
      AddAnimation(transform_->GetOpacity());
    }
    transform_->SetLayerAnimationValue(property,
                                       static_cast<float>(std::lround(value)));
    return;
  }
  if (transform_->GetAnimationForProperty(property)) {
    transform_->SetLayerAnimationValue(property, static_cast<float>(value));
  }
}

std::optional<double> BaseLayer::GetLayerAnimationValue(
    LayerPropertyType property) {
  if (!transform_) {
    return std::nullopt;
  }
  if (property == LayerPropertyType::kVisibility) {
    return animated_visibility_.has_value()
               ? std::optional<double>(*animated_visibility_)
               : std::nullopt;
  }

  return transform_->GetLayerAnimationValue(property);
}

void BaseLayer::RestoreLayerAnimationValue(LayerPropertyType property,
                                           std::optional<double> value) {
  if (!transform_) {
    return;
  }
  if (value) {
    ApplyLayerAnimationValue(property, *value);
  } else if (property == LayerPropertyType::kVisibility) {
    animated_visibility_.reset();
  } else {
    transform_->SetLayerAnimationValue(property, std::nullopt);
  }
}

PropertyUpdateResult BaseLayer::UpdateLayerProperty(
    PropertyUpdateContext& context) {
  if (context.GetLayerType() == LayerPropertyType::kVisibility) {
    animated_visibility_.reset();
    layer_model_.SetHidden(!context.GetValue().GetBooleanValue());
    return PropertyUpdateResult::kSuccess;
  }

  auto result = Content::UpdateLayerProperty(context);
  if (result == PropertyUpdateResult::kSuccess && transform_) {
    transform_->SetLayerAnimationValue(context.GetLayerType(), std::nullopt);
  }
  return result;
}

PropertyUpdateResult BaseLayer::AddLayerPropertyCallback(
    PropertyUpdateContext& context, bool& installed) {
  // Creating a 2D rotation while clearing a callback would mask 3D rotation.
  if (context.GetLayerType() == LayerPropertyType::kTransformRotation &&
      !context.HasValueCallback() && transform_ && !transform_->rotation_) {
    installed = false;
    return PropertyUpdateResult::kSuccess;
  }
  auto result = Content::AddLayerPropertyCallback(context, installed);
  if (installed && transform_) {
    transform_->SetLayerAnimationValue(context.GetLayerType(), std::nullopt);
  }
  return result;
}

KeyframeAnimation* BaseLayer::GetAnimationForProperty(LayerPropertyType type) {
  if (transform_) {
    auto* animation = transform_->GetAnimationForProperty(type);
    if (animation) {
      return animation;
    }
  }
  return Content::GetAnimationForProperty(type);
}

void BaseLayer::HitTest(float x, float y,
                        std::unordered_set<std::string>& hit_layers,
                        const Matrix* canvas_projection) {
  if (!visible_ || IsHidden()) {
    return;
  }

  if (canvas_projection) {
    Matrix projected_parent(canvas_projection->GetMatrix());
    projected_parent.PreConcat(*parent_matrix_);
    GetBounds(rect_, projected_parent, false);
  } else {
    GetBounds(rect_, *parent_matrix_, false);
  }

  if (rect_.Contains(x, y)) {
    hit_layers.insert(layer_model_.GetName());
  }
}

BaseLayer* BaseLayer::FindByName(const std::string& layer_name) {
  return layer_model_.GetName() == layer_name ? this : nullptr;
}

void BaseLayer::GetBoundsInSpace(LayerBoundsSpace bounds_space,
                                 RectF& out_bounds) {
  if (bounds_space == LayerBoundsSpace::kRoot) {
    GetBounds(out_bounds, *parent_matrix_, false);
    return;
  }

  // LayerBoundsSpace::kParent
  static Matrix kIdentityMatrix;
  GetBounds(out_bounds, kIdentityMatrix, false);
}

LayerPosition BaseLayer::GetPositionInParent() {
  if (auto* animation = transform_->GetPosition()) {
    const auto& position = animation->GetValue();
    return {position.GetX(), position.GetY(), position.GetZ()};
  }
  // Identity positions can be omitted when parsing the transform.
  return {};
}

void InOutAnimationListener::OnValueChanged() {
  auto in_out_value = layer_.in_out_animation_->GetValue().Get();
  layer_.SetVisible(in_out_value == 1.0);
}

}  // namespace animax
}  // namespace lynx
