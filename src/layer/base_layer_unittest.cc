// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
// cspell:ignore maks

#include "src/layer/base_layer.h"

#include <cmath>
#include <cstring>
#include <memory>
#include <optional>

#include "gtest/gtest.h"
#include "skity/graphic/bitmap.hpp"
#include "skity/render/canvas.hpp"
#include "src/animation/interpolator/interpolator.h"
#include "src/layer/alpha_video_layer.h"
#include "src/layer/camera_layer.h"
#include "src/layer/composition_layer.h"
#include "src/layer/text_helper.h"
#include "src/model/animatable/animatable_transform_model.h"
#include "src/model/keyframe/keyframe_model.h"
#include "src/parser/animatable/animatable_transform_parser.h"
#include "src/parser/composition_parser.h"
#include "src/parser/layer_parser.h"
#include "src/render/camera.h"
#include "src/render/canvas.h"

namespace lynx {
namespace animax {
namespace {

class TestSkityCanvas : public skity::Canvas {
 public:
  TestSkityCanvas() : skity::Canvas(skity::kMaxCullRect) {}

 protected:
  void OnClipPath(const skity::Path&, skity::Canvas::ClipOp) override {}
  void OnDrawPath(const skity::Path&, const skity::Paint&) override {}
  void OnSaveLayer(const skity::Rect&, const skity::Paint&) override {}
  void OnDrawBlob(const skity::TextBlob*, float, float,
                  const skity::Paint&) override {}
  void OnDrawImageRect(std::shared_ptr<skity::Image>, const skity::Rect&,
                       const skity::Rect&, const skity::SamplingOptions&,
                       const skity::Paint*) override {}
  void OnDrawGlyphs(uint32_t, const skity::GlyphID[], const float[],
                    const float[], const skity::Font&,
                    const skity::Paint&) override {}
  void OnDrawPaint(const skity::Paint&) override {}
  void OnSave() override {}
  void OnRestore() override {}
  void OnRestoreToCount(int) override {}
  void OnFlush() override {}
  uint32_t OnGetWidth() const override { return 0; }
  uint32_t OnGetHeight() const override { return 0; }
};

class TestBaseLayer : public BaseLayer {
 public:
  TestBaseLayer(LayerModel& layer_model, CompositionModel& composition,
                RectF bounds)
      : BaseLayer(layer_model, composition), bounds_(bounds) {
    outline_maks_and_mattes_ = false;
  }

  void GetBounds(RectF& out_bounds, Matrix&, bool) override {
    out_bounds.Set(bounds_);
  }

  void DrawLayer(Canvas&, Matrix&, int32_t) override { draw_count_++; }

  int32_t GetDrawCount() const { return draw_count_; }
  bool HasYRotation() { return transform_->GetYRotation() != nullptr; }

 private:
  RectF bounds_;
  int32_t draw_count_ = 0;
};

std::unique_ptr<LayerModel> MakeTestLayerModel(
    CompositionModel& composition,
    std::unique_ptr<AnimatableTransformModel> transform =
        std::make_unique<AnimatableTransformModel>()) {
  auto layer_model = LayerModel::Make(composition);
  layer_model->Init("test", LayerType::kSolid, 1, -1, "", 0, 0,
                    std::make_unique<Color>(), 1.f, 0.f, 0.f, 0.f, nullptr,
                    nullptr, false, std::move(transform),
                    static_cast<int32_t>(MatteType::kNone), -1, false, nullptr,
                    nullptr, nullptr, true, nullptr, BlendModeType::kMultiply);
  return layer_model;
}

TEST(BaseLayerTest, FindsExactNameAndReturnsIdentityPosition) {
  CompositionModel composition(1.f);
  auto layer_model = MakeTestLayerModel(composition);
  TestBaseLayer layer(*layer_model, composition, RectF());
  layer.Init();

  EXPECT_EQ(layer.FindByName("missing"), nullptr);
  auto* match = layer.FindByName("test");
  ASSERT_EQ(match, &layer);
  const auto position = match->GetPositionInParent();
  EXPECT_FLOAT_EQ(position.x, 0.f);
  EXPECT_FLOAT_EQ(position.y, 0.f);
  EXPECT_FLOAT_EQ(position.z, 0.f);
}

TEST(BaseLayerTest, PositionQueryPreservesNativeUnitsAndIgnoresTransforms) {
  CompositionModel composition(2.f);
  rapidjson::Document json;
  json.Parse(R"({
    "a": {"k": [10, 20, 0]},
    "p": {"k": [100, 200, 30]},
    "s": {"k": [200, 150, 100]},
    "r": {"k": 45}
  })");
  auto layer_model = MakeTestLayerModel(
      composition, AnimatableTransformParser::Parse(json, composition));
  TestBaseLayer parent(*layer_model, composition, RectF());
  parent.Init();
  TestBaseLayer layer(*layer_model, composition, RectF());
  layer.Init();
  layer.SetParentLayer(&parent);

  const auto position = layer.GetPositionInParent();
  EXPECT_FLOAT_EQ(position.x, 200.f);
  EXPECT_FLOAT_EQ(position.y, 400.f);
  EXPECT_FLOAT_EQ(position.z, 60.f);
}

TEST(BaseLayerTest, PositionQueryUsesCurrentProgressWithoutDrawing) {
  CompositionModel composition(1.f);
  composition.Init(std::make_unique<RectF>(0.f, 0.f, 200.f, 100.f), 0.f, 100.f,
                   30.f, false);
  auto position_value = std::make_unique<AnimatablePointValue>();
  position_value->GetKeyframes().push_back(std::make_unique<KeyframeModel>(
      composition, ValueFactory::Make<PointF>(10.f, 20.f),
      ValueFactory::Make<PointF>(30.f, 60.f),
      std::make_unique<LinearInterpolator>(), 0.f, 100.f));
  auto transform = std::make_unique<AnimatableTransformModel>(
      nullptr, std::move(position_value), nullptr, nullptr, nullptr, nullptr,
      nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr);
  auto layer_model = MakeTestLayerModel(composition, std::move(transform));
  TestBaseLayer layer(*layer_model, composition, RectF());
  layer.Init();
  layer.SetProgress(0.5f);

  const auto position = layer.GetPositionInParent();
  EXPECT_FLOAT_EQ(position.x, 20.f);
  EXPECT_FLOAT_EQ(position.y, 40.f);
  EXPECT_FLOAT_EQ(position.z, 0.f);

  // Later animation evaluation must not change the returned snapshot.
  layer.SetProgress(1.f);
  EXPECT_FLOAT_EQ(layer.GetPositionInParent().x, 30.f);
  EXPECT_FLOAT_EQ(position.x, 20.f);
  EXPECT_FLOAT_EQ(position.y, 40.f);
}

TEST(BaseLayerTest, MatteUsesRenderBoundsInNestedCompositions) {
  class TestText : public TextContent {
   public:
    void Draw(Canvas&, int32_t) override { ready_ = true; }
    bool GetRect(RectF& rect) override {
      if (!ready_) {
        return false;
      }
      rect.Set(10, 14, 90, 40);
      return true;
    }
    bool GetRenderBounds(RectF& rect) override {
      if (!GetRect(rect)) {
        return false;
      }
      rect.Union(10, 10, 90, 40);
      return true;
    }

   private:
    bool ready_ = false;
  };
  class TestHelper : public TextHelper {
   public:
    std::unique_ptr<TextContent> CreateTextContent(
        const TextContentDataSource&) override {
      return std::make_unique<TestText>();
    }
  } helper;
  constexpr char json[] = R"({
    "v":"5.6.10","fr":30,"ip":0,"op":30,"w":100,"h":50,
    "assets":[{"id":"title","layers":[
      {"ind":1,"ty":5,"nm":"label","ip":0,"op":30,"ks":{"p":{"k":[0,2]}},
       "t":{"d":{"k":[{"s":{"t":"A","f":"Test","s":12,"lh":14},"t":0}]}}}
    ]}],
    "layers":[
      {"ind":1,"ty":0,"nm":"group","refId":"title","w":100,"h":50,
       "ip":0,"op":30,"ks":{}},
      {"ind":2,"ty":1,"nm":"shine","sw":100,"sh":50,"sc":"#ffffff",
       "ip":0,"op":30,"ks":{}}
    ]
  })";
  auto model = CompositionParser::Parse(json, std::strlen(json), 1.f, true);
  ASSERT_NE(model, nullptr);
  auto root_model = LayerParser::Parse(*model);
  CompositionLayer root(*root_model, *model);
  root.SetLayerModels(model->GetLayers());
  auto* previous = &TextHelper::Impl();
  TextHelper::RegisterImpl(&helper);
  root.Init();
  TextHelper::RegisterImpl(previous);
  auto* shine = root.FindByName("shine");
  ASSERT_NE(shine, nullptr);
  Matrix matrix;
  auto* group = root.FindByName("group");
  ASSERT_NE(group, nullptr);
  auto* label = root.FindByName("label");
  ASSERT_NE(label, nullptr);
  for (auto* matte : {label, group}) {
    shine->SetMattedLayer(matte);
    RectF bounds(20, -4, 60, 56);
    shine->IntersectBoundsWithMatte(bounds, matrix);
    EXPECT_FLOAT_EQ(bounds.GetTop(), 0.f);
    EXPECT_FLOAT_EQ(bounds.GetBottom(), 50.f);
    EXPECT_FLOAT_EQ(bounds.GetWidth(), 40.f);
  }

  TestSkityCanvas skity_canvas;
  Canvas canvas(&skity_canvas, 100, 50, nullptr);
  label->DrawLayer(canvas, matrix, 255);
  for (auto* matte : {label, group}) {
    RectF layout;
    matte->GetBounds(layout, matrix, true);
    EXPECT_FLOAT_EQ(layout.GetTop(), 16.f);
    shine->SetMattedLayer(matte);
    RectF bounds(20, 0, 60, 50);
    shine->IntersectBoundsWithMatte(bounds, matrix);
    EXPECT_FLOAT_EQ(bounds.GetTop(), 12.f);
    EXPECT_FLOAT_EQ(bounds.GetBottom(), 42.f);
    EXPECT_FLOAT_EQ(bounds.GetWidth(), 40.f);
  }

  auto solid_model = MakeTestLayerModel(*model);
  TestBaseLayer solid(*solid_model, *model, RectF(10, 14, 90, 40));
  shine->SetMattedLayer(&solid);
  RectF bounds(20, 0, 60, 50);
  shine->IntersectBoundsWithMatte(bounds, matrix);
  EXPECT_FLOAT_EQ(bounds.GetTop(), 14.f);
}

TEST(BaseLayerTest, CanvasBoundsUseInverseOfProjectedZ0Plane) {
  CompositionModel composition(1.f);
  composition.Init(std::make_unique<RectF>(0.f, 0.f, 200.f, 100.f), 0.f, 100.f,
                   30.f, true);
  auto layer_model = MakeTestLayerModel(composition);
  TestBaseLayer layer(*layer_model, composition,
                      RectF(150.f, 10.f, 180.f, 50.f));
  layer.Init();

  TestSkityCanvas skity_canvas;
  Canvas canvas(&skity_canvas, 100, 100, nullptr);
  Matrix canvas_matrix;
  canvas_matrix.PreRotateXYZ(0.f, 60.f, 0.f);
  canvas.Concat(canvas_matrix);

  Matrix parent_matrix;
  layer.Draw(canvas, parent_matrix, 255);

  // A 60-degree Y rotation projects the z=0 plane to half its width. The
  // screen-space canvas therefore covers local x=[0, 200], so this layer must
  // not be clipped. A full 4x4 inverse maps z=0 screen points to x=[0, 50]
  // instead and incorrectly drops the layer.
  EXPECT_EQ(layer.GetDrawCount(), 1);
}

TEST(BaseLayerTest, SingularProjectedPlaneDoesNotCullLayer) {
  CompositionModel composition(1.f);
  composition.Init(std::make_unique<RectF>(0.f, 0.f, 200.f, 100.f), 0.f, 100.f,
                   30.f, true);
  auto layer_model = MakeTestLayerModel(composition);
  TestBaseLayer layer(*layer_model, composition,
                      RectF(150.f, 10.f, 180.f, 50.f));
  layer.Init();

  TestSkityCanvas skity_canvas;
  Canvas canvas(&skity_canvas, 100, 100, nullptr);
  skity::Matrix edge_on_matrix(0.f, 0.f, 1.f, 0.f,   // First column.
                               0.f, 1.f, 0.f, 0.f,   // Second column.
                               -1.f, 0.f, 0.f, 0.f,  // Third column.
                               0.f, 0.f, 0.f, 1.f);  // Fourth column.
  Matrix canvas_matrix(edge_on_matrix);
  canvas.Concat(canvas_matrix);

  Matrix parent_matrix;
  layer.Draw(canvas, parent_matrix, 255);

  EXPECT_EQ(layer.GetDrawCount(), 1);
}

TEST(BaseLayerTest, CanvasBoundsCullOutsideProjectedZ0Plane) {
  CompositionModel composition(1.f);
  composition.Init(std::make_unique<RectF>(0.f, 0.f, 300.f, 100.f), 0.f, 100.f,
                   30.f, true);
  auto layer_model = MakeTestLayerModel(composition);
  TestBaseLayer layer(*layer_model, composition,
                      RectF(250.f, 10.f, 280.f, 50.f));
  layer.Init();

  TestSkityCanvas skity_canvas;
  Canvas canvas(&skity_canvas, 100, 100, nullptr);
  Matrix canvas_matrix;
  canvas_matrix.PreRotateXYZ(0.f, 60.f, 0.f);
  canvas.Concat(canvas_matrix);

  Matrix parent_matrix;
  layer.Draw(canvas, parent_matrix, 255);

  EXPECT_EQ(layer.GetDrawCount(), 0);
}

TEST(BaseLayerTest, IdentityCanvasBoundsStillCullOutsideLayer) {
  CompositionModel composition(1.f);
  composition.Init(std::make_unique<RectF>(0.f, 0.f, 200.f, 100.f), 0.f, 100.f,
                   30.f, false);
  auto layer_model = MakeTestLayerModel(composition);
  TestBaseLayer layer(*layer_model, composition,
                      RectF(150.f, 10.f, 180.f, 50.f));
  layer.Init();

  TestSkityCanvas skity_canvas;
  Canvas canvas(&skity_canvas, 100, 100, nullptr);
  Matrix parent_matrix;
  layer.Draw(canvas, parent_matrix, 255);

  EXPECT_EQ(layer.GetDrawCount(), 0);
}

TEST(BaseLayerTest, LayerOverridesValidateTargetsAndReadWithoutCreating) {
  CompositionModel composition(1.f);
  auto layer_model = MakeTestLayerModel(composition);
  TestBaseLayer layer(*layer_model, composition, RectF());
  using Type = LayerPropertyType;

  EXPECT_FALSE(layer.CanAnimateLayerProperty(Type::kTransformOpacity));
  layer.ApplyLayerAnimationValue(Type::kTransformOpacity, 50);
  EXPECT_EQ(layer.GetLayerAnimationValue(Type::kTransformOpacity),
            std::nullopt);
  layer.RestoreLayerAnimationValue(Type::kTransformRotationY, std::nullopt);

  layer.Init();
  layer.ApplyLayerAnimationValue(Type::kTransformScale, 50);
  EXPECT_EQ(layer.GetLayerAnimationValue(Type::kTransformScale), std::nullopt);
  layer.RestoreLayerAnimationValue(Type::kTransformScale, std::nullopt);
  ASSERT_FALSE(layer.HasYRotation());
  EXPECT_EQ(layer.GetLayerAnimationValue(Type::kTransformRotationY),
            std::nullopt);
  EXPECT_FALSE(layer.HasYRotation());
  layer.RestoreLayerAnimationValue(Type::kTransformRotationY, std::nullopt);
  EXPECT_FALSE(layer.HasYRotation());
}

TEST(BaseLayerTest, ScreenPrecompIncludesProjectedVideoHaloOnlyWhenDrawing) {
  constexpr char json[] = R"({
    "v":"5.7.4","fr":30,"ip":0,"op":60,"w":64,"h":64,
    "videos":[{"id":"a","p":"a.mp4","w":16,"h":16,
               "playback":"independent","blurSpace":"composition"}],
    "assets":[{"id":"group","layers":[
      {"ind":1,"ty":1009,"nm":"video","refId":"a","ip":0,"op":60,"bm":0,
       "ks":{"p":{"k":[66,8,0]}},"ef":[{"ty":29,"ef":[{"ty":0,"v":{"k":8}}]}]}
    ]}],
    "layers":[{"ind":2,"ty":0,"nm":"card","refId":"group","bm":2,
               "w":96,"h":64,"ip":0,"op":60,"ks":{}}]
  })";
  auto model = CompositionParser::Parse(json, sizeof(json) - 1, 1.f, true);
  ASSERT_TRUE(model);
  auto root_model = LayerParser::Parse(*model);
  CompositionLayer root(*root_model, *model);
  root.SetLayerModels(model->GetLayers());
  root.Init();
  root.SetProgress(0.f);
  auto* card = root.FindByName("card");
  ASSERT_TRUE(card);
  Matrix matrix;
  RectF layout, draw;
  card->GetBounds(layout, matrix, false);
  card->GetDrawBounds(draw, matrix, false, 1.f);
  EXPECT_FLOAT_EQ(66.f, layout.GetLeft());
  EXPECT_FLOAT_EQ(61.f, draw.GetLeft());
  EXPECT_FALSE(layout.Intersect(0, 0, 64, 64));
  EXPECT_TRUE(draw.Intersect(0, 0, 64, 64));
  auto* video = static_cast<AlphaVideoLayer*>(root.FindByName("video"));
  ASSERT_TRUE(video);
  skity::Bitmap bitmap(64, 64);
  auto surface = skity::Canvas::MakeSoftwareCanvas(&bitmap);
  Canvas canvas(surface.get(), 64, 64, nullptr);
  root.Draw(canvas, matrix, 255);
  EXPECT_TRUE(video->VisitedInFrame());
}

TEST(BaseLayerTest, RootHitTestFollowsProjectedCard) {
  constexpr char json[] = R"({
    "v":"5.6.10","fr":60,"ip":0,"op":60,"w":64,"h":64,
    "assets":[{"id":"card","layers":[
      {"ind":1,"ty":1,"nm":"button","sw":16,"sh":16,"sc":"#ff0000",
       "ip":0,"op":60,"st":0,"ks":{"p":{"k":[12,0,0]}}}
    ]}],
    "layers":[{"ind":2,"ty":0,"nm":"card","refId":"card","ddd":1,
               "w":64,"h":64,"ip":0,"op":60,"st":0,"ks":{"ry":{"k":0}}}]
  })";
  auto model = CompositionParser::Parse(json, std::strlen(json), 1.f, true);
  ASSERT_NE(model, nullptr);
  auto root_model = LayerParser::Parse(*model);
  CompositionLayer root(*root_model, *model);
  root.SetLayerModels(model->GetLayers());
  root.Init();
  ResolvedKeyPathElements matches;
  root.ResolveKeyPath(AnimaXKeyPath({"card"}), 0, matches, AnimaXKeyPath());
  ASSERT_EQ(matches.size(), 1u);
  auto* card = matches.front().second->AsBaseLayer();
  ASSERT_NE(card, nullptr);
  card->ApplyLayerAnimationValue(LayerPropertyType::kTransformRotationY, 60);

  skity::Bitmap bitmap(64, 64);
  auto skity_canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap);
  Canvas canvas(skity_canvas.get(), 64, 64, nullptr);
  Matrix matrix;
  root.Draw(canvas, matrix, 255);
  const auto hits_button = [&root](float x) {
    std::unordered_set<std::string> hits;
    root.HitTest(x, 8.f, hits);
    return hits.count("button") == 1;
  };
  ASSERT_GT(ColorGetA(bitmap.GetPixel(8, 8)), 0u);
  ASSERT_EQ(ColorGetA(bitmap.GetPixel(24, 8)), 0u);
  EXPECT_TRUE(hits_button(8.f));
  EXPECT_FALSE(hits_button(24.f));
}

TEST(BaseLayerTest, CameraRotationUsesAndRestoresOverride) {
  constexpr char json[] = R"({
    "v":"5.6.10","fr":60,"ip":0,"op":60,"w":64,"h":64,
    "layers":[{"ind":1,"ty":13,"nm":"camera","ddd":1,"ip":0,"op":60,
      "ks":{"p":{"k":[32,32,160]},"a":{"k":[32,32,0]},"ry":{"k":10}},
      "pe":{"k":160}}]
  })";
  auto model = CompositionParser::Parse(json, std::strlen(json), 1.f, true);
  ASSERT_NE(model, nullptr);
  auto* camera_model = model->FindLayer(1, "");
  ASSERT_NE(camera_model, nullptr);
  CameraLayer layer(*camera_model, *model);
  layer.Init();

  const auto project_x = [&layer]() {
    Camera camera(64.f, 64.f, false);
    EXPECT_TRUE(layer.ConfigCamera(&camera));
    float point[] = {48.f, 24.f};
    camera.GetMatrix()->MapPoints(point, 1);
    return point[0];
  };

  const auto property = LayerPropertyType::kTransformRotationY;
  ASSERT_TRUE(layer.CanAnimateLayerProperty(property));
  const float authored_x = project_x();
  layer.ApplyLayerAnimationValue(property, 35);
  EXPECT_GT(std::abs(project_x() - authored_x), 0.1f);
  layer.RestoreLayerAnimationValue(property, std::nullopt);
  EXPECT_FLOAT_EQ(project_x(), authored_x);
}

TEST(BaseLayerTest, SolidOpacityOverrideIsOnlyAppliedOnce) {
  constexpr char json[] = R"({
    "v":"5.6.10","fr":60,"ip":0,"op":60,"w":64,"h":64,
    "layers":[
      {"ind":1,"ty":1,"nm":"legacy","sw":16,"sh":16,"sc":"#ffffff",
       "ip":0,"op":60,"st":0,"ks":{"o":{"k":50}}},
      {"ind":2,"ty":1,"nm":"animated","sw":16,"sh":16,"sc":"#ffffff",
       "ip":0,"op":60,"st":0,"ks":{"p":{"k":[24,0,0]}}}
    ]
  })";
  auto model = CompositionParser::Parse(json, std::strlen(json), 1.f, true);
  ASSERT_NE(model, nullptr);
  auto root_model = LayerParser::Parse(*model);
  CompositionLayer root(*root_model, *model);
  root.SetLayerModels(model->GetLayers());
  root.Init();
  auto* animated = root.FindByName("animated");
  ASSERT_NE(animated, nullptr);
  animated->ApplyLayerAnimationValue(LayerPropertyType::kTransformOpacity, 50);

  skity::Bitmap bitmap(64, 64);
  auto skity_canvas = skity::Canvas::MakeSoftwareCanvas(&bitmap);
  Canvas canvas(skity_canvas.get(), 64, 64, nullptr);
  Matrix matrix;
  root.Draw(canvas, matrix, 255);
  EXPECT_NEAR(63, ColorGetA(bitmap.GetPixel(8, 8)), 1);
  EXPECT_NEAR(127, ColorGetA(bitmap.GetPixel(32, 8)), 1);
}

}  // namespace
}  // namespace animax
}  // namespace lynx
