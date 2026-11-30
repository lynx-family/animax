// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/player/animax_renderer.h"

#include <algorithm>
#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "base/include/lynx_actor.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "include/player/animax_player.h"
#include "include/player/animax_player_builder.h"
#include "include/player/animax_surface.h"
#include "include/player/vsync_monitor.h"
#include "include/property/property_update_request.h"
#include "skity/render/canvas.hpp"
#include "src/base/thread/task_runner.h"
#include "src/layer/composition_layer.h"
#include "src/layer/image_layer.h"
#include "src/model/composition_model.h"
#include "src/model/text/font_character_model.h"
#include "src/parser/composition_parser.h"
#include "src/player/animax_composition_loader.h"
#include "src/player/animax_main_controller.h"
#include "src/player/animax_playback_event_handler.h"
#include "src/player/animax_player_context.h"
#include "src/player/layer_query.h"
#include "src/render/canvas.h"
#include "src/render/gpu_context_test_utils.h"
#include "src/render/vk/context_vk.h"
#include "src/resource/composition_loader/composition_asset_loader.h"

using namespace lynx::animax;

class MockAnimaXValueCallback : public AnimaXValueCallback {
 public:
  std::unique_ptr<Value> GetValue(const Value* original_value,
                                  const AnimaXFrameInfo& frame_info) override {
    ++calls;
    return nullptr;
  }
  int calls = 0;
};

namespace {

// Observe the image that actually reaches Skity, without holding its texture
// alive across invalidation or depending on a desktop GPU.
class ImageDrawCanvas final : public skity::Canvas {
 public:
  int images = 0;
  std::weak_ptr<skity::Image> last_image;

 private:
  void OnDrawImageRect(std::shared_ptr<skity::Image> image, const skity::Rect&,
                       const skity::Rect&, const skity::SamplingOptions&,
                       const skity::Paint*) override {
    ++images;
    last_image = image;
  }
  void OnClipPath(const skity::Path&, ClipOp) override {}
  void OnDrawPath(const skity::Path&, const skity::Paint&) override {}
  void OnSaveLayer(const skity::Rect&, const skity::Paint&) override {}
  void OnDrawBlob(const skity::TextBlob*, float, float,
                  const skity::Paint&) override {}
  void OnDrawGlyphs(uint32_t, const skity::GlyphID[], const float[],
                    const float[], const skity::Font&,
                    const skity::Paint&) override {}
  void OnDrawPaint(const skity::Paint&) override {}
  void OnSave() override {}
  void OnRestore() override {}
  void OnRestoreToCount(int) override {}
  void OnFlush() override {}
  uint32_t OnGetWidth() const override { return 100; }
  uint32_t OnGetHeight() const override { return 100; }
};

std::unique_ptr<Bitmap> MakePictureBitmap() {
  static constexpr uint8_t pixel[] = {255, 64, 0, 255};
  return Bitmap::MakeRGBA(1, 1, pixel, nullptr, nullptr);
}

}  // namespace

class MockAnimaXSurface : public AnimaXSurface {
 public:
  MockAnimaXSurface(int32_t width, int32_t height, bool valid = true,
                    std::shared_ptr<UploadedImages> images =
                        std::make_shared<UploadedImages>())
      : AnimaXSurface(width, height),
        uploads(std::move(images)),
        valid_(valid),
        wrap_(&drawing, width, height, nullptr, nullptr, uploads.get()),
        canvas_(&wrap_) {}

  void Flush() override { ++flushes; }

  PresentResult PresentFrame() override {
    if (lose_next_present) {
      lose_next_present = false;
      LoseDevice();
      return PresentResult::kFailed;
    }
    if (presents_needing_recreation > 0) {
      --presents_needing_recreation;
      return PresentResult::kNeedRecreate;
    }
    Flush();
    return PresentResult::kSuccess;
  }

  lynx::animax::Canvas* Canvas() override {
    ++canvas_calls;
    return canvas_;
  }

  AnimaXBackend Type() const override { return type_; }

  bool Valid() const override { return valid_; }

  void SetCanvas(lynx::animax::Canvas* canvas) { canvas_ = canvas; }
  void SetValid(bool valid) { valid_ = valid; }
  void SetType(AnimaXBackend type) { type_ = type; }
  AnimaXBackend GetType() const { return type_; }
  void LoseDevice() {
    auto callback = *invalidation;
    callback();
  }
  std::unique_ptr<RenderEnvironmentSubscription> SubscribeRenderEnvironment(
      std::function<void()> callback) override {
    invalidation = std::make_shared<std::function<void()>>(
        [images = uploads, callback = std::move(callback)] {
          images->Invalidate();
          callback();
        });
    return std::make_unique<RenderEnvironmentSubscription>(
        [state = invalidation] { *state = [] {}; });
  }
  bool RecoverRenderEnvironment(bool retry_failed = false) override {
    ++prepare_calls;
    last_retry_failed = retry_failed;
    return prepare_succeeds && Valid();
  }
  int canvas_calls = 0;
  std::shared_ptr<UploadedImages> uploads;
  ImageDrawCanvas drawing;
  int flushes = 0;
  bool lose_next_present = false;
  int presents_needing_recreation = 0;
  int prepare_calls = 0;
  bool prepare_succeeds = true;
  bool last_retry_failed = false;
  std::shared_ptr<std::function<void()>> invalidation;

 private:
  bool valid_;
  lynx::animax::Canvas wrap_;
  lynx::animax::Canvas* canvas_;
  AnimaXBackend type_ = AnimaXBackend::kGL;
};

class AnimaXRendererTest : public ::testing::Test {
 protected:
  void SetUp() override {
    std::weak_ptr<AnimaXPlayer> weak_player;
    std::weak_ptr<lynx::shell::LynxActor<AnimaXMainController>> weak_controller;
    std::weak_ptr<AnimaXPlaybackEventHandler> weak_handler;

    renderer_ = std::make_unique<AnimaXRenderer>(weak_handler);
  }

  void TearDown() override {
    if (renderer_) {
      renderer_->Destroy();
      renderer_.reset();
    }
  }

  std::unique_ptr<AnimaXRenderer> renderer_;
};

TEST_F(AnimaXRendererTest, Constructor_WithNullWeakPointers_CreatesRenderer) {
  EXPECT_NE(renderer_, nullptr);
  EXPECT_EQ(renderer_->GetWidth(), 0.0);
  EXPECT_EQ(renderer_->GetHeight(), 0.0);
  EXPECT_EQ(renderer_->GetComposition(), nullptr);
  EXPECT_EQ(renderer_->GetCompositionLayer(), nullptr);
}

TEST_F(AnimaXRendererTest, GetWidth_InitiallyZero) {
  EXPECT_EQ(renderer_->GetWidth(), 0.0);
}

TEST_F(AnimaXRendererTest, GetHeight_InitiallyZero) {
  EXPECT_EQ(renderer_->GetHeight(), 0.0);
}

TEST_F(AnimaXRendererTest, GetComposition_InitiallyNull) {
  EXPECT_EQ(renderer_->GetComposition(), nullptr);
}

TEST_F(AnimaXRendererTest, GetCompositionLayer_InitiallyNull) {
  EXPECT_EQ(renderer_->GetCompositionLayer(), nullptr);
}

TEST_F(AnimaXRendererTest, CreateSurface_WithValidSurface_UpdatesDimensions) {
  SurfaceCreationFactory factory =
      lynx::base::MoveOnlyClosure<std::unique_ptr<AnimaXSurface>>(
          []() -> std::unique_ptr<AnimaXSurface> {
            return std::make_unique<MockAnimaXSurface>(800, 600, true);
          });

  renderer_->CreateSurface(std::move(factory));

  EXPECT_EQ(renderer_->GetWidth(), 800.0);
  EXPECT_EQ(renderer_->GetHeight(), 600.0);
}

TEST_F(AnimaXRendererTest, CreateSurface_WithInvalidSurface_HandlesGracefully) {
  SurfaceCreationFactory factory =
      lynx::base::MoveOnlyClosure<std::unique_ptr<AnimaXSurface>>(
          []() -> std::unique_ptr<AnimaXSurface> {
            return std::make_unique<MockAnimaXSurface>(800, 600, false);
          });

  renderer_->CreateSurface(std::move(factory));

  EXPECT_EQ(renderer_->GetWidth(), 0.0);
  EXPECT_EQ(renderer_->GetHeight(), 0.0);
}

TEST_F(AnimaXRendererTest, CreateSurface_WithNullFactory_HandlesGracefully) {
  SurfaceCreationFactory factory =
      lynx::base::MoveOnlyClosure<std::unique_ptr<AnimaXSurface>>(
          []() -> std::unique_ptr<AnimaXSurface> { return nullptr; });

  renderer_->CreateSurface(std::move(factory));

  EXPECT_EQ(renderer_->GetWidth(), 0.0);
  EXPECT_EQ(renderer_->GetHeight(), 0.0);
}

TEST_F(AnimaXRendererTest, UpdateSurface_WithValidSurface_UpdatesDimensions) {
  SurfaceUpdateFactory factory =
      lynx::base::MoveOnlyClosure<std::unique_ptr<AnimaXSurface>,
                                  std::unique_ptr<AnimaXSurface>>(
          [](std::unique_ptr<AnimaXSurface> old_surface)
              -> std::unique_ptr<AnimaXSurface> {
            return std::make_unique<MockAnimaXSurface>(1024, 768, true);
          });

  renderer_->UpdateSurface(std::move(factory));

  EXPECT_EQ(renderer_->GetWidth(), 1024.0);
  EXPECT_EQ(renderer_->GetHeight(), 768.0);
}

TEST_F(AnimaXRendererTest, UpdateSurface_WithNullFactory_HandlesGracefully) {
  SurfaceUpdateFactory factory =
      lynx::base::MoveOnlyClosure<std::unique_ptr<AnimaXSurface>,
                                  std::unique_ptr<AnimaXSurface>>(
          [](std::unique_ptr<AnimaXSurface> old_surface)
              -> std::unique_ptr<AnimaXSurface> { return nullptr; });

  renderer_->UpdateSurface(std::move(factory));
}

TEST_F(AnimaXRendererTest,
       UpdateComposition_WithValidModel_UpdatesComposition) {
  auto model = std::make_shared<CompositionModel>(1.0f);
  auto bounds = std::make_unique<RectF>(0, 0, 100, 100);
  model->Init(std::move(bounds), 0.0f, 30.0f, 30.0f, false);

  renderer_->UpdateComposition(0, model);

  EXPECT_EQ(renderer_->GetComposition(), model);
}

TEST_F(AnimaXRendererTest, QueryLayerHandlesUnrecognizedEnums) {
  renderer_->CreateSurface(
      [] { return std::make_unique<MockAnimaXSurface>(100, 100); });
  auto model = std::make_shared<CompositionModel>(1.f);
  model->Init(std::make_unique<RectF>(0.f, 0.f, 100.f, 100.f), 0.f, 30.f, 30.f,
              false);
  renderer_->UpdateComposition(0, model);

  constexpr char kLayerName[] = "__container";
  EXPECT_TRUE(renderer_
                  ->QueryLayer(kLayerName, LayerQueryType::kBounds,
                               LayerBoundsSpace::kParent)
                  .success);
  EXPECT_TRUE(renderer_
                  ->QueryLayer(kLayerName, LayerQueryType::kBounds,
                               LayerBoundsSpace::kRoot)
                  .success);
  EXPECT_TRUE(renderer_
                  ->QueryLayer(kLayerName, LayerQueryType::kPosition,
                               LayerBoundsSpace::kParent)
                  .success);
  EXPECT_FALSE(renderer_
                   ->QueryLayer(kLayerName, static_cast<LayerQueryType>(99),
                                LayerBoundsSpace::kParent)
                   .success);
  // Unrecognized bounds spaces use the default parent coordinate space.
  EXPECT_TRUE(renderer_
                  ->QueryLayer(kLayerName, LayerQueryType::kBounds,
                               static_cast<LayerBoundsSpace>(2))
                  .success);
}

TEST_F(AnimaXRendererTest, UpdateComposition_WithNullModel_HandlesGracefully) {
  renderer_->UpdateComposition(0, nullptr);

  EXPECT_EQ(renderer_->GetComposition(), nullptr);
}

TEST_F(AnimaXRendererTest,
       IsCompositionAssetsLoaded_WithValidComposition_ReturnsCorrectStatus) {
  auto model = std::make_shared<CompositionModel>(1.0f);
  auto bounds = std::make_unique<RectF>(0, 0, 100, 100);
  model->Init(std::move(bounds), 0.0f, 30.0f, 30.0f, false);
  model->SetAssetsLoaded(true);

  renderer_->UpdateComposition(0, model);

  EXPECT_TRUE(renderer_->IsCompositionAssetsLoaded());
}

TEST_F(AnimaXRendererTest,
       IsCompositionAssetsLoaded_WithoutComposition_ReturnsFalse) {
  EXPECT_FALSE(renderer_->IsCompositionAssetsLoaded());
}

TEST_F(AnimaXRendererTest,
       Render_WithValidSurfaceAndComposition_RendersSuccessfully) {
  SurfaceCreationFactory factory =
      lynx::base::MoveOnlyClosure<std::unique_ptr<AnimaXSurface>>(
          []() -> std::unique_ptr<AnimaXSurface> {
            auto surface = std::make_unique<MockAnimaXSurface>(800, 600, true);
            surface->SetCanvas(nullptr);
            return surface;
          });

  renderer_->CreateSurface(std::move(factory));

  auto model = std::make_shared<CompositionModel>(1.0f);
  auto bounds = std::make_unique<RectF>(0, 0, 100, 100);
  model->Init(std::move(bounds), 0.0f, 30.0f, 30.0f, false);
  renderer_->UpdateComposition(0, model);
}

TEST_F(AnimaXRendererTest,
       Render_WithoutSurfaceAndComposition_HandlesGracefully) {
  renderer_->Render(0.0);
  renderer_->Render(0.5);
  renderer_->Render(1.0);
}

TEST_F(AnimaXRendererTest, Render_WithInvalidPlatformSurface_SkipsRendering) {
  SurfaceCreationFactory factory =
      lynx::base::MoveOnlyClosure<std::unique_ptr<AnimaXSurface>>(
          []() -> std::unique_ptr<AnimaXSurface> {
            return std::make_unique<MockAnimaXSurface>(800, 600, true);
          });

  renderer_->CreateSurface(std::move(factory));
  renderer_->MarkPlatformSurfaceAsInvalid(true);

  renderer_->Render(0.5);
}

TEST_F(AnimaXRendererTest, SetObjectFit_WithAllValidValues_DoesNotCrash) {
  renderer_->SetObjectFit(ObjectFit::kCenter);
  renderer_->SetObjectFit(ObjectFit::kContain);
  renderer_->SetObjectFit(ObjectFit::kCover);
  renderer_->SetObjectFit(ObjectFit::kFill);
  renderer_->SetObjectFit(ObjectFit::kScaleDown);
}

TEST_F(AnimaXRendererTest, SetObjectPosition_WithAllValidValues_DoesNotCrash) {
  renderer_->SetObjectPosition(ObjectPosition::kCenter);
  renderer_->SetObjectPosition(ObjectPosition::kLeft);
  renderer_->SetObjectPosition(ObjectPosition::kRight);
  renderer_->SetObjectPosition(ObjectPosition::kTop);
  renderer_->SetObjectPosition(ObjectPosition::kBottom);
  renderer_->SetObjectPosition(ObjectPosition::kTopLeft);
  renderer_->SetObjectPosition(ObjectPosition::kTopRight);
  renderer_->SetObjectPosition(ObjectPosition::kBottomLeft);
  renderer_->SetObjectPosition(ObjectPosition::kBottomRight);
}

TEST_F(AnimaXRendererTest, OnTap_WithoutSurface_HandlesGracefully) {
  renderer_->OnTap(0.0f, 0.0f);
  renderer_->OnTap(100.0f, 150.0f);
  renderer_->OnTap(-10.0f, -20.0f);
}

TEST_F(AnimaXRendererTest, Reload_WithValidComposition_HandlesGracefully) {
  auto model = std::make_shared<CompositionModel>(1.0f);
  auto bounds = std::make_unique<RectF>(0, 0, 100, 100);
  model->Init(std::move(bounds), 0.0f, 30.0f, 30.0f, false);
  renderer_->UpdateComposition(0, model);

  renderer_->Reload();
}

TEST_F(AnimaXRendererTest, Reload_WithValidSurface_HandlesGracefully) {
  SurfaceCreationFactory factory =
      lynx::base::MoveOnlyClosure<std::unique_ptr<AnimaXSurface>>(
          []() -> std::unique_ptr<AnimaXSurface> {
            return std::make_unique<MockAnimaXSurface>(800, 600, true);
          });

  renderer_->CreateSurface(std::move(factory));
  renderer_->Reload();
}

TEST_F(AnimaXRendererTest, Reload_DoesNotCrash) { renderer_->Reload(); }

TEST_F(AnimaXRendererTest, Destroy_DoesNotCrash) { renderer_->Destroy(); }

TEST_F(AnimaXRendererTest,
       MarkPlatformSurfaceAsInvalid_WithValidFlags_DoesNotCrash) {
  renderer_->MarkPlatformSurfaceAsInvalid(true);
  renderer_->MarkPlatformSurfaceAsInvalid(false);
}

TEST_F(AnimaXRendererTest,
       GetKeysForKeyPath_WithNullKeyPath_HandlesGracefully) {
  auto key_path = std::make_unique<AnimaXKeyPath>();

  renderer_->GetKeysForKeyPath(
      std::move(key_path), [](const std::vector<AnimaXKeyPath>& key_paths) {});
}

TEST_F(AnimaXRendererTest,
       UpdateLayerProperty_WithNullRequest_HandlesGracefully) {
  auto key_path =
      std::make_unique<AnimaXKeyPath>(std::vector<std::string>{"test"});
  auto value = std::make_unique<AnimaXValueParam>(1.0);
  auto callback = [](const PropertyUpdateResponse& response) {};

  auto request =
      LayerStaticRequest::Make(LayerPropertyType::kOpacity, std::move(key_path),
                               std::move(value), std::move(callback));

  renderer_->UpdateLayerProperty(std::move(request));
}

TEST_F(AnimaXRendererTest,
       SetResourceProperty_WithNullRequest_HandlesGracefully) {
  std::string resource_id = "test_resource";
  auto value = std::make_unique<AnimaXValueParam>(std::string("test_value"));
  auto callback = [](const PropertyUpdateResponse& response) {};

  auto request = ResourceUpdateRequest::Make(
      ResourcePropertyType::kImageFileName, resource_id, std::move(value),
      std::move(callback));

  renderer_->SetResourceProperty(std::move(request));
}

TEST_F(AnimaXRendererTest,
       AddLayerPropertyCallback_WithNullRequest_HandlesGracefully) {
  auto key_path =
      std::make_unique<AnimaXKeyPath>(std::vector<std::string>{"test"});
  auto value_callback = std::make_shared<MockAnimaXValueCallback>();
  auto callback = [](const PropertyUpdateResponse& response) {};

  auto request = LayerCallbackRequest::Make(
      LayerPropertyType::kOpacity, std::move(key_path),
      std::move(value_callback), std::move(callback));

  renderer_->AddLayerPropertyCallback(std::move(request));
}

TEST_F(AnimaXRendererTest, MultipleDestroyCalls_HandlesGracefully) {
  renderer_->Destroy();
  renderer_->Destroy();
  renderer_->Destroy();
}

TEST_F(AnimaXRendererTest, RenderWithNegativeProgress_HandlesGracefully) {
  renderer_->Render(-0.5);
  renderer_->Render(-1.0);
}

TEST_F(AnimaXRendererTest, RenderWithProgressGreaterThanOne_HandlesGracefully) {
  renderer_->Render(1.5);
  renderer_->Render(2.0);
}

TEST_F(AnimaXRendererTest, CreateSurface_WithSoftwareBackend_ClearsVideos) {
  SurfaceCreationFactory factory =
      lynx::base::MoveOnlyClosure<std::unique_ptr<AnimaXSurface>>(
          []() -> std::unique_ptr<AnimaXSurface> {
            auto surface = std::make_unique<MockAnimaXSurface>(800, 600, true);
            surface->SetType(AnimaXBackend::kSoftware);
            return surface;
          });

  renderer_->CreateSurface(std::move(factory));

  auto model = std::make_shared<CompositionModel>(1.0f);
  auto bounds = std::make_unique<RectF>(0, 0, 100, 100);
  model->Init(std::move(bounds), 0.0f, 30.0f, 30.0f, false);

  renderer_->UpdateComposition(0, model);
}

TEST_F(AnimaXRendererTest, Constructor_WithRealPlayer_CreatesRenderer) {
  auto player = AnimaXPlayerBuilder().SetScale(1.0f).Build();
  ASSERT_NE(player, nullptr);

  std::weak_ptr<AnimaXPlayer> weak_player = player;
  std::weak_ptr<lynx::shell::LynxActor<AnimaXMainController>> weak_controller;
  std::weak_ptr<AnimaXPlaybackEventHandler> weak_handler;

  auto renderer_with_player = std::make_unique<AnimaXRenderer>(weak_handler);

  EXPECT_NE(renderer_with_player, nullptr);
  EXPECT_EQ(renderer_with_player->GetWidth(), 0.0);
  EXPECT_EQ(renderer_with_player->GetHeight(), 0.0);

  renderer_with_player->Destroy();
  player->Destroy();
}

TEST_F(AnimaXRendererTest, Constructor_WithRealObjects_CreatesRenderer) {
  auto player = AnimaXPlayerBuilder().SetScale(1.0f).Build();
  ASSERT_NE(player, nullptr);

  auto handler = std::make_shared<AnimaXPlaybackEventHandler>();
  std::weak_ptr<AnimaXPlayer> weak_player = player;
  std::weak_ptr<AnimaXPlaybackEventHandler> weak_handler = handler;
  std::weak_ptr<lynx::shell::LynxActor<AnimaXMainController>> weak_controller;

  auto renderer_with_real_objects =
      std::make_unique<AnimaXRenderer>(weak_handler);

  EXPECT_NE(renderer_with_real_objects, nullptr);

  SurfaceCreationFactory factory =
      lynx::base::MoveOnlyClosure<std::unique_ptr<AnimaXSurface>>(
          []() -> std::unique_ptr<AnimaXSurface> {
            return std::make_unique<MockAnimaXSurface>(800, 600, true);
          });

  renderer_with_real_objects->CreateSurface(std::move(factory));

  auto model = std::make_shared<CompositionModel>(1.0f);
  auto bounds = std::make_unique<RectF>(0, 0, 100, 100);
  model->Init(std::move(bounds), 0.0f, 30.0f, 30.0f, false);
  renderer_with_real_objects->UpdateComposition(0, model);

  renderer_with_real_objects->Destroy();
  player->Destroy();
}

TEST_F(AnimaXRendererTest, UpdateSurface_WithExistingSurface_UpdatesCorrectly) {
  SurfaceCreationFactory creation_factory =
      lynx::base::MoveOnlyClosure<std::unique_ptr<AnimaXSurface>>(
          []() -> std::unique_ptr<AnimaXSurface> {
            return std::make_unique<MockAnimaXSurface>(400, 300, true);
          });

  renderer_->CreateSurface(std::move(creation_factory));
  EXPECT_EQ(renderer_->GetWidth(), 400.0);
  EXPECT_EQ(renderer_->GetHeight(), 300.0);

  SurfaceUpdateFactory update_factory =
      lynx::base::MoveOnlyClosure<std::unique_ptr<AnimaXSurface>,
                                  std::unique_ptr<AnimaXSurface>>(
          [](std::unique_ptr<AnimaXSurface> old_surface)
              -> std::unique_ptr<AnimaXSurface> {
            return std::make_unique<MockAnimaXSurface>(800, 600, true);
          });

  renderer_->UpdateSurface(std::move(update_factory));
  EXPECT_EQ(renderer_->GetWidth(), 800.0);
  EXPECT_EQ(renderer_->GetHeight(), 600.0);
}

namespace {

class MockRecoveryResourceLoader : public ResourceLoader {
 public:
  MOCK_METHOD(void, Load, (ResourceRequest, CallbackType), (override));
};

struct RendererRecoveryState {
  std::shared_ptr<CompositionModel> model;
  std::shared_ptr<ImageAsset> original;
  MockAnimaXSurface* surface = nullptr;
  BaseLayer* picture = nullptr;
  std::shared_ptr<MockAnimaXValueCallback> callback =
      std::make_shared<MockAnimaXValueCallback>();
};

class ManualVSync final : public VSyncMonitor {
 public:
  void AsyncRequestVSync(Callback callback) override {
    if (!next_) next_ = std::move(callback);
  }
  void Tick(int64_t ns) {
    ASSERT_TRUE(next_);
    auto callback = std::move(next_);
    callback(ns);
  }

 private:
  Callback next_;
};

class AnimaXRendererRecoveryTest : public ::testing::Test {
 protected:
  static auto CreateLoaderActor(
      std::shared_ptr<ResourceLoader> resource_loader) {
    auto actor = AnimaXCompositionLoader::Create();
    actor->Act([resource_loader = std::move(resource_loader)](auto& loader) {
      loader->Init(resource_loader, nullptr);
    });
    return actor;
  }

  virtual std::unique_ptr<MockAnimaXSurface> MakeSurface() {
    return std::make_unique<MockAnimaXSurface>(100, 100);
  }
  void SetUp() override {
    gpu_holder_ = GetAnimaXGPUThreadHolder(false);
    renderer_ = std::make_shared<lynx::shell::LynxActor<AnimaXRenderer>>(
        std::make_unique<AnimaXRenderer>(
            std::weak_ptr<AnimaXPlaybackEventHandler>{}),
        gpu_holder_->Get());
    resource_loader_ =
        std::make_shared<::testing::StrictMock<MockRecoveryResourceLoader>>();
    loader_actor_ = CreateLoaderActor(resource_loader_);
    player_ = AnimaXPlayerBuilder().Build();
    controller_ =
        std::make_shared<lynx::shell::LynxActor<AnimaXMainController>>(
            std::make_unique<AnimaXMainController>(player_, clock_, handler_),
            GetAnimaXMainThread());
    context_ = std::make_shared<AnimaXPlayerContext>();
    context_->weak_renderer_actor = renderer_;
    context_->weak_loader_actor = loader_actor_;
    context_->weak_player = player_;
    context_->weak_main_controller = controller_;
    handler_->Init(context_);
    RunOnController([this](auto& controller) {
      controller.SetAutoplay(false);
      controller.AddEventListener(
          [this](auto, Event event, const EventParamMap& params) {
            events_.push_back(event);
            if (event == Event::kError) {
              errors_.push_back(params.at(EventKeys::kCode).int_val.value());
            }
          });
    });
    state_ = std::make_shared<RendererRecoveryState>();
    RunOnGPU([this, context = context_, state = state_](auto& renderer) {
      renderer.Init(context);
      auto surface = MakeSurface();
      state->surface = surface.get();
      surface->SetType(AnimaXBackend::kVulkan);
      renderer.CreateSurface([surface = std::move(surface)]() mutable {
        return std::move(surface);
      });
      static constexpr char kJSON[] = R"({
        "v":"5.6.10","fr":30,"ip":0,"op":61,"w":100,"h":100,
        "assets":[{"id":"image","w":1,"h":1,"u":"",
                   "p":"https://example.com/image.png"}],
        "layers":[{"ty":2,"ind":1,"nm":"picture","refId":"image","sr":1,
          "ks":{"o":{"a":1,"k":[
            {"t":0,"s":[0],"e":[100],"i":{"x":[1],"y":[1]},
             "o":{"x":[0],"y":[0]}},{"t":60,"s":[100]}]},
            "p":{"a":0,"k":[0,0]},"a":{"a":0,"k":[0,0]},
            "s":{"a":0,"k":[100,100]},"r":{"a":0,"k":0}},
          "ip":0,"op":61,"st":0}]
      })";
      state->model = CompositionParser::Parse(kJSON, sizeof(kJSON) - 1, 1.f);
      ASSERT_NE(state->model, nullptr);
      state->original = state->model->GetImages().at("image");
      state->original->SetReloadUri(
          UriInfo{.scheme = UriInfo::Scheme::kHttp,
                  .content_type = UriInfo::ContentType::kImage,
                  .uri = "https://example.com/image.png"});
      state->original->SetBitmap(MakePictureBitmap());
      renderer.UpdateComposition(0, state->model);
      state->picture = renderer.GetCompositionLayer()->FindByName("picture");
      ASSERT_NE(state->picture, nullptr);
      auto* opacity = state->picture->GetAnimationForProperty(
          LayerPropertyType::kTransformOpacity);
      ASSERT_NE(opacity, nullptr);
      opacity->SetValueCallback(state->callback);
      renderer.Render(.4);
      EXPECT_FLOAT_EQ(opacity->GetProgress(), .4f);
      ASSERT_TRUE(state->original->HasRenderImage());
      EXPECT_EQ(state->surface->drawing.images, 1);
      EXPECT_EQ(state->surface->flushes, 1);
      EXPECT_GT(state->callback->calls, 0);
    });
    SetControllerProgress(.4, 24.4);
  }

  void TearDown() override {
    RunOnGPU([](auto& renderer) { renderer.Destroy(); });
    renderer_.reset();
    context_.reset();
    controller_.reset();
    player_->Destroy();
    player_.reset();
  }

  template <typename Action>
  void RunOnGPU(Action action) {
    auto done = std::make_shared<std::promise<void>>();
    auto future = done->get_future();
    renderer_->ActAsync(
        [action = std::move(action), done](auto& renderer) mutable {
          action(*renderer);
          done->set_value();
        });
    ASSERT_EQ(future.wait_for(std::chrono::seconds(2)),
              std::future_status::ready);
  }

  std::future<ResourceLoader::CallbackType> ExpectReload(
      std::string uri = "https://example.com/image.png",
      MockRecoveryResourceLoader* loader = nullptr) {
    auto request =
        std::make_shared<std::promise<ResourceLoader::CallbackType>>();
    auto future = request->get_future();
    auto matches_uri = ::testing::Truly([uri](const ResourceRequest& resource) {
      auto actual = resource.uri_info.uri;
      // Resolved file paths use the host separator on Windows.
      std::replace(actual.begin(), actual.end(), '\\', '/');
      return actual == uri;
    });
    EXPECT_CALL(*(loader ? loader : resource_loader_.get()),
                Load(matches_uri, ::testing::_))
        .WillOnce([request](ResourceRequest resource, auto callback) {
          EXPECT_EQ(resource.type, ResourceRequestType::kLoadBitmap);
          request->set_value(std::move(callback));
        });
    return future;
  }

  void CompleteReload(ResourceLoader::CallbackType callback,
                      bool success = true, bool has_bitmap = true) {
    auto done = std::make_shared<std::promise<void>>();
    auto future = done->get_future();
    GetAnimaXResourceThread()->PostTask([callback = std::move(callback),
                                         success, has_bitmap, done]() mutable {
      if (success) {
        callback(
            ResourceResponse{.payload = MakeBitmapResourcePayload(
                                 has_bitmap ? MakePictureBitmap() : nullptr)},
            {});
      } else {
        callback({}, LoaderError{kUserDefined, "reload failed"});
      }
      done->set_value();
    });
    ASSERT_EQ(future.wait_for(std::chrono::seconds(2)),
              std::future_status::ready);
    // Drain each hop in the completion -> GPU -> controller -> GPU sequence.
    RunOnGPU([](auto&) {});
    RunOnController([](auto&) {});
    RunOnGPU([](auto&) {});
  }

  void SetControllerProgress(double progress, double frame) {
    RunOnController([progress, frame](auto& controller) {
      controller.OnProgress(progress, frame);
    });
  }

  template <typename Action>
  void RunOnController(Action action) {
    auto done = std::make_shared<std::promise<void>>();
    auto future = done->get_future();
    controller_->ActAsync(
        [action = std::move(action), done](auto& controller) mutable {
          action(*controller);
          done->set_value();
        });
    ASSERT_EQ(future.wait_for(std::chrono::seconds(2)),
              std::future_status::ready);
  }

  void LoseDevice() {
    SetControllerProgress(.7, 42.7);
    RunOnGPU([state = state_](auto& renderer) {
      const int calls = state->surface->canvas_calls;
      state->surface->LoseDevice();
      EXPECT_FALSE(state->original->HasRenderImage());
      renderer.Render(.7);
      EXPECT_EQ(state->surface->canvas_calls, calls);
    });
  }

  std::shared_ptr<GPUThreadHolder> gpu_holder_;
  std::shared_ptr<lynx::shell::LynxActor<AnimaXRenderer>> renderer_;
  std::shared_ptr<AnimaXPlayer> player_;
  std::shared_ptr<lynx::shell::LynxActor<AnimaXMainController>> controller_;
  std::shared_ptr<lynx::shell::LynxActor<AnimaXCompositionLoader>>
      loader_actor_;
  std::shared_ptr<MockRecoveryResourceLoader> resource_loader_;
  std::shared_ptr<AnimaXPlayerContext> context_;
  std::shared_ptr<RendererRecoveryState> state_;
  std::shared_ptr<ManualVSync> clock_ = std::make_shared<ManualVSync>();
  std::shared_ptr<AnimaXPlaybackEventHandler> handler_ =
      std::make_shared<AnimaXPlaybackEventHandler>();
  std::vector<Event> events_;
  std::vector<int32_t> errors_;
};

TEST_F(AnimaXRendererRecoveryTest,
       ReloadsImagesAndRerendersWithPreservedState) {
  auto request = ExpectReload();
  const auto callbacks_before = state_->callback->calls;
  const auto old_image = state_->surface->drawing.last_image;
  LoseDevice();
  ASSERT_EQ(request.wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  RunOnGPU([state = state_, old_image](auto& renderer) {
    EXPECT_TRUE(old_image.expired());
    EXPECT_EQ(state->model->GetImages().at("image"), state->original);
    EXPECT_EQ(renderer.GetCompositionLayer()->FindByName("picture"),
              state->picture);
    EXPECT_FLOAT_EQ(
        state->picture
            ->GetAnimationForProperty(LayerPropertyType::kTransformOpacity)
            ->GetProgress(),
        .4f);
    EXPECT_EQ(state->surface->prepare_calls, 1);
    EXPECT_EQ(state->surface->canvas_calls, 1);
  });
  CompleteReload(request.get());
  RunOnGPU([state = state_, callbacks_before](auto& renderer) {
    auto replacement = state->model->GetImages().at("image");
    EXPECT_EQ(replacement, state->original);
    EXPECT_TRUE(replacement->IsLoaded());
    EXPECT_EQ(renderer.GetCompositionLayer()->FindByName("picture"),
              state->picture);
    auto* opacity = state->picture->GetAnimationForProperty(
        LayerPropertyType::kTransformOpacity);
    EXPECT_EQ(opacity->GetValueCallback(), state->callback);
    EXPECT_FLOAT_EQ(opacity->GetProgress(), .7f);
    EXPECT_EQ(state->surface->canvas_calls, 2);
    EXPECT_EQ(state->surface->drawing.images, 2);
    EXPECT_EQ(state->surface->flushes, 2);
    EXPECT_GT(state->callback->calls, callbacks_before);
    EXPECT_EQ(state->surface->drawing.last_image.lock(),
              replacement->GetImage(nullptr)->GetImage());
    EXPECT_EQ(static_cast<ImageLayer*>(state->picture)->GetImage(nullptr),
              replacement->GetImage(nullptr));
  });
}

TEST_F(AnimaXRendererRecoveryTest,
       FailedReloadStopsInsteadOfRetryingEachFrame) {
  auto request = ExpectReload();
  LoseDevice();
  ASSERT_EQ(request.wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  CompleteReload(request.get(), false);
  RunOnGPU([state = state_](auto& renderer) {
    const auto calls = state->surface->canvas_calls;
    renderer.Render(.8);
    renderer.Render(.9);
    EXPECT_EQ(state->surface->canvas_calls, calls);
    EXPECT_EQ(state->model->GetImages().at("image"), state->original);
    EXPECT_FALSE(state->original->IsLoaded());
  });
}

TEST_F(AnimaXRendererRecoveryTest, FailedEnvironmentRebuildDoesNotLoadImages) {
  EXPECT_CALL(*resource_loader_, Load(::testing::_, ::testing::_)).Times(0);
  RunOnGPU(
      [state = state_](auto&) { state->surface->prepare_succeeds = false; });
  LoseDevice();
  RunOnGPU([state = state_](auto& renderer) {
    const auto prepares = state->surface->prepare_calls;
    renderer.Render(.8);
    renderer.Render(.9);
    EXPECT_EQ(state->surface->prepare_calls, prepares);
    EXPECT_FALSE(state->surface->last_retry_failed);
    EXPECT_EQ(state->surface->canvas_calls, 1);
    EXPECT_FALSE(state->original->IsLoaded());
  });
}

TEST_F(AnimaXRendererRecoveryTest,
       ReloadDoesNotOverwriteDynamicResourceUpdate) {
  auto request = ExpectReload();
  LoseDevice();
  ASSERT_EQ(request.wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  RunOnGPU([state = state_](auto& renderer) {
    renderer.SetResourceProperty(ResourceUpdateRequest::Make(
        ResourcePropertyType::kImageFileName, "image",
        std::make_unique<AnimaXValueParam>(
            std::string("https://example.com/changed.png")),
        [](const PropertyUpdateResponse&) {}));
  });
  CompleteReload(request.get());
  RunOnGPU([state = state_](auto&) {
    EXPECT_EQ(state->model->GetImages().at("image"), state->original);
    EXPECT_EQ(state->original->Model().file_name,
              "https://example.com/changed.png");
    EXPECT_FALSE(state->original->IsLoaded());
  });
}

TEST_F(AnimaXRendererRecoveryTest, StaleReloadCannotChangeNewComposition) {
  auto request = ExpectReload();
  LoseDevice();
  ASSERT_EQ(request.wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  auto replacement_model = std::make_shared<CompositionModel>(1.f);
  replacement_model->Init(std::make_unique<RectF>(0, 0, 100, 100), 0, 60, 30,
                          false);
  RunOnGPU([replacement_model](auto& renderer) {
    renderer.UpdateComposition(1, replacement_model);
  });
  CompleteReload(request.get());
  RunOnGPU([state = state_, replacement_model](auto& renderer) {
    EXPECT_EQ(renderer.GetComposition(), replacement_model);
    EXPECT_TRUE(replacement_model->GetImages().empty());
    EXPECT_EQ(state->model->GetImages().at("image"), state->original);
    EXPECT_FALSE(state->original->IsLoaded());
  });
}

TEST_F(AnimaXRendererRecoveryTest, SecondLossSupersedesPendingImageReload) {
  auto first = ExpectReload();
  LoseDevice();
  ASSERT_EQ(first.wait_for(std::chrono::seconds(2)), std::future_status::ready);
  auto second = ExpectReload();
  LoseDevice();
  ASSERT_EQ(second.wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  CompleteReload(first.get());
  RunOnGPU([state = state_](auto&) {
    EXPECT_EQ(state->model->GetImages().at("image"), state->original);
    EXPECT_EQ(state->surface->canvas_calls, 1);
  });
  CompleteReload(second.get());
  RunOnGPU([state = state_](auto&) {
    EXPECT_EQ(state->model->GetImages().at("image"), state->original);
    EXPECT_TRUE(state->model->GetImages().at("image")->IsLoaded());
    EXPECT_EQ(state->surface->canvas_calls, 2);
  });
}

TEST_F(AnimaXRendererRecoveryTest, DetachedRendererWaitsForSurfaceAttachment) {
  auto request = ExpectReload();
  RunOnGPU([state = state_](auto& renderer) {
    auto invalidation = state->surface->invalidation;
    renderer.UpdateSurface(
        [](std::unique_ptr<AnimaXSurface>) { return nullptr; });
    state->surface = nullptr;
    (*invalidation)();
    EXPECT_FALSE(state->original->HasRenderImage());
    EXPECT_TRUE(state->original->RequiresReload());
  });
  RunOnGPU([](auto&) {});
  EXPECT_EQ(request.wait_for(std::chrono::seconds(0)),
            std::future_status::timeout);
  RunOnGPU([state = state_](auto& renderer) {
    auto surface = std::make_unique<MockAnimaXSurface>(100, 100);
    state->surface = surface.get();
    surface->SetType(AnimaXBackend::kVulkan);
    renderer.CreateSurface([surface = std::move(surface)]() mutable {
      return std::move(surface);
    });
  });
  ASSERT_EQ(request.wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  CompleteReload(request.get());
  RunOnGPU([state = state_](auto& renderer) {
    EXPECT_TRUE(state->original->IsLoaded());
    EXPECT_EQ(state->model->GetImages().at("image"), state->original);
    EXPECT_EQ(renderer.GetCompositionLayer()->FindByName("picture"),
              state->picture);
    EXPECT_EQ(state->surface->canvas_calls, 1);
  });
}

TEST_F(AnimaXRendererRecoveryTest,
       ReadsLatestControllerProgressWithoutSeeking) {
  auto request = ExpectReload();
  LoseDevice();
  ASSERT_EQ(request.wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  RunOnController([](auto& controller) {
    controller.UpdateProperties(CompositionModelMeta{.start_frame = 20,
                                                     .end_frame = 80,
                                                     .duration = 2000,
                                                     .frame_rate = 30});
    controller.OnProgress(.25, 35.25);
    controller.Pause();
  });
  CompleteReload(request.get());
  RunOnGPU([state = state_](auto&) {
    EXPECT_FLOAT_EQ(
        state->picture
            ->GetAnimationForProperty(LayerPropertyType::kTransformOpacity)
            ->GetProgress(),
        .25f);
    EXPECT_EQ(state->surface->canvas_calls, 2);
  });
  RunOnController([](auto& controller) {
    EXPECT_DOUBLE_EQ(controller.GetCurrentFrame(), 35.25);
    EXPECT_DOUBLE_EQ(controller.GetProgress(), .25);
    EXPECT_FALSE(controller.IsAnimating());
  });
}

TEST_F(AnimaXRendererRecoveryTest, DestroySupersedesPendingReload) {
  auto request = ExpectReload();
  LoseDevice();
  ASSERT_EQ(request.wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  RunOnGPU([](auto& renderer) {
    renderer.MarkDestroyed();
    renderer.Destroy();
  });
  CompleteReload(request.get());
  RunOnGPU([state = state_](auto& renderer) {
    EXPECT_EQ(renderer.GetComposition(), nullptr);
    EXPECT_FALSE(state->original->IsLoaded());
  });
}

TEST_F(AnimaXRendererRecoveryTest, CompositionReplacementCanRetryEnvironment) {
  EXPECT_CALL(*resource_loader_, Load(::testing::_, ::testing::_)).Times(0);
  RunOnGPU(
      [state = state_](auto&) { state->surface->prepare_succeeds = false; });
  LoseDevice();
  RunOnGPU([state = state_](auto& renderer) {
    EXPECT_EQ(state->surface->prepare_calls, 1);
    EXPECT_FALSE(state->surface->last_retry_failed);
    state->surface->prepare_succeeds = true;
    auto model = std::make_shared<CompositionModel>(1.f);
    model->Init(std::make_unique<RectF>(0, 0, 100, 100), 0, 60, 30, false);
    renderer.UpdateComposition(1, std::move(model));
  });
  RunOnGPU([](auto&) {});
  RunOnController([](auto&) {});
  RunOnGPU([state = state_](auto&) {
    EXPECT_EQ(state->surface->prepare_calls, 2);
    EXPECT_TRUE(state->surface->last_retry_failed);
    EXPECT_EQ(state->surface->canvas_calls, 2);
  });
}

class AtomicImageReloadTest : public AnimaXRendererRecoveryTest,
                              public ::testing::WithParamInterface<int> {};

TEST_P(AtomicImageReloadTest, ARejectedImageDoesNotPublishItsSibling) {
  const std::string other_uri = "https://example.com/second.png";
  RunOnGPU([this, other_uri](auto&) {
    auto info = state_->original->Model();
    info.id = "second";
    info.file_name = other_uri;
    auto other = std::make_shared<ImageAsset>(info);
    auto uri = state_->original->ReloadUri();
    uri.uri = other_uri;
    other->SetReloadUri(uri);
    other->SetBitmap(MakePictureBitmap());
    ASSERT_NE(state_->surface->uploads->GetImage(other, nullptr), nullptr);
    state_->model->GetImages()[info.id] = other;
  });
  auto one = ExpectReload();
  auto two = ExpectReload(other_uri);
  LoseDevice();
  ASSERT_EQ(one.wait_for(std::chrono::seconds(2)), std::future_status::ready);
  ASSERT_EQ(two.wait_for(std::chrono::seconds(2)), std::future_status::ready);
  // Fail either ID so this also catches a one-pass validate-and-commit loop,
  // independently of the iteration order of the image map.
  if (GetParam() & 1) std::swap(one, two);
  CompleteReload(one.get());
  CompleteReload(two.get(), /*success=*/GetParam() >= 2, /*has_bitmap=*/false);
  RunOnGPU([this](auto& renderer) {
    for (const auto& entry : state_->model->GetImages()) {
      EXPECT_TRUE(entry.second->RequiresReload());
      EXPECT_FALSE(entry.second->IsLoaded());
    }
    renderer.Render(.8);
    EXPECT_EQ(state_->surface->flushes, 1);
  });
  EXPECT_THAT(errors_, ::testing::ElementsAre(
                           static_cast<int>(EventError::kResourceNotFound)));
}
INSTANTIATE_TEST_SUITE_P(ErrorOrEmptyBitmap, AtomicImageReloadTest,
                         ::testing::Values(0, 1, 2, 3));

TEST_F(AnimaXRendererRecoveryTest, BitmapOnlyUploadReportsMissingSource) {
  RunOnGPU([this](auto& renderer) {
    auto info = state_->original->Model();
    info.file_name.clear();
    state_->original->ResetModel(info);
    state_->original->SetBitmap(MakePictureBitmap());
    renderer.Render(.5);
    ASSERT_TRUE(state_->original->HasRenderImage());
    state_->surface->LoseDevice();
  });
  RunOnGPU([this](auto& renderer) {
    EXPECT_TRUE(state_->original->RequiresReload());
    renderer.Render(.6);
    EXPECT_EQ(state_->surface->flushes, 2);
  });
  RunOnController([this](auto&) {
    EXPECT_THAT(errors_, ::testing::ElementsAre(
                             static_cast<int>(EventError::kResourceNotFound)));
  });
}

struct RecoverySource {
  const char* name;
  const char* base;
  const char* filename;
  const char* resolved;
};

class ImageReloadSourceTest
    : public AnimaXRendererRecoveryTest,
      public ::testing::WithParamInterface<RecoverySource> {};

TEST_P(ImageReloadSourceTest, UsesSourceRecordedByTheFirstLoad) {
  auto source = GetParam();
  RunOnGPU([this, source](auto&) {
    auto info = state_->original->Model();
    info.dir_name = "images";
    info.file_name = source.filename;
    state_->original->ResetModel(info);
  });
  auto initial = ExpectReload(source.resolved);
  auto loaded = std::make_shared<std::promise<bool>>();
  auto result = loaded->get_future();
  GetAnimaXResourceThread()->PostTask([source, model = state_->model,
                                       loader = resource_loader_, loaded] {
    CompositionAssetLoader first_load(loader);
    first_load.Load(
        {.main_uri_info = {.base_uri = source.base,
                           .polyfill = {{"image", source.resolved}}},
         .model = model},
        [loaded](CompositionAssetResponse response, LoaderError error) {
          loaded->set_value(!error && response.asset_responses.size() == 1 &&
                            !response.asset_responses.front().error);
        });
  });
  ASSERT_EQ(initial.wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  CompleteReload(initial.get());
  ASSERT_EQ(result.wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  ASSERT_TRUE(result.get());
  RunOnGPU([this](auto& renderer) {
    renderer.Render(.5);
    ASSERT_TRUE(state_->original->HasRenderImage());
  });
  loader_actor_->Act([](auto& loader) {
    loader->SetImageFolder("https://example.com/new/");
    loader->SetSrcPolyfill({{"image", "https://example.com/new/override.png"}});
  });
  auto recovery = ExpectReload(source.resolved);
  LoseDevice();
  ASSERT_EQ(recovery.wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  CompleteReload(recovery.get());
  RunOnGPU([this](auto&) {
    EXPECT_EQ(state_->model->GetImages().at("image"), state_->original);
    EXPECT_EQ(state_->surface->drawing.images, 3);
    EXPECT_TRUE(state_->original->HasRenderImage());
  });
}

INSTANTIATE_TEST_SUITE_P(
    Sources, ImageReloadSourceTest,
    ::testing::Values(
        RecoverySource{"Relative", "https://example.com/old/", "sprite.png",
                       "https://example.com/old/images/sprite.png"},
        RecoverySource{"ExtractedZip", "file:///cache/extracted/animation/",
                       "sprite.png",
                       "file:///cache/extracted/animation/images/sprite.png"},
        RecoverySource{"Polyfill", "asset:///old/", "%s",
                       "asset:///mapped.png"},
        RecoverySource{"Base64Polyfill", "asset:///old/", "%s",
                       "data:image/png;base64,AAAA"},
        RecoverySource{"Base64", "asset:///old/", "data:image/png;base64,AAAA",
                       "data:image/png;base64,AAAA"}),
    [](const ::testing::TestParamInfo<RecoverySource>& info) {
      return info.param.name;
    });

TEST_F(AnimaXRendererRecoveryTest, ReattachedSurfaceRetriesFailedImageLoad) {
  auto failed = ExpectReload();
  LoseDevice();
  ASSERT_EQ(failed.wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  CompleteReload(failed.get(), false);
  auto retry = ExpectReload();
  RunOnGPU([this](auto& renderer) {
    renderer.CreateSurface([this] {
      auto surface = std::make_unique<MockAnimaXSurface>(100, 100);
      surface->SetType(AnimaXBackend::kVulkan);
      state_->surface = surface.get();
      return surface;
    });
  });
  ASSERT_EQ(retry.wait_for(std::chrono::seconds(2)), std::future_status::ready);
  CompleteReload(retry.get());
  RunOnGPU([this](auto&) {
    EXPECT_TRUE(state_->surface->last_retry_failed);
    EXPECT_EQ(state_->surface->drawing.images, 1);
    EXPECT_EQ(state_->surface->flushes, 1);
    EXPECT_FALSE(state_->original->RequiresReload());
  });
}

class RecoveryPresentTest : public AnimaXRendererRecoveryTest,
                            public ::testing::WithParamInterface<int> {};

TEST_P(RecoveryPresentTest, RedrawsPausedCompositionAfterFirstPresentLoss) {
  const int rejected_presents = GetParam();
  RunOnGPU([this](auto& renderer) {
    // New composition lifecycle: no successful first frame yet.
    renderer.UpdateComposition(1, state_->model);
  });
  RunOnController([this](auto& controller) {
    controller.Pause();
    controller.OnProgress(.5, 30.5);
    events_.clear();
  });

  auto request = ExpectReload();
  RunOnGPU([this, rejected_presents](auto& renderer) {
    state_->surface->lose_next_present = true;
    state_->surface->presents_needing_recreation = rejected_presents;
    renderer.Render(.5);
    EXPECT_EQ(state_->surface->flushes, 1);  // Only the previous composition.
  });
  ASSERT_EQ(request.wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  RunOnController([this](auto&) { EXPECT_TRUE(events_.empty()); });
  CompleteReload(request.get());

  const bool presented = rejected_presents < 2;
  RunOnGPU([this, rejected_presents, presented](auto& renderer) {
    EXPECT_EQ(state_->surface->drawing.images, rejected_presents == 0 ? 3 : 4);
    EXPECT_EQ(state_->surface->flushes, presented ? 2 : 1);
    EXPECT_EQ(state_->surface->prepare_calls, 1);
    auto* picture = renderer.GetCompositionLayer()->FindByName("picture");
    ASSERT_NE(picture, nullptr);
    EXPECT_FLOAT_EQ(
        picture->GetAnimationForProperty(LayerPropertyType::kTransformOpacity)
            ->GetProgress(),
        .5f);
  });
  RunOnController([this, presented](auto& controller) {
    if (presented) {
      EXPECT_THAT(events_, ::testing::ElementsAre(Event::kFirstFrame));
    } else {
      EXPECT_TRUE(events_.empty());
    }
    EXPECT_FALSE(controller.IsAnimating());
    EXPECT_DOUBLE_EQ(controller.GetCurrentFrame(), 30.5);
  });
}

INSTANTIATE_TEST_SUITE_P(WindowRecreation, RecoveryPresentTest,
                         ::testing::Values(0, 1, 2));

TEST_F(AnimaXRendererRecoveryTest, ReverseLoopAndCompletedFrameSurviveLoss) {
  constexpr char json[] = R"({"fr":30,"ip":20,"op":80,"w":100,"h":100,
    "layers":[{"ty":2,"ind":1,"nm":"picture","refId":"image","sr":1,
    "ks":{"o":{"a":1,"k":[{"t":20,"s":[50],"e":[100],"i":{"x":[1],"y":[1]},
    "o":{"x":[0],"y":[0]}},{"t":80,"s":[100]}]}},
    "ip":20,"op":80,"st":0}]})";
  auto model = CompositionParser::Parse(json, sizeof(json) - 1, 1.f);
  ASSERT_TRUE(model);
  ASSERT_EQ(model->GetStartFrame(), 20);
  RunOnGPU([this, model](auto& renderer) {
    model->GetImages()["image"] = state_->original;
    renderer.UpdateComposition(1, model);
    renderer.Render(.5);
  });
  RunOnController([this](auto& c) {
    events_.clear();
    c.SetLoopCount(2);
    c.SetAutoReverse(true);
    c.Play();
    clock_->Tick(1000000000);
    clock_->Tick(3800000000);  // Inside the visible reverse traversal.
    ASSERT_EQ(c.GetLoopIndex(), 1);
    const auto progress = c.GetProgress();
    clock_->Tick(3900000000);
    EXPECT_LT(c.GetProgress(), progress);
    EXPECT_EQ(std::count(events_.begin(), events_.end(), Event::kRepeat), 1);
  });
  for (const bool finished : {false, true}) {
    double progress = 0, frame = 0;
    std::vector<Event> before;
    RunOnController([&](auto& c) {
      if (finished) clock_->Tick(6000000000);
      EXPECT_EQ(c.IsAnimating(), !finished);
      EXPECT_EQ(std::count(events_.begin(), events_.end(), Event::kCompletion),
                finished ? 1 : 0);
      progress = c.GetProgress();
      frame = c.GetCurrentFrame();
      before = events_;
    });
    auto request = ExpectReload();
    int flushes = 0;
    RunOnGPU([&](auto&) {
      flushes = state_->surface->flushes;
      ASSERT_TRUE(state_->original->HasRenderImage());
      state_->surface->LoseDevice();
    });
    ASSERT_EQ(request.wait_for(std::chrono::seconds(2)),
              std::future_status::ready);
    CompleteReload(request.get());
    RunOnGPU([&](auto& renderer) {
      EXPECT_EQ(state_->surface->flushes, flushes + 1);
      auto* layer = renderer.GetCompositionLayer()->FindByName("picture");
      ASSERT_NE(layer, nullptr);
      auto* opacity =
          layer->GetAnimationForProperty(LayerPropertyType::kTransformOpacity);
      ASSERT_NE(opacity, nullptr);
      EXPECT_FLOAT_EQ(opacity->GetProgress(), static_cast<float>(progress));
    });
    RunOnController([&](auto& c) {
      EXPECT_EQ(c.IsAnimating(), !finished);
      EXPECT_EQ(c.GetLoopIndex(), 1);
      EXPECT_DOUBLE_EQ(c.GetProgress(), progress);
      EXPECT_DOUBLE_EQ(c.GetCurrentFrame(), frame);
      EXPECT_EQ(events_, before);
    });
  }
}

// Both windows use the production context cache, with no Android device
// dependency. The only simulated operations are context creation and present.
class SharedRecoverySurface : public MockAnimaXSurface {
 public:
  explicit SharedRecoverySurface(std::shared_ptr<ContextVk> cache)
      : MockAnimaXSurface(100, 100, true, {cache, &cache->Images()}),
        cache_(std::move(cache)) {
    SetType(AnimaXBackend::kVulkan);
    Bind(false);
  }
  bool RecoverRenderEnvironment(bool retry) override { return Bind(retry); }
  void Flush() override {
    MockAnimaXSurface::Flush();
    cache_->OnFramePresented(context_.get(), generation_);
  }
  std::unique_ptr<RenderEnvironmentSubscription> SubscribeRenderEnvironment(
      std::function<void()> callback) override {
    auto id = cache_->AddInvalidationCallback(context_.get(), generation_,
                                              std::move(callback));
    EXPECT_NE(id, 0u);
    return std::make_unique<RenderEnvironmentSubscription>(
        [cache = cache_, id] { cache->RemoveInvalidationCallback(id); });
  }

 private:
  bool Bind(bool retry) {
    context_ = cache_->GetGPUContext(retry);
    generation_ = cache_->Generation();
    if (!context_) return false;
    auto id = cache_->AddInvalidationCallback(
        context_.get(), generation_, [this] { context_.reset(); },
        ContextVk::InvalidationPhase::kWindow);
    window_ = std::make_unique<RenderEnvironmentSubscription>(
        [cache = cache_, id] { cache->RemoveInvalidationCallback(id); });
    return true;
  }
  std::shared_ptr<ContextVk> cache_;
  std::shared_ptr<skity::GPUContext> context_;
  uint64_t generation_ = 0;
  std::unique_ptr<RenderEnvironmentSubscription> window_;
};

class SharedRendererRecoveryTest : public AnimaXRendererRecoveryTest {
 protected:
  std::unique_ptr<MockAnimaXSurface> MakeSurface() override {
    return std::make_unique<SharedRecoverySurface>(cache_);
  }
  void SetUp() override {
    ASSERT_NO_FATAL_FAILURE(AnimaXRendererRecoveryTest::SetUp());
    peer_loader_actor_ = CreateLoaderActor(peer_loader_);
    peer_player_ = AnimaXPlayerBuilder().Build();
    peer_ = std::make_shared<lynx::shell::LynxActor<AnimaXRenderer>>(
        std::make_unique<AnimaXRenderer>(
            std::weak_ptr<AnimaXPlaybackEventHandler>{}),
        gpu_holder_->Get());
    peer_context_->weak_renderer_actor = peer_;
    peer_context_->weak_loader_actor = peer_loader_actor_;
    peer_context_->weak_player = peer_player_;
    peer_controller_ =
        std::make_shared<lynx::shell::LynxActor<AnimaXMainController>>(
            std::make_unique<AnimaXMainController>(
                peer_player_, std::make_shared<ManualVSync>(),
                std::weak_ptr<AnimaXPlaybackEventHandler>{}),
            GetAnimaXMainThread());
    peer_context_->weak_main_controller = peer_controller_;
    RunOnGPU([this](auto&) {
      peer_->Act([&](auto& peer) {
        peer->Init(peer_context_);
        peer->CreateSurface([this] {
          auto surface = MakeSurface();
          peer_surface_ = surface.get();
          return surface;
        });
        peer->UpdateComposition(0, state_->model);
        peer->Render(.4);
      });
    });
    peer_controller_->ActSync([](auto& c) { c->OnProgress(.4, 24.4); });
  }
  void TearDown() override {
    if (peer_) peer_->ActSync([](auto& peer) { peer->Destroy(); });
    if (peer_player_) peer_player_->Destroy();
    AnimaXRendererRecoveryTest::TearDown();
  }
  std::shared_ptr<ContextVk> cache_ = std::make_shared<ContextVk>(
      [] { return std::make_shared<::testing::StrictMock<MockGPUContext>>(); });
  std::shared_ptr<MockRecoveryResourceLoader> peer_loader_ =
      std::make_shared<::testing::StrictMock<MockRecoveryResourceLoader>>();
  std::shared_ptr<lynx::shell::LynxActor<AnimaXCompositionLoader>>
      peer_loader_actor_;
  std::shared_ptr<AnimaXPlayer> peer_player_;
  std::shared_ptr<lynx::shell::LynxActor<AnimaXRenderer>> peer_;
  std::shared_ptr<lynx::shell::LynxActor<AnimaXMainController>>
      peer_controller_;
  std::shared_ptr<AnimaXPlayerContext> peer_context_ =
      std::make_shared<AnimaXPlayerContext>();
  MockAnimaXSurface* peer_surface_ = nullptr;
};

TEST_F(SharedRendererRecoveryTest, FirstCompletedOwnerWinsAcrossTwoLosses) {
  for (bool peer_wins : {false, true}) {
    auto one = ExpectReload();
    auto two =
        ExpectReload("https://example.com/image.png", peer_loader_.get());
    int before_first = 0, before_peer = 0;
    RunOnGPU([&](auto&) {
      before_first = state_->surface->flushes;
      before_peer = peer_surface_->flushes;
      auto context = cache_->GetGPUContext();
      ASSERT_TRUE(context);
      cache_->Invalidate(context.get(), cache_->Generation());
      EXPECT_TRUE(state_->original->RequiresReload());
    });
    ASSERT_EQ(one.wait_for(std::chrono::seconds(2)), std::future_status::ready);
    ASSERT_EQ(two.wait_for(std::chrono::seconds(2)), std::future_status::ready);
    if (peer_wins) std::swap(one, two);
    CompleteReload(one.get());
    auto* winner = peer_wins ? peer_surface_ : state_->surface;
    const auto accepted = winner->drawing.last_image.lock();
    ASSERT_NE(accepted, nullptr);
    EXPECT_EQ(winner->flushes, (peer_wins ? before_peer : before_first) + 1);
    // Exercise both a late failure and a late success from the other owner.
    CompleteReload(two.get(), peer_wins);
    RunOnGPU([&](auto&) {
      EXPECT_EQ(state_->model->GetImages().at("image"), state_->original);
      EXPECT_FALSE(state_->original->RequiresReload());
      EXPECT_EQ(state_->surface->drawing.last_image.lock(), accepted);
      EXPECT_EQ(peer_surface_->drawing.last_image.lock(), accepted);
      EXPECT_EQ(state_->surface->flushes, before_first + 1);
      EXPECT_EQ(peer_surface_->flushes, before_peer + 1);
    });
  }
}

TEST_F(SharedRendererRecoveryTest,
       RebindingRetainedCompositionReloadsItsImage) {
  auto other = std::make_shared<CompositionModel>(1.f);
  other->Init(std::make_unique<RectF>(0, 0, 100, 100), 0, 60, 30, false);
  RunOnGPU([&](auto& renderer) {
    auto old_image = state_->surface->drawing.last_image;
    renderer.UpdateComposition(1, other);
    peer_->Act([&](auto& peer) {
      peer->Render(.5);
      // Switching just one renderer must not invalidate its peer's texture.
      EXPECT_EQ(peer_surface_->drawing.last_image.lock(), old_image.lock());
      peer->UpdateComposition(1, other);
    });
    ASSERT_FALSE(old_image.expired());
    cache_->Invalidate(cache_->GetGPUContext().get(), cache_->Generation());
    EXPECT_TRUE(old_image.expired());
    EXPECT_TRUE(state_->original->RequiresReload());
  });
  auto request = ExpectReload();
  RunOnGPU(
      [&](auto& renderer) { renderer.UpdateComposition(2, state_->model); });
  ASSERT_EQ(request.wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  CompleteReload(request.get());
  RunOnGPU([&](auto&) {
    EXPECT_EQ(state_->model->GetImages().at("image"), state_->original);
    EXPECT_FALSE(state_->original->RequiresReload());
    ASSERT_FALSE(state_->surface->drawing.last_image.expired());
    EXPECT_EQ(state_->surface->drawing.last_image.lock(),
              state_->original->GetImage(nullptr)->GetImage());
  });
}

}  // namespace
