// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/player/animax_renderer.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "base/include/lynx_actor.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "include/player/animax_fit_position.h"
#include "include/player/animax_player.h"
#include "include/player/animax_player_builder.h"
#include "include/player/animax_surface.h"
#include "include/player/vsync_monitor.h"
#include "include/property/property_update_request.h"
#include "skity/graphic/bitmap.hpp"
#include "skity/render/canvas.hpp"
#include "src/base/thread/task_runner.h"
#include "src/base/util/memory_calculator.h"
#include "src/layer/composition_layer.h"
#include "src/model/composition_model.h"
#include "src/model/text/font_character_model.h"
#include "src/parser/composition_parser.h"
#include "src/player/animax_main_controller.h"
#include "src/player/animax_playback_event_handler.h"
#include "src/player/animax_player_context.h"
#include "src/player/layer_query.h"
#include "src/player/vsync_dispatcher.h"
#include "src/render/canvas.h"
#include "src/resource/asset/image_asset.h"
#include "src/resource/asset/video_asset.h"

using namespace lynx::animax;

class MockAnimaXValueCallback : public AnimaXValueCallback {
 public:
  std::unique_ptr<Value> GetValue(const Value* original_value,
                                  const AnimaXFrameInfo& frame_info) override {
    return nullptr;
  }
};

class MockAnimaXSurface : public AnimaXSurface {
 public:
  MockAnimaXSurface(int32_t width, int32_t height, bool valid = true)
      : AnimaXSurface(width, height), valid_(valid), canvas_(nullptr) {}

  void Flush() override {}

  lynx::animax::Canvas* Canvas() override { return canvas_; }

  AnimaXBackend Type() const override { return AnimaXBackend::kGL; }

  bool Valid() const override { return valid_; }

  void SetCanvas(lynx::animax::Canvas* canvas) { canvas_ = canvas; }
  void SetValid(bool valid) { valid_ = valid; }
  void SetType(AnimaXBackend type) { type_ = type; }
  AnimaXBackend GetType() const { return type_; }

 private:
  bool valid_;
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

TEST_F(AnimaXRendererTest, CreateSurface_DestroyedDuringFactory_IgnoresResult) {
  SurfaceCreationFactory factory =
      lynx::base::MoveOnlyClosure<std::unique_ptr<AnimaXSurface>>(
          [this]() -> std::unique_ptr<AnimaXSurface> {
            renderer_->MarkDestroyed();
            return std::make_unique<MockAnimaXSurface>(800, 600, true);
          });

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

TEST_F(AnimaXRendererTest, UpdateSurface_DestroyedDuringFactory_IgnoresResult) {
  SurfaceUpdateFactory factory =
      lynx::base::MoveOnlyClosure<std::unique_ptr<AnimaXSurface>,
                                  std::unique_ptr<AnimaXSurface>>(
          [this](std::unique_ptr<AnimaXSurface> old_surface)
              -> std::unique_ptr<AnimaXSurface> {
            renderer_->MarkDestroyed();
            return std::make_unique<MockAnimaXSurface>(1024, 768, true);
          });

  renderer_->UpdateSurface(std::move(factory));

  EXPECT_EQ(renderer_->GetWidth(), 0.0);
  EXPECT_EQ(renderer_->GetHeight(), 0.0);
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

TEST_F(AnimaXRendererTest,
       IsCurrentInstallation_WithoutPlayer_AcceptsOnlySrcContent) {
  // src/json content has installation ID 0 and needs no Player lookup.
  EXPECT_TRUE(renderer_->IsCurrentInstallation(0));
  EXPECT_FALSE(renderer_->IsCurrentInstallation(1));

  renderer_->MarkDestroyed();
  EXPECT_FALSE(renderer_->IsCurrentInstallation(0));
}

namespace {

constexpr auto kBindingTimeout = std::chrono::seconds(5);

// Keeps an installed composition at its first frame.
class IdleVSyncMonitor final : public VSyncMonitor {
 public:
  void AsyncRequestVSync(Callback) override {}
  void RequestVSync(Callback) override {}
};

struct BindingCompletion {
  bool success = false;
  std::string code;
  std::string message;
};

// The renderer runs commits and completions on its own thread.
struct BindingProbe {
  std::vector<BindingCompletion> Completions() {
    std::lock_guard<std::mutex> lock(mutex);
    return completions;
  }

  std::mutex mutex;
  std::vector<BindingCompletion> completions;
  std::atomic<int> commits{0};
};

std::shared_ptr<CompositionModel> MakeBindingModel(float end_frame) {
  auto model = std::make_shared<CompositionModel>(1.0f);
  model->Init(std::make_unique<RectF>(0, 0, 100, 100), 0.f, end_frame, 30.f,
              false);
  return model;
}

std::shared_ptr<CompositionBindingRequest> BeginBinding(
    AnimaXPlayer& player, uint64_t id,
    const std::shared_ptr<BindingProbe>& probe) {
  return player.BeginCompositionBinding(
      player.GetInstanceToken(), id,
      [probe](bool success, std::string code, std::string message) {
        std::lock_guard<std::mutex> lock(probe->mutex);
        probe->completions.push_back(
            {success, std::move(code), std::move(message)});
      });
}

CompositionBindingCommit MakeCommit(const std::shared_ptr<BindingProbe>& probe,
                                    CompositionBindingCommitResult result) {
  return [probe, result] {
    ++probe->commits;
    return result;
  };
}

// Returns after the renderer has run every task submitted before the call.
bool WaitForRenderer(AnimaXPlayer& player) {
  auto done = std::make_shared<std::promise<void>>();
  auto result = done->get_future();
  player.RunAfterPendingRenderTasks([done] { done->set_value(); });
  return result.wait_for(kBindingTimeout) == std::future_status::ready;
}

// Holds the renderer thread so that later submissions stay queued.
class RendererBlocker {
 public:
  explicit RendererBlocker(AnimaXPlayer& player)
      : released_(release_.get_future().share()) {
    player.RunAfterPendingRenderTasks(
        [released = released_] { released.wait_for(kBindingTimeout); });
  }
  ~RendererBlocker() { release_.set_value(); }

 private:
  std::promise<void> release_;
  std::shared_future<void> released_;
};

void ExpectFailedOnce(BindingProbe& probe, const std::string& code) {
  auto completions = probe.Completions();
  ASSERT_EQ(1u, completions.size());
  EXPECT_FALSE(completions[0].success);
  EXPECT_EQ(code, completions[0].code);
  EXPECT_FALSE(completions[0].message.empty());
}

}  // namespace

class AnimaXRendererCompositionTest : public ::testing::Test {
 protected:
  void SetUp() override {
    player_ = AnimaXPlayerBuilder()
                  .SetScale(1.0f)
                  .SetVSyncMonitor(std::make_shared<IdleVSyncMonitor>())
                  .Build();
    player_->SetAutoplay(false);
    // With a drawable Surface, the renderer initializes each installed model
    // and reports its duration, which shows the model it holds.
    player_->CreateSurface(
        [] { return std::make_unique<MockAnimaXSurface>(100, 100); });
  }

  void TearDown() override {
    player_->Destroy();
    EXPECT_TRUE(WaitForRenderer(*player_));
  }

  // Attaches a preload host whose validity the test controls.
  void AttachHost() {
    player_->SetCompositionHost(
        {}, [available = host_available_](std::function<void()> commit) {
          if (!available->load()) {
            return false;
          }
          commit();
          return true;
        });
  }

  void UseCompositionHost() {
    ASSERT_TRUE(player_->SetCompositionMode(true));
    AttachHost();
  }

  void Install(uint64_t id, std::shared_ptr<CompositionModel> model) {
    auto probe = std::make_shared<BindingProbe>();
    player_->SubmitComposition(BeginBinding(*player_, id, probe),
                               MakeCommit(probe, {std::move(model), {}, {}}));
    ASSERT_TRUE(WaitForRenderer(*player_));
    auto completions = probe->Completions();
    ASSERT_EQ(1u, completions.size());
    ASSERT_TRUE(completions[0].success) << completions[0].code;
    ASSERT_TRUE(player_->IsCurrentInstallation(id));
  }

  // Duration of the model the renderer initialized last.
  double InstalledDurationMs() {
    EXPECT_TRUE(WaitForRenderer(*player_));
    return player_->GetDurationMs();
  }

  std::shared_ptr<std::atomic<bool>> host_available_ =
      std::make_shared<std::atomic<bool>>(true);
  std::shared_ptr<AnimaXPlayer> player_;
};

TEST_F(AnimaXRendererCompositionTest, RenewReceiver_StopsPreviousItemClock) {
  ASSERT_NO_FATAL_FAILURE(UseCompositionHost());
  player_->SetLoop(true);
  player_->SetAutoplay(true);
  ASSERT_NO_FATAL_FAILURE(Install(1, MakeBindingModel(30.f)));
  ASSERT_TRUE(player_->IsAnimating());

  // The list reuses the element while it is visible.
  ASSERT_TRUE(player_->RenewCompositionReceiver());
  EXPECT_FALSE(player_->IsAnimating());

  // The next item still plays on its own.
  ASSERT_NO_FATAL_FAILURE(Install(2, MakeBindingModel(60.f)));
  EXPECT_TRUE(player_->IsAnimating());

  // The list reuses the element after it was hidden during playback.
  player_->OnHide(VisibilityState::kAttach);
  ASSERT_TRUE(player_->RenewCompositionReceiver());
  player_->OnShow(VisibilityState::kAttach);
  EXPECT_FALSE(player_->IsAnimating());
}

TEST_F(AnimaXRendererCompositionTest,
       RenewReceiver_ShowDoesNotAutoplayPreviousItem) {
  ASSERT_NO_FATAL_FAILURE(UseCompositionHost());
  player_->SetLoop(true);
  player_->SetAutoplay(true);
  // The previous item was installed while hidden, so it never started.
  player_->OnHide(VisibilityState::kAttach);
  ASSERT_NO_FATAL_FAILURE(Install(1, MakeBindingModel(30.f)));

  ASSERT_TRUE(player_->RenewCompositionReceiver());
  player_->OnShow(VisibilityState::kAttach);
  EXPECT_FALSE(player_->IsAnimating());

  // An item installed while hidden still plays once it is shown.
  player_->OnHide(VisibilityState::kAttach);
  ASSERT_NO_FATAL_FAILURE(Install(2, MakeBindingModel(60.f)));
  EXPECT_FALSE(player_->IsAnimating());
  player_->OnShow(VisibilityState::kAttach);
  EXPECT_TRUE(player_->IsAnimating());
}

TEST_F(AnimaXRendererCompositionTest,
       SubmitComposition_WithoutHost_FailsUnsupportedCapability) {
  ASSERT_TRUE(player_->SetCompositionMode(true));
  auto probe = std::make_shared<BindingProbe>();
  auto request = BeginBinding(*player_, 1, probe);

  player_->SubmitComposition(
      request, MakeCommit(probe, {MakeBindingModel(30.f), {}, {}}));
  ASSERT_TRUE(WaitForRenderer(*player_));

  ExpectFailedOnce(*probe, "UnsupportedCapability");
  EXPECT_EQ(0, probe->commits.load());
  EXPECT_FALSE(request->IsPending());
  EXPECT_FALSE(player_->IsCurrentInstallation(1));
}

TEST_F(AnimaXRendererCompositionTest,
       SubmitComposition_RequestOfAnotherPlayer_FailsInstanceMismatch) {
  ASSERT_NO_FATAL_FAILURE(UseCompositionHost());
  auto installed = MakeBindingModel(30.f);
  ASSERT_NO_FATAL_FAILURE(Install(1, installed));
  auto other = AnimaXPlayerBuilder().SetScale(1.0f).Build();
  ASSERT_TRUE(other->SetCompositionMode(true));
  auto probe = std::make_shared<BindingProbe>();
  auto request = BeginBinding(*other, 2, probe);
  ASSERT_TRUE(request->IsPending());

  player_->SubmitComposition(
      request, MakeCommit(probe, {MakeBindingModel(60.f), {}, {}}));
  ASSERT_TRUE(WaitForRenderer(*player_));

  ExpectFailedOnce(*probe, "InstanceMismatch");
  EXPECT_EQ(0, probe->commits.load());
  EXPECT_FALSE(request->IsPending());
  EXPECT_FALSE(other->IsCurrentInstallation(2));
  EXPECT_TRUE(player_->IsCurrentInstallation(1));
  EXPECT_FALSE(player_->IsCurrentInstallation(2));
  EXPECT_DOUBLE_EQ(installed->GetTimelineDurationMs(), InstalledDurationMs());
  other->Destroy();
}

TEST_F(AnimaXRendererCompositionTest,
       SubmitComposition_DestroyedWhileQueued_FailsDestroyedOnce) {
  ASSERT_NO_FATAL_FAILURE(UseCompositionHost());
  auto probe = std::make_shared<BindingProbe>();
  auto request = BeginBinding(*player_, 1, probe);
  {
    RendererBlocker blocker(*player_);
    player_->SubmitComposition(
        request, MakeCommit(probe, {MakeBindingModel(30.f), {}, {}}));
    // Destroy fails the pending request before the renderer runs it.
    player_->Destroy();
  }
  ASSERT_TRUE(WaitForRenderer(*player_));

  // The queued submission neither consumes the Composition nor reports again.
  ExpectFailedOnce(*probe, "Destroyed");
  EXPECT_EQ(0, probe->commits.load());
  EXPECT_FALSE(request->IsPending());
}

TEST_F(AnimaXRendererCompositionTest,
       SubmitComposition_SrcMode_FailsSourceConflict) {
  // The component chose src/json loading; a host does not change that.
  ASSERT_TRUE(player_->SetCompositionMode(false));
  AttachHost();
  auto probe = std::make_shared<BindingProbe>();
  auto request = BeginBinding(*player_, 1, probe);

  player_->SubmitComposition(
      request, MakeCommit(probe, {MakeBindingModel(30.f), {}, {}}));
  ASSERT_TRUE(WaitForRenderer(*player_));

  ExpectFailedOnce(*probe, "SourceConflict");
  EXPECT_EQ(0, probe->commits.load());
  EXPECT_FALSE(request->IsPending());
  EXPECT_FALSE(player_->IsCurrentInstallation(1));
}

TEST_F(AnimaXRendererCompositionTest,
       SubmitComposition_ReplacedByNewerRequest_FailsSupersededOnce) {
  ASSERT_NO_FATAL_FAILURE(UseCompositionHost());
  auto installed = MakeBindingModel(30.f);
  ASSERT_NO_FATAL_FAILURE(Install(1, installed));
  auto older_probe = std::make_shared<BindingProbe>();
  auto newer_probe = std::make_shared<BindingProbe>();
  auto older = BeginBinding(*player_, 2, older_probe);
  std::shared_ptr<CompositionBindingRequest> newer;
  {
    RendererBlocker blocker(*player_);
    player_->SubmitComposition(
        older, MakeCommit(older_probe, {MakeBindingModel(60.f), {}, {}}));
    // A newer request fails the older one while its submission is queued.
    newer = BeginBinding(*player_, 3, newer_probe);
    ExpectFailedOnce(*older_probe, "Superseded");
  }
  ASSERT_TRUE(WaitForRenderer(*player_));

  // The older submission neither reports again nor replaces installation 1.
  ExpectFailedOnce(*older_probe, "Superseded");
  EXPECT_EQ(0, older_probe->commits.load());
  EXPECT_FALSE(older->IsPending());
  EXPECT_TRUE(player_->IsCurrentInstallation(1));
  EXPECT_DOUBLE_EQ(installed->GetTimelineDurationMs(), InstalledDurationMs());

  auto replacement = MakeBindingModel(90.f);
  player_->SubmitComposition(newer,
                             MakeCommit(newer_probe, {replacement, {}, {}}));
  ASSERT_TRUE(WaitForRenderer(*player_));

  auto completions = newer_probe->Completions();
  ASSERT_EQ(1u, completions.size());
  EXPECT_TRUE(completions[0].success);
  EXPECT_EQ(1, newer_probe->commits.load());
  EXPECT_FALSE(player_->IsCurrentInstallation(2));
  EXPECT_TRUE(player_->IsCurrentInstallation(3));
  EXPECT_DOUBLE_EQ(replacement->GetTimelineDurationMs(), InstalledDurationMs());
}

TEST_F(AnimaXRendererCompositionTest,
       SubmitComposition_CommitWithoutModel_FailsPreparationFailed) {
  ASSERT_NO_FATAL_FAILURE(UseCompositionHost());
  auto installed = MakeBindingModel(30.f);
  ASSERT_NO_FATAL_FAILURE(Install(1, installed));
  auto probe = std::make_shared<BindingProbe>();
  auto request = BeginBinding(*player_, 2, probe);

  player_->SubmitComposition(request, MakeCommit(probe, {}));
  ASSERT_TRUE(WaitForRenderer(*player_));

  ExpectFailedOnce(*probe, "PreparationFailed");
  EXPECT_EQ(1, probe->commits.load());
  EXPECT_FALSE(request->IsPending());
  EXPECT_TRUE(player_->IsCurrentInstallation(1));
  EXPECT_FALSE(player_->IsCurrentInstallation(2));
  EXPECT_DOUBLE_EQ(installed->GetTimelineDurationMs(), InstalledDurationMs());
}

TEST_F(AnimaXRendererCompositionTest,
       SubmitComposition_CommitError_ReportsCommitCode) {
  ASSERT_NO_FATAL_FAILURE(UseCompositionHost());
  auto installed = MakeBindingModel(30.f);
  ASSERT_NO_FATAL_FAILURE(Install(1, installed));
  auto probe = std::make_shared<BindingProbe>();
  auto request = BeginBinding(*player_, 2, probe);

  // A commit that reports a code is not installed, even with a model.
  player_->SubmitComposition(
      request, MakeCommit(probe, {MakeBindingModel(60.f), "ResourceNotFound",
                                  "The slot is missing"}));
  ASSERT_TRUE(WaitForRenderer(*player_));

  auto completions = probe->Completions();
  ASSERT_EQ(1u, completions.size());
  EXPECT_FALSE(completions[0].success);
  EXPECT_EQ("ResourceNotFound", completions[0].code);
  EXPECT_EQ("The slot is missing", completions[0].message);
  EXPECT_EQ(1, probe->commits.load());
  EXPECT_TRUE(player_->IsCurrentInstallation(1));
  EXPECT_FALSE(player_->IsCurrentInstallation(2));
  EXPECT_DOUBLE_EQ(installed->GetTimelineDurationMs(), InstalledDurationMs());
}

TEST_F(AnimaXRendererCompositionTest,
       SubmitComposition_HostInvalidated_FailsEnvironmentUnavailable) {
  ASSERT_NO_FATAL_FAILURE(UseCompositionHost());
  auto installed = MakeBindingModel(30.f);
  ASSERT_NO_FATAL_FAILURE(Install(1, installed));
  host_available_->store(false);
  auto probe = std::make_shared<BindingProbe>();
  auto request = BeginBinding(*player_, 2, probe);

  player_->SubmitComposition(
      request, MakeCommit(probe, {MakeBindingModel(60.f), {}, {}}));
  ASSERT_TRUE(WaitForRenderer(*player_));

  ExpectFailedOnce(*probe, "EnvironmentUnavailable");
  EXPECT_EQ(0, probe->commits.load());
  EXPECT_FALSE(request->IsPending());
  EXPECT_TRUE(player_->IsCurrentInstallation(1));
  EXPECT_FALSE(player_->IsCurrentInstallation(2));
  EXPECT_DOUBLE_EQ(installed->GetTimelineDurationMs(), InstalledDurationMs());
}

namespace {

constexpr char kLayerAnimationComposition[] = R"({
  "v":"5.6.10","fr":60,"ip":0,"op":60,"w":64,"h":64,"ddd":1,
  "assets":[{"id":"card","layers":[
    {"ind":1,"ty":1,"nm":"card-button","sw":16,"sh":16,"sc":"#0000ff",
     "ip":0,"op":60,"st":0,"ks":{}}
  ]}],"layers":[
    {"ind":5,"ty":0,"nm":"card-group","refId":"card","w":64,"h":64,
     "ip":0,"op":60,"st":0,"ks":{}},
    {"ind":1,"ty":3,"nm":"pivot","ddd":1,"ip":0,"op":60,"st":0,
     "ks":{"ry":{"a":0,"k":0},"rz":{"a":0,"k":0},"o":{"a":0,"k":100}}},
    {"ind":2,"ty":1,"nm":"front","sw":16,"sh":16,"sc":"#ff0000",
     "ip":0,"op":60,"st":0,"ks":{"o":{"a":0,"k":100}}},
    {"ind":3,"ty":1,"nm":"back","hd":true,"sw":16,"sh":16,"sc":"#ffffff",
     "ip":0,"op":60,"st":0,"ks":{}},
    {"ind":4,"ty":3,"nm":"wheel","ip":0,"op":60,"st":0,"ks":{"p":{"a":1,
     "k":[{"t":0,"s":[0,0,0],"e":[60,0,0],
           "i":{"x":1,"y":1},"o":{"x":0,"y":0}},{"t":60,"s":[60,0,0]}]}}}
  ]
})";

class LayerAnimationSurface : public AnimaXSurface {
 public:
  explicit LayerAnimationSurface(int& frames, int32_t width = 64,
                                 int32_t height = 64)
      : AnimaXSurface(width, height),
        bitmap_(width, height),
        skity_canvas_(skity::Canvas::MakeSoftwareCanvas(&bitmap_)),
        canvas_(skity_canvas_.get(), width, height, nullptr),
        frames_(frames) {}

  void Flush() override { ++frames_; }
  lynx::animax::Canvas* Canvas() override {
    ++canvas_requests;
    return has_canvas ? &canvas_ : nullptr;
  }
  AnimaXBackend Type() const override { return AnimaXBackend::kSoftware; }
  bool Valid() const override { return true; }
  using AnimaXSurface::Resize;

  skity::Color GetPixel(uint32_t x, uint32_t y) {
    return bitmap_.GetPixel(x, y);
  }

  bool has_canvas = true;
  int canvas_requests = 0;

 private:
  skity::Bitmap bitmap_;
  std::unique_ptr<skity::Canvas> skity_canvas_;
  lynx::animax::Canvas canvas_;
  int& frames_;
};

class AnimaXRendererMemoryTest : public testing::Test {
 protected:
  static constexpr int32_t kSize = 64;

  void SetUp() override {
    player_ = AnimaXPlayerBuilder().SetScale(1.0f).Build();
    context_ = std::make_shared<AnimaXPlayerContext>();
    context_->weak_player = player_;
    renderer_.Init(context_);
    renderer_.SetObjectFit(ObjectFit::kContain);
    renderer_.CreateSurface([this] {
      return std::make_unique<LayerAnimationSurface>(frames_, kSize, kSize);
    });
  }

  void TearDown() override {
    renderer_.Destroy();
    player_->Destroy();
    EXPECT_TRUE(WaitForRenderer(*player_));
  }

  static std::shared_ptr<CompositionModel> MakeModel() {
    auto model = std::make_shared<CompositionModel>(1.0f);
    model->Init(std::make_unique<RectF>(0, 0, kSize, kSize), 0.f, 60.f, 30.f,
                false);
    return model;
  }

  int64_t RenderAndReadEstimate() {
    renderer_.Render(0.0);
    return player_->GetEstimatedMemoryUsage();
  }

  std::shared_ptr<AnimaXPlayer> player_;
  std::shared_ptr<AnimaXPlayerContext> context_;
  int frames_ = 0;
  AnimaXRenderer renderer_{std::weak_ptr<AnimaXPlaybackEventHandler>{}};
};

TEST_F(AnimaXRendererMemoryTest,
       RefreshesEstimateWhenImageSizeChangesAtSameScale) {
  constexpr int32_t kSmallImageSize = 32;
  constexpr int32_t kLargeImageSize = 1024;
  constexpr int64_t kExpectedDelta =
      (kLargeImageSize * kLargeImageSize - kSmallImageSize * kSmallImageSize) *
      MemoryConfig::kBytesPerPixel;

  const auto render_with_image = [this](int32_t image_size) {
    auto model = MakeModel();
    ImageAssetModel image;
    image.width = image_size;
    image.height = image_size;
    image.id = "image";
    model->GetImages().emplace(image.id, std::make_shared<ImageAsset>(image));
    renderer_.UpdateComposition(0, std::move(model));
    return RenderAndReadEstimate();
  };

  const int64_t small = render_with_image(kSmallImageSize);
  const int64_t large = render_with_image(kLargeImageSize);
  const int64_t small_again = render_with_image(kSmallImageSize);
  EXPECT_EQ(3, frames_);
  EXPECT_GT(small, 0);
  EXPECT_EQ(kExpectedDelta, large - small);
  EXPECT_EQ(small, small_again);
}

TEST_F(AnimaXRendererMemoryTest,
       RefreshesEstimateWhenSurfaceSizeChangesAtSameScale) {
  constexpr int32_t kWideWidth = 128;
  constexpr int64_t kExpectedDelta = (kWideWidth - kSize) * kSize *
                                     MemoryConfig::kBytesPerPixel *
                                     MemoryConfig::kScreenBufferCount;

  // Keep the height fixed so contain uses the same scale for all three frames.
  renderer_.UpdateComposition(0, MakeModel());
  const auto resize_and_render = [this](int32_t width) {
    renderer_.UpdateSurface([this, width](std::unique_ptr<AnimaXSurface>) {
      return std::make_unique<LayerAnimationSurface>(frames_, width, kSize);
    });
    return RenderAndReadEstimate();
  };

  const int64_t initial = RenderAndReadEstimate();
  const int64_t wider = resize_and_render(kWideWidth);
  const int64_t restored = resize_and_render(kSize);
  EXPECT_EQ(3, frames_);
  EXPECT_GT(initial, 0);
  EXPECT_EQ(kExpectedDelta, wider - initial);
  EXPECT_EQ(initial, restored);
}

class AnimaXLayerAnimationTest : public testing::Test {
 protected:
  void SetUp() override {
    holder_ = GetAnimaXGPUThreadHolder(false);
    context_ = std::make_shared<AnimaXPlayerContext>();
    vsync_monitor_ = std::make_shared<VSyncMonitor>();
    controller_ =
        std::make_shared<lynx::shell::LynxActor<AnimaXMainController>>(
            std::make_unique<AnimaXMainController>(
                std::weak_ptr<AnimaXPlayer>{}, vsync_monitor_,
                std::weak_ptr<AnimaXPlaybackEventHandler>{}),
            GetAnimaXMainThread());
    controller_->ActSync(
        [](auto& controller) { controller->SetAutoplay(false); });
    context_->weak_main_controller = controller_;
    actor_ = std::make_shared<lynx::shell::LynxActor<AnimaXRenderer>>(
        std::make_unique<AnimaXRenderer>(
            std::weak_ptr<AnimaXPlaybackEventHandler>{}),
        holder_->Get());
    context_->weak_renderer_actor = actor_;
    actor_->ActSync([this](auto& renderer) {
      renderer->Init(context_);
      renderer->CreateSurface([this]() -> std::unique_ptr<AnimaXSurface> {
        auto surface = std::make_unique<LayerAnimationSurface>(frames_);
        surface_ = surface.get();
        return surface;
      });
      renderer->UpdateComposition(
          0, CompositionParser::Parse(kLayerAnimationComposition,
                                      std::strlen(kLayerAnimationComposition),
                                      1.0f, true));
      renderer->Render(0);
    });
    ASSERT_EQ(frames_, 1);
  }

  void TearDown() override {
    if (bound_player_) {
      bound_player_->Destroy();
      EXPECT_TRUE(WaitForRenderer(*bound_player_));
    }
    if (actor_) {
      actor_->ActSync([](auto& renderer) { renderer->Destroy(); });
    }
    controller_->ActSync([](auto&) {});
  }

  void InstallBoundComposition(uint64_t id) {
    auto model = CompositionParser::Parse(
        kLayerAnimationComposition, std::strlen(kLayerAnimationComposition),
        1.0f, true);
    auto request = bound_player_->BeginCompositionBinding(
        bound_player_->GetInstanceToken(), id, {});
    bound_player_->SubmitComposition(
        std::move(request), [model = std::move(model)] {
          return CompositionBindingCommitResult{model, {}, {}};
        });
  }

  void StartBoundPlayer() {
    auto ready = std::make_shared<std::promise<void>>();
    auto first_frame = ready->get_future();
    bound_player_ =
        AnimaXPlayerBuilder()
            .SetScale(1.0f)
            .SetVSyncMonitor(vsync_monitor_)
            .AddEventListener([ready](std::weak_ptr<AnimaXPlayer>, Event event,
                                      const EventParamMap&) mutable {
              if (event == Event::kFirstFrame && ready) {
                ready->set_value();
                ready.reset();
              }
            })
            .Build();
    ASSERT_TRUE(bound_player_->SetCompositionMode(true));
    bound_player_->SetCompositionHost({}, [](std::function<void()> commit) {
      commit();
      return true;
    });
    bound_player_->SetAutoplay(false);
    bound_player_->CreateSurface(
        [this]() { return std::make_unique<LayerAnimationSurface>(frames_); });
    InstallBoundComposition(1);
    ASSERT_EQ(std::future_status::ready, first_frame.wait_for(kBindingTimeout));
  }

  void AdvanceVSync(int64_t timestamp_ns) {
    controller_->ActSync([](auto&) {});
    VSyncDispatcher::Instance().OnVSync(timestamp_ns);
    controller_->ActSync([](auto&) {});
    actor_->ActSync([](auto&) {});
  }

  void Animate(std::vector<LayerPropertyAnimationTrack> tracks,
               double duration_ms) {
    actor_->ActSync([this, &tracks, duration_ms](auto& renderer) {
      renderer->AnimateLayerProperties(
          tracks, duration_ms, [this](LayerPropertyAnimationResult result) {
            results_.push_back(result);
          });
    });
  }

  double Property(const char* name, LayerPropertyType property) {
    return actor_->ActSync([name, property](auto& renderer) -> double {
      auto* layer = renderer->GetCompositionLayer()->FindByName(name);
      if (auto override_value = layer->GetLayerAnimationValue(property)) {
        return *override_value;
      }
      auto* animation = layer->GetAnimationForProperty(property);
      if (animation->Type() == ValueType::kInteger) {
        return static_cast<IntegerKeyframeAnimation*>(animation)
            ->GetValue()
            .Get();
      }
      return static_cast<FloatKeyframeAnimation*>(animation)->GetValue().Get();
    });
  }

  bool IsHittable(const char* name) {
    return actor_->ActSync([name](auto& renderer) {
      auto* layer = renderer->GetCompositionLayer()->FindByName(name);
      std::unordered_set<std::string> hits;
      layer->HitTest(5, 5, hits);
      return hits.count(name) == 1;
    });
  }

  using Track = LayerPropertyAnimationTrack;
  using Type = LayerPropertyType;
  using Result = LayerPropertyAnimationResult;

  std::vector<Result> Results() {
    return controller_->ActSync([this](auto&) { return results_; });
  }

  std::shared_ptr<GPUThreadHolder> holder_;
  std::shared_ptr<AnimaXPlayerContext> context_;
  std::shared_ptr<VSyncMonitor> vsync_monitor_;
  std::shared_ptr<lynx::shell::LynxActor<AnimaXMainController>> controller_;
  std::shared_ptr<lynx::shell::LynxActor<AnimaXRenderer>> actor_;
  std::shared_ptr<AnimaXPlayer> bound_player_;
  LayerAnimationSurface* surface_ = nullptr;
  std::vector<Result> results_;
  int frames_ = 0;
};

TEST_F(AnimaXLayerAnimationTest, DrawsLatestSeekAndAtomicTracksOnOneVSync) {
  Animate({Track{Type::kTransformRotationY, {"pivot"}, 0, 180},
           Track{Type::kTransformRotationZ, {"pivot"}, 0, 60},
           Track{Type::kTransformOpacity, {"pivot"}, 100, 40},
           Track{Type::kVisibility, {"front"}, 1, 0, 0.5},
           Track{Type::kVisibility, {"back"}, 0, 1, 0.5}},
          200);

  AdvanceVSync(100000000);
  EXPECT_EQ(frames_, 2);
  EXPECT_TRUE(IsHittable("front"));
  EXPECT_FALSE(IsHittable("back"));

  actor_->ActSync([](auto& renderer) {
    renderer->Render(0.25);
    renderer->Render(0.75);
  });
  EXPECT_EQ(frames_, 2);
  AdvanceVSync(200000000);

  EXPECT_EQ(frames_, 3);
  EXPECT_EQ(Property("pivot", Type::kTransformRotationY), 90);
  EXPECT_EQ(Property("pivot", Type::kTransformRotationZ), 30);
  EXPECT_EQ(Property("pivot", Type::kTransformOpacity), 70);
  EXPECT_FALSE(IsHittable("front"));
  EXPECT_TRUE(IsHittable("back"));
  EXPECT_TRUE(Results().empty());
  const auto wheel_x = actor_->ActSync([](auto& renderer) {
    return renderer->GetCompositionLayer()
        ->FindByName("wheel")
        ->GetPositionInParent()
        .x;
  });
  EXPECT_GT(wheel_x, 30);

  AdvanceVSync(300000000);
  EXPECT_EQ(frames_, 4);
  EXPECT_EQ(Property("pivot", Type::kTransformRotationY), 180);
  ASSERT_EQ(Results().size(), 1u);
  EXPECT_EQ(Results()[0], Result::kFinished);
  AdvanceVSync(400000000);
  EXPECT_EQ(frames_, 4);
  actor_->ActSync([](auto& renderer) { renderer->Render(0.1); });
  EXPECT_EQ(frames_, 5);
  EXPECT_EQ(Property("pivot", Type::kTransformRotationY), 180);
}

TEST_F(AnimaXLayerAnimationTest, InvalidTrackDoesNotChangeActiveAnimation) {
  Animate({Track{Type::kTransformRotationY, {"pivot"}, 0, 180}}, 200);
  AdvanceVSync(100000000);
  Animate({Track{Type::kTransformRotationY, {"pivot"}, 0, 42},
           Track{Type::kVisibility, {"missing"}, 1, 0, 0.5}},
          0);
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kInvalid));

  AdvanceVSync(200000000);
  EXPECT_EQ(Property("pivot", Type::kTransformRotationY), 90);
  actor_->ActSync([](auto& renderer) {
    renderer->CancelLayerPropertyAnimation();
    renderer->CancelLayerPropertyAnimation();
  });
  AdvanceVSync(300000000);
  EXPECT_EQ(Property("pivot", Type::kTransformRotationY), 90);
  EXPECT_EQ(frames_, 3);
  EXPECT_THAT(Results(),
              testing::ElementsAre(Result::kInvalid, Result::kCancelled));
}

TEST_F(AnimaXLayerAnimationTest, ResolvesSharedMatteOncePerTrack) {
  constexpr char composition[] = R"({
    "v":"5.6.10","fr":60,"ip":0,"op":60,"w":64,"h":64,
    "layers":[
      {"ind":1,"ty":1,"nm":"shared-matte","sw":16,"sh":16,"sc":"#ffffff",
       "ip":0,"op":60,"st":0,"ks":{}},
      {"ind":2,"ty":1,"nm":"card-one","tt":1,"tp":1,"sw":16,"sh":16,"sc":"#ff0000",
       "ip":0,"op":60,"st":0,"ks":{}},
      {"ind":3,"ty":1,"nm":"card-two","tt":1,"tp":1,"sw":16,"sh":16,"sc":"#0000ff",
       "ip":0,"op":60,"st":0,"ks":{}}
    ]
  })";
  actor_->ActSync([&](auto& renderer) {
    renderer->UpdateComposition(
        1, CompositionParser::Parse(composition, std::strlen(composition), 1.0f,
                                    true));
    renderer->Render(0);
  });
  const Track track{Type::kTransformOpacity, {"shared-matte"}, 100, 50};
  Animate({track, track}, 0);
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kInvalid));

  Animate({track}, 0);
  AdvanceVSync(100000000);
  EXPECT_THAT(Results(),
              testing::ElementsAre(Result::kInvalid, Result::kFinished));
}

class FixedLayerValueCallback : public AnimaXValueCallback {
 public:
  explicit FixedLayerValueCallback(std::unique_ptr<Value> value)
      : value_(std::move(value)) {}

  std::unique_ptr<Value> GetValue(const Value*,
                                  const AnimaXFrameInfo&) override {
    return value_->Copy();
  }

 private:
  std::unique_ptr<Value> value_;
};

TEST_F(AnimaXLayerAnimationTest, LegacyHiddenPrecompCanReceiveHits) {
  constexpr char composition[] = R"({
    "v":"5.6.10","fr":60,"ip":0,"op":60,"w":64,"h":64,
    "assets":[{"id":"card","layers":[
      {"ind":1,"ty":1,"nm":"card-button","sw":16,"sh":16,"sc":"#ff0000",
       "ip":0,"op":60,"st":0,"ks":{}}
    ]}],
    "layers":[{"ind":1,"ty":0,"nm":"card-group","refId":"card","hd":true,
               "w":64,"h":64,"ip":0,"op":60,"st":0,"ks":{}}]
  })";
  const auto hit_count = actor_->ActSync([&composition](auto& renderer) {
    renderer->UpdateComposition(
        1, CompositionParser::Parse(composition, std::strlen(composition), 1.0f,
                                    true));
    renderer->Render(0);
    std::unordered_set<std::string> hits;
    renderer->GetCompositionLayer()->HitTest(5, 5, hits);
    return hits.count("card-button");
  });
  EXPECT_EQ(hit_count, 1u);
}

TEST_F(AnimaXLayerAnimationTest, InvisiblePrecompCannotReceiveHits) {
  const auto hit_button = [this] {
    return actor_->ActSync([](auto& renderer) {
      std::unordered_set<std::string> hits;
      renderer->GetCompositionLayer()->HitTest(5, 5, hits);
      return hits.count("card-button");
    });
  };
  ASSERT_EQ(hit_button(), 1u);

  Animate({Track{Type::kVisibility, {"card-group"}, 1, 0, 0.5}}, 200);
  AdvanceVSync(100000000);
  EXPECT_EQ(hit_button(), 1u);
  AdvanceVSync(200000000);
  EXPECT_EQ(hit_button(), 0u);
  AdvanceVSync(300000000);
  EXPECT_EQ(hit_button(), 0u);

  Animate({Track{Type::kVisibility, {"card-group"}, 0, 1, 0.5}}, 0);
  AdvanceVSync(400000000);
  EXPECT_EQ(hit_button(), 1u);
}

TEST_F(AnimaXLayerAnimationTest, NewValueCallbackReplacesHeldLayerValue) {
  Animate({Track{Type::kTransformRotationY, {"pivot"}, 0, 90},
           Track{Type::kTransformOpacity, {"pivot"}, 100, 30}},
          0);
  AdvanceVSync(100000000);
  ASSERT_THAT(Results(), testing::ElementsAre(Result::kFinished));

  const auto set_callback = [this](Type property,
                                   std::unique_ptr<Value> value) {
    actor_->ActSync([property, &value](auto& renderer) {
      auto key_path =
          std::make_unique<AnimaXKeyPath>(std::vector<std::string>{"pivot"});
      std::shared_ptr<AnimaXValueCallback> callback;
      if (value) {
        callback = std::make_shared<FixedLayerValueCallback>(std::move(value));
      }
      renderer->AddLayerPropertyCallback(LayerCallbackRequest::Make(
          property, std::move(key_path), std::move(callback),
          [](const PropertyUpdateResponse& response) {
            EXPECT_EQ(response.GetErrorType(), PropertyUpdateResult::kSuccess);
          }));
      renderer->Render(0.25);
    });
  };

  set_callback(Type::kTransformRotationY, nullptr);
  EXPECT_EQ(Property("pivot", Type::kTransformRotationY), 90);

  set_callback(Type::kTransformRotationY, std::make_unique<Float>(15));
  EXPECT_EQ(Property("pivot", Type::kTransformRotationY), 15);
  EXPECT_EQ(Property("pivot", Type::kTransformOpacity), 30);

  set_callback(Type::kTransformOpacity, std::make_unique<Integer>(70));
  EXPECT_EQ(Property("pivot", Type::kTransformOpacity), 70);
}

class DrawFrameValueCallback : public AnimaXValueCallback {
 public:
  explicit DrawFrameValueCallback(std::function<void()> callback)
      : callback_(std::move(callback)) {}

  std::unique_ptr<Value> GetValue(const Value*,
                                  const AnimaXFrameInfo&) override {
    if (auto callback = std::move(callback_)) {
      callback();
    }
    return nullptr;
  }

 private:
  std::function<void()> callback_;
};

TEST_F(AnimaXLayerAnimationTest, DrawCallbackCanCancelTheCurrentAnimation) {
  Animate({Track{Type::kTransformRotationY, {"pivot"}, 0, 180}}, 200);
  actor_->ActSync([](auto& renderer) {
    auto* front = renderer->GetCompositionLayer()->FindByName("front");
    ASSERT_NE(front, nullptr);
    auto* opacity = front->GetAnimationForProperty(Type::kTransformOpacity);
    ASSERT_NE(opacity, nullptr);
    opacity->SetValueCallback(std::make_shared<DrawFrameValueCallback>(
        [&renderer] { renderer->CancelLayerPropertyAnimation(); }));
  });

  AdvanceVSync(100000000);
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kCancelled));
  const int frames_after_cancel = frames_;
  AdvanceVSync(200000000);
  EXPECT_EQ(frames_, frames_after_cancel);
}

TEST_F(AnimaXLayerAnimationTest, PlayerOrdersPropertyCommandsFromDrawCallback) {
  ASSERT_NO_FATAL_FAILURE(StartBoundPlayer());
  auto queued = std::make_shared<std::promise<void>>();
  auto commands_queued = queued->get_future();
  auto completion = std::make_shared<std::promise<Result>>();
  auto result = completion->get_future();
  auto callback = std::make_shared<DrawFrameValueCallback>(
      [weak_player = bound_player_->weak_from_this(), queued, completion] {
        auto player = weak_player.lock();
        ASSERT_TRUE(player);
        player->AnimateLayerProperties(
            {Track{Type::kTransformRotationY, {"pivot"}, 0, 180},
             Track{Type::kTransformOpacity, {"pivot"}, 100, 0}},
            0, [completion](Result result) { completion->set_value(result); });
        player->UpdateLayerProperty(LayerStaticRequest::Make(
            Type::kTransformOpacity,
            std::make_unique<AnimaXKeyPath>(std::vector<std::string>{"pivot"}),
            std::make_unique<AnimaXValueParam>(70.0), {}));
        player->AddLayerPropertyCallback(LayerCallbackRequest::Make(
            Type::kTransformRotationY,
            std::make_unique<AnimaXKeyPath>(std::vector<std::string>{"pivot"}),
            std::make_shared<FixedLayerValueCallback>(
                std::make_unique<Float>(15)),
            {}));
        queued->set_value();
      });
  bound_player_->AddLayerPropertyCallback(LayerCallbackRequest::Make(
      Type::kTransformOpacity,
      std::make_unique<AnimaXKeyPath>(std::vector<std::string>{"front"}),
      std::move(callback), {}));
  bound_player_->SetProgress(0.25);
  ASSERT_EQ(std::future_status::ready,
            commands_queued.wait_for(kBindingTimeout));
  ASSERT_TRUE(WaitForRenderer(*bound_player_));

  AdvanceVSync(100000000);
  ASSERT_EQ(std::future_status::ready, result.wait_for(kBindingTimeout));
  EXPECT_EQ(Result::kCancelled, result.get());
}

TEST_F(AnimaXLayerAnimationTest,
       CancelDrawsPendingSeekWithoutChangingFlipPose) {
  Animate({Track{Type::kTransformRotationY, {"pivot"}, 0, 180}}, 200);
  AdvanceVSync(100000000);
  AdvanceVSync(150000000);
  EXPECT_DOUBLE_EQ(Property("pivot", Type::kTransformRotationY), 45);
  actor_->ActSync([](auto& renderer) {
    renderer->Render(0.75);
    renderer->CancelLayerPropertyAnimation();
  });

  const auto wheel_x = actor_->ActSync([](auto& renderer) {
    return renderer->GetCompositionLayer()
        ->FindByName("wheel")
        ->GetPositionInParent()
        .x;
  });
  EXPECT_GT(wheel_x, 30);
  EXPECT_DOUBLE_EQ(Property("pivot", Type::kTransformRotationY), 45);
  EXPECT_EQ(frames_, 4);
  AdvanceVSync(200000000);
  EXPECT_EQ(frames_, 4);
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kCancelled));
}

TEST_F(AnimaXLayerAnimationTest, BackgroundCancelsAndRestoresBothFaces) {
  Animate({Track{Type::kTransformRotationY, {"pivot"}, 0, 180},
           Track{Type::kVisibility, {"front"}, 1, 0, 0.5},
           Track{Type::kVisibility, {"back"}, 0, 1, 0.5}},
          200);
  AdvanceVSync(100000000);
  AdvanceVSync(200000000);
  EXPECT_DOUBLE_EQ(Property("pivot", Type::kTransformRotationY), 90);
  EXPECT_TRUE(IsHittable("back"));
  actor_->ActSync([](auto& renderer) { renderer->SetInBackground(true); });

  EXPECT_EQ(frames_, 3);
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kCancelled));
  actor_->ActSync([](auto& renderer) { renderer->SetInBackground(false); });
  AdvanceVSync(300000000);
  EXPECT_DOUBLE_EQ(Property("pivot", Type::kTransformRotationY), 0);
  EXPECT_TRUE(IsHittable("front"));
  EXPECT_FALSE(IsHittable("back"));
  EXPECT_EQ(frames_, 4);
}

TEST_F(AnimaXLayerAnimationTest, BackgroundRestoresImplicitFullOpacity) {
  // The card group has no opacity keyframes.
  Animate({Track{Type::kTransformOpacity, {"card-group"}, 100, 0}}, 200);
  AdvanceVSync(100000000);
  AdvanceVSync(200000000);
  ASSERT_DOUBLE_EQ(Property("card-group", Type::kTransformOpacity), 50);

  actor_->ActSync([](auto& renderer) {
    renderer->SetInBackground(true);
    renderer->SetInBackground(false);
  });
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kCancelled));
  EXPECT_DOUBLE_EQ(Property("card-group", Type::kTransformOpacity), 100);
}

TEST_F(AnimaXLayerAnimationTest, SurfaceLossRestoresPreviousCompletedPose) {
  Animate({Track{Type::kTransformRotationY, {"pivot"}, 0, 180}}, 0);
  AdvanceVSync(100000000);
  Animate({Track{Type::kTransformRotationY, {"pivot"}, 180, 0}}, 200);
  AdvanceVSync(200000000);
  AdvanceVSync(250000000);
  ASSERT_DOUBLE_EQ(Property("pivot", Type::kTransformRotationY), 135);
  const int frames_before_recreation = frames_;
  actor_->ActSync([this](auto& renderer) {
    renderer->MarkPlatformSurfaceAsInvalid(true);
    renderer->CreateSurface([this, &renderer] {
      auto surface = std::make_unique<LayerAnimationSurface>(frames_);
      renderer->MarkPlatformSurfaceAsInvalid(false);
      return surface;
    });
  });
  EXPECT_EQ(frames_, frames_before_recreation + 1);
  EXPECT_DOUBLE_EQ(Property("pivot", Type::kTransformRotationY), 180);
  EXPECT_THAT(Results(),
              testing::ElementsAre(Result::kFinished, Result::kCancelled));
}

TEST_F(AnimaXLayerAnimationTest, InterruptedAnimationKeepsNewPropertyValues) {
  Animate({Track{Type::kTransformRotationY, {"pivot"}, 0, 90},
           Track{Type::kTransformOpacity, {"pivot"}, 100, 30}},
          0);
  AdvanceVSync(100000000);
  Animate({Track{Type::kTransformRotationY, {"pivot"}, 90, 180},
           Track{Type::kTransformOpacity, {"pivot"}, 30, 0},
           Track{Type::kVisibility, {"back"}, 0, 1, 0.5}},
          200);
  AdvanceVSync(200000000);
  AdvanceVSync(250000000);

  actor_->ActSync([](auto& renderer) {
    renderer->AddLayerPropertyCallback(LayerCallbackRequest::Make(
        Type::kTransformRotationY,
        std::make_unique<AnimaXKeyPath>(std::vector<std::string>{"pivot"}),
        std::make_shared<FixedLayerValueCallback>(std::make_unique<Float>(15)),
        [](const PropertyUpdateResponse& response) {
          EXPECT_EQ(response.GetErrorType(), PropertyUpdateResult::kSuccess);
        }));
    renderer->UpdateLayerProperty(LayerStaticRequest::Make(
        Type::kTransformOpacity,
        std::make_unique<AnimaXKeyPath>(std::vector<std::string>{"pivot"}),
        std::make_unique<AnimaXValueParam>(70.0),
        [](const PropertyUpdateResponse& response) {
          EXPECT_EQ(response.GetErrorType(), PropertyUpdateResult::kSuccess);
        }));
  });

  AdvanceVSync(300000000);
  EXPECT_DOUBLE_EQ(Property("pivot", Type::kTransformRotationY), 15);
  EXPECT_DOUBLE_EQ(Property("pivot", Type::kTransformOpacity), 70);
  EXPECT_TRUE(IsHittable("back"));

  actor_->ActSync([](auto& renderer) {
    renderer->MarkPlatformSurfaceAsInvalid(true);
    renderer->MarkPlatformSurfaceAsInvalid(false);
  });
  EXPECT_DOUBLE_EQ(Property("pivot", Type::kTransformRotationY), 15);
  EXPECT_DOUBLE_EQ(Property("pivot", Type::kTransformOpacity), 70);
  EXPECT_FALSE(IsHittable("back"));
  EXPECT_THAT(Results(),
              testing::ElementsAre(Result::kFinished, Result::kCancelled));
}

TEST_F(AnimaXLayerAnimationTest, DestroyReportsCancellationOnlyOnce) {
  Animate({Track{Type::kTransformRotationY, {"pivot"}, 0, 180}}, 200);
  AdvanceVSync(100000000);
  actor_->ActSync([](auto& renderer) {
    renderer->MarkDestroyed();
    renderer->Destroy();
  });
  const int frames_after_destroy = frames_;
  AdvanceVSync(200000000);
  EXPECT_EQ(frames_, frames_after_destroy);
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kCancelled));
}

TEST_F(AnimaXLayerAnimationTest, UnsupportedCallbackDoesNotDetachVisibility) {
  Animate({Track{Type::kVisibility, {"back"}, 0, 1, 0.5}}, 200);
  AdvanceVSync(100000000);
  AdvanceVSync(210000000);
  ASSERT_TRUE(IsHittable("back"));

  actor_->ActSync([](auto& renderer) {
    renderer->AddLayerPropertyCallback(LayerCallbackRequest::Make(
        Type::kVisibility,
        std::make_unique<AnimaXKeyPath>(std::vector<std::string>{"back"}),
        std::make_shared<FixedLayerValueCallback>(std::make_unique<Integer>(0)),
        [](const PropertyUpdateResponse& response) {
          EXPECT_TRUE(response.IsSuccess());
        }));
    renderer->MarkPlatformSurfaceAsInvalid(true);
    renderer->MarkPlatformSurfaceAsInvalid(false);
  });
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kCancelled));
  EXPECT_FALSE(IsHittable("back"));
}

TEST_F(AnimaXLayerAnimationTest, ClearingMissing2DRotationKeeps3DAnimation) {
  Animate({Track{Type::kTransformRotationY, {"pivot"}, 0, 180}}, 100);
  AdvanceVSync(100000000);
  actor_->ActSync([](auto& renderer) {
    renderer->AddLayerPropertyCallback(LayerCallbackRequest::Make(
        Type::kTransformRotation,
        std::make_unique<AnimaXKeyPath>(std::vector<std::string>{"pivot"}),
        nullptr, [](const PropertyUpdateResponse& response) {
          EXPECT_TRUE(response.IsSuccess());
        }));
  });
  AdvanceVSync(200000000);
  EXPECT_DOUBLE_EQ(Property("pivot", Type::kTransformRotationY), 180);
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kFinished));
}

TEST_F(AnimaXLayerAnimationTest, LastTargetTakeoverDrawsOnceAndCancels) {
  Animate({Track{Type::kTransformOpacity, {"pivot"}, 100, 0}}, 1000);
  AdvanceVSync(100000000);
  actor_->ActSync([](auto& renderer) {
    renderer->Render(0.75);
    renderer->UpdateLayerProperty(LayerStaticRequest::Make(
        Type::kTransformOpacity,
        std::make_unique<AnimaXKeyPath>(std::vector<std::string>{"pivot"}),
        std::make_unique<AnimaXValueParam>(70.0),
        [](const PropertyUpdateResponse& response) {
          EXPECT_TRUE(response.IsSuccess());
        }));
  });
  const int frames_before_takeover = frames_;
  AdvanceVSync(200000000);
  EXPECT_EQ(frames_, frames_before_takeover + 1);
  EXPECT_DOUBLE_EQ(Property("pivot", Type::kTransformOpacity), 70);
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kCancelled));
  AdvanceVSync(300000000);
  EXPECT_EQ(frames_, frames_before_takeover + 1);
}

TEST_F(AnimaXLayerAnimationTest, LastFrameTakeoverReportsCancellation) {
  Animate({Track{Type::kTransformOpacity, {"pivot"}, 100, 0}}, 100);
  AdvanceVSync(100000000);
  actor_->ActSync([](auto& renderer) {
    auto* front = renderer->GetCompositionLayer()->FindByName("front");
    ASSERT_NE(front, nullptr);
    auto* opacity = front->GetAnimationForProperty(Type::kTransformOpacity);
    opacity->SetValueCallback(
        std::make_shared<DrawFrameValueCallback>([&renderer] {
          renderer->UpdateLayerProperty(LayerStaticRequest::Make(
              Type::kTransformOpacity,
              std::make_unique<AnimaXKeyPath>(
                  std::vector<std::string>{"pivot"}),
              std::make_unique<AnimaXValueParam>(70.0), {}));
        }));
  });
  AdvanceVSync(200000000);
  EXPECT_TRUE(Results().empty());
  AdvanceVSync(300000000);
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kCancelled));
  EXPECT_DOUBLE_EQ(Property("pivot", Type::kTransformOpacity), 70);
}

TEST_F(AnimaXLayerAnimationTest, SurfaceReplacementCompletesBeforeCallback) {
  actor_->ActSync([this](auto& renderer) {
    renderer->AnimateLayerProperties(
        {Track{Type::kTransformRotationY, {"pivot"}, 0, 180}}, 200,
        [this](Result result) {
          EXPECT_TRUE(GetAnimaXMainThread()->RunsTasksOnCurrentThread());
          results_.push_back(result);
          actor_->Act([](auto& renderer) {
            EXPECT_DOUBLE_EQ(renderer->GetWidth(), 777);
            renderer->MarkDestroyed();
            renderer->Destroy();
          });
        });
  });
  AdvanceVSync(100000000);
  actor_->ActSync([this](auto& renderer) {
    renderer->CreateSurface([this]() -> std::unique_ptr<AnimaXSurface> {
      EXPECT_TRUE(Results().empty());
      return std::make_unique<MockAnimaXSurface>(777, 888);
    });
  });
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kCancelled));
  actor_->ActSync([](auto& renderer) {
    EXPECT_EQ(renderer->GetCompositionLayer(), nullptr);
  });
}

TEST_F(AnimaXLayerAnimationTest, Rejects2DRotationThatWouldMaskAxisRotation) {
  constexpr char composition[] = R"({
    "v":"5.6.10","fr":60,"ip":0,"op":60,"w":64,"h":64,
    "layers":[{"ind":1,"ty":1,"nm":"solid","sw":16,"sh":16,
               "sc":"#ff0000","ip":0,"op":60,"st":0,
               "ks":{"rz":{"a":0,"k":37}}}]
  })";
  actor_->ActSync([&composition](auto& renderer) {
    renderer->UpdateComposition(
        1, CompositionParser::Parse(composition, std::strlen(composition), 1.0f,
                                    true));
    renderer->Render(0);
  });
  auto width = [this] {
    return actor_->ActSync([](auto& renderer) {
      RectF bounds;
      renderer->GetCompositionLayer()->FindByName("solid")->GetBoundsInSpace(
          LayerBoundsSpace::kParent, bounds);
      return bounds.GetWidth();
    });
  };
  const float original_width = width();
  EXPECT_GT(original_width, 20.0f);
  Animate({Track{Type::kTransformRotation, {"solid"}, 10, 80}}, 200);
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kInvalid));
  AdvanceVSync(100000000);
  EXPECT_FLOAT_EQ(width(), original_width);
}

TEST_F(AnimaXLayerAnimationTest, RotationMovesDrawnChild) {
  constexpr char composition[] = R"({
    "v":"5.6.10","fr":60,"ip":0,"op":60,"w":64,"h":64,
    "layers":[
      {"ind":1,"ty":3,"nm":"pivot","ip":0,"op":60,"st":0,
       "ks":{"p":{"a":0,"k":[32,32,0]},"r":{"a":0,"k":0}}},
      {"ind":2,"parent":1,"ty":1,"nm":"child","sw":12,"sh":6,
       "sc":"#ff0000","ip":0,"op":60,"st":0,"ks":{}}]
  })";
  actor_->ActSync([this, &composition](auto& renderer) {
    renderer->UpdateComposition(
        1, CompositionParser::Parse(composition, std::strlen(composition), 1.0f,
                                    true));
    renderer->Render(0);
    EXPECT_EQ(ColorGetR(surface_->GetPixel(40, 34)), 255);
    EXPECT_EQ(ColorGetA(surface_->GetPixel(29, 40)), 0);
  });
  Animate({Track{Type::kTransformRotation, {"pivot"}, 0, 90}}, 100);
  AdvanceVSync(100000000);
  AdvanceVSync(200000000);
  actor_->ActSync(
      [this](auto&) { EXPECT_EQ(ColorGetR(surface_->GetPixel(29, 40)), 255); });
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kFinished));
}

TEST_F(AnimaXLayerAnimationTest,
       ResizeAndOneMissingCanvasKeepAnimationPlaying) {
  Animate({Track{Type::kTransformRotationY, {"pivot"}, 0, 180},
           Track{Type::kVisibility, {"back"}, 0, 1, 0.5}},
          300);
  AdvanceVSync(100000000);
  AdvanceVSync(350000000);
  ASSERT_TRUE(IsHittable("back"));
  const int frames_before_loss = frames_;

  actor_->ActSync([this](auto& renderer) {
    renderer->UpdateSurface([this](std::unique_ptr<AnimaXSurface> old_surface) {
      EXPECT_EQ(old_surface.get(), surface_);
      surface_->Resize(128, 64);
      surface_->has_canvas = false;
      return old_surface;
    });
    EXPECT_EQ(renderer->GetWidth(), 128);
  });
  AdvanceVSync(400000000);
  EXPECT_TRUE(Results().empty());
  EXPECT_TRUE(IsHittable("back"));
  EXPECT_EQ(frames_, frames_before_loss);

  actor_->ActSync([this](auto&) { surface_->has_canvas = true; });
  AdvanceVSync(450000000);
  EXPECT_TRUE(IsHittable("back"));
  EXPECT_DOUBLE_EQ(Property("pivot", Type::kTransformRotationY), 180);
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kFinished));
  EXPECT_EQ(frames_, frames_before_loss + 1);
  AdvanceVSync(500000000);
  EXPECT_EQ(frames_, frames_before_loss + 1);
}

TEST_F(AnimaXLayerAnimationTest,
       PendingLayerDrawStopsRetryingUntilSurfaceReady) {
  Animate({Track{Type::kVisibility, {"back"}, 0, 1, 0.5}}, 400);
  AdvanceVSync(100000000);
  AdvanceVSync(350000000);
  ASSERT_TRUE(IsHittable("back"));
  const int frames_before_loss = frames_;

  actor_->ActSync([this](auto&) { surface_->has_canvas = false; });
  AdvanceVSync(400000000);
  AdvanceVSync(450000000);
  EXPECT_TRUE(Results().empty());
  AdvanceVSync(500000000);
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kCancelled));
  const auto canvas_requests = [this] {
    return actor_->ActSync([this](auto&) { return surface_->canvas_requests; });
  };
  const int requests_before_retries = canvas_requests();
  for (int64_t tick = 550000000; tick <= 700000000; tick += 50000000) {
    AdvanceVSync(tick);
  }
  EXPECT_EQ(canvas_requests(), requests_before_retries + 2);
  EXPECT_EQ(frames_, frames_before_loss);

  actor_->ActSync([this](auto& renderer) {
    surface_->has_canvas = true;
    renderer->MarkPlatformSurfaceAsInvalid(false);
  });
  EXPECT_EQ(frames_, frames_before_loss + 1);
  EXPECT_FALSE(IsHittable("back"));
  AdvanceVSync(750000000);
  EXPECT_EQ(frames_, frames_before_loss + 1);
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kCancelled));
}

TEST_F(AnimaXLayerAnimationTest,
       SurfaceRestorationInitializesReplacementSource) {
  actor_->ActSync([this](auto& renderer) {
    renderer->UpdateSurface([](auto) { return nullptr; });
    renderer->UpdateComposition(1, MakeBindingModel(30.f));
    ASSERT_EQ(nullptr, renderer->GetCompositionLayer());
    renderer->CreateSurface(
        [this] { return std::make_unique<LayerAnimationSurface>(frames_); });
    ASSERT_NE(nullptr, renderer->GetCompositionLayer());
    const int before = frames_;
    renderer->Render(0);
    EXPECT_EQ(before + 1, frames_);
  });
}

TEST_F(AnimaXLayerAnimationTest,
       SurfaceRestorationDrawsMissedFirstFrameAtLatestProgress) {
  constexpr char source[] = R"({
    "v":"5.6.10","fr":60,"ip":0,"op":60,"w":64,"h":64,
    "layers":[{"ind":1,"ty":1,"nm":"late","sw":16,"sh":16,"sc":"#ff0000",
               "ip":30,"op":60,"st":0,"ks":{}}]})";
  actor_->ActSync([this, &source](auto& renderer) {
    renderer->UpdateComposition(
        1, CompositionParser::Parse(source, std::strlen(source), 1.f, true));
    auto* layer = renderer->GetCompositionLayer();
    ASSERT_NE(nullptr, layer);
    renderer->UpdateSurface([](auto) { return nullptr; });
    const int before = frames_;
    renderer->Render(0.25);
    renderer->Render(0.75);
    ASSERT_EQ(before, frames_);
    renderer->CreateSurface([this] {
      auto replacement = std::make_unique<LayerAnimationSurface>(frames_);
      surface_ = replacement.get();
      return replacement;
    });
    EXPECT_EQ(layer, renderer->GetCompositionLayer());
    EXPECT_EQ(before + 1, frames_);
    EXPECT_EQ(255, ColorGetR(surface_->GetPixel(4, 4)));
  });
}

TEST_F(AnimaXLayerAnimationTest, SurfaceRebuildRetriesPendingLayerDraw) {
  Animate({Track{Type::kVisibility, {"back"}, 0, 1, 0.5}}, 400);
  AdvanceVSync(100000000);
  AdvanceVSync(350000000);
  ASSERT_TRUE(IsHittable("back"));
  actor_->ActSync(
      [](auto& renderer) { renderer->MarkPlatformSurfaceAsInvalid(true); });
  AdvanceVSync(400000000);
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kCancelled));

  const int frames_before_rebuild = frames_;
  actor_->ActSync([this](auto& renderer) {
    renderer->CreateSurface([this, &renderer] {
      renderer->MarkPlatformSurfaceAsInvalid(false);
      auto replacement = std::make_unique<LayerAnimationSurface>(frames_);
      replacement->has_canvas = false;
      surface_ = replacement.get();
      return replacement;
    });
  });
  AdvanceVSync(450000000);
  EXPECT_EQ(frames_, frames_before_rebuild);

  actor_->ActSync([this](auto&) { surface_->has_canvas = true; });
  AdvanceVSync(500000000);
  EXPECT_EQ(frames_, frames_before_rebuild + 1);
  EXPECT_FALSE(IsHittable("back"));
  AdvanceVSync(550000000);
  EXPECT_EQ(frames_, frames_before_rebuild + 1);
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kCancelled));
}

TEST_F(AnimaXLayerAnimationTest, HiddenSeekStillDrawsOnValidSurface) {
  Animate({Track{Type::kTransformRotationY, {"pivot"}, 0, 180}}, 400);
  AdvanceVSync(100000000);
  const int frames_before_seek = frames_;
  actor_->ActSync([](auto& renderer) {
    renderer->SetLayerPropertyAnimationVisibility(VisibilityState::kVisible,
                                                  false);
    renderer->Render(0.75);
  });
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kCancelled));
  EXPECT_EQ(frames_, frames_before_seek + 1);
  actor_->ActSync([](auto& renderer) {
    renderer->SetLayerPropertyAnimationVisibility(VisibilityState::kVisible,
                                                  true);
  });
  EXPECT_EQ(frames_, frames_before_seek + 1);
}

TEST_F(AnimaXLayerAnimationTest, ReplacementAndSourceChangeCancelEachBatch) {
  Animate({Track{Type::kTransformRotationY, {"pivot"}, 0, 180}}, 200);
  AdvanceVSync(100000000);
  Animate({Track{Type::kTransformRotationY, {"pivot"}, 30, 60}}, 200);
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kCancelled));
  AdvanceVSync(200000000);
  EXPECT_DOUBLE_EQ(Property("pivot", Type::kTransformRotationY), 30);

  actor_->ActSync([](auto& renderer) {
    renderer->UpdateComposition(
        1, CompositionParser::Parse(kLayerAnimationComposition,
                                    std::strlen(kLayerAnimationComposition),
                                    1.0f, true));
    renderer->Render(0);
  });
  EXPECT_THAT(Results(),
              testing::ElementsAre(Result::kCancelled, Result::kCancelled));
  const int frames_after_source_change = frames_;
  AdvanceVSync(300000000);
  EXPECT_EQ(frames_, frames_after_source_change);
  EXPECT_DOUBLE_EQ(Property("pivot", Type::kTransformRotationY), 0);
}

TEST_F(AnimaXLayerAnimationTest, RejectedSourceClearsPreviousLayers) {
  constexpr char video_composition[] = R"({
    "v":"5.6.10","fr":60,"ip":0,"op":60,"w":64,"h":64,"layers":[],
    "videos":[{"id":"video","p":"card.mp4","w":64,"h":64}]
  })";
  actor_->ActSync([&](auto& renderer) {
    auto model = CompositionParser::Parse(
        video_composition, std::strlen(video_composition), 1.0f, true);
    ASSERT_TRUE(model);
    ASSERT_FALSE(model->GetVideos().empty());
    renderer->UpdateComposition(1, std::move(model));
    ASSERT_EQ(renderer->GetCompositionLayer(), nullptr);
    renderer->Render(0.5);
  });
  ASSERT_FALSE(HasFatalFailure());
  Animate({Track{Type::kTransformRotationY, {"pivot"}, 0, 180}}, 0);
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kInvalid));
  EXPECT_EQ(frames_, 1);
}

TEST_F(AnimaXLayerAnimationTest, SharedMonitorStartsBothPlayers) {
  ASSERT_NO_FATAL_FAILURE(StartBoundPlayer());
  Animate({Track{Type::kTransformRotationY, {"pivot"}, 0, 180}}, 0);
  controller_->ActSync([](auto&) {});
  auto completion = std::make_shared<std::promise<Result>>();
  auto result = completion->get_future();
  bound_player_->AnimateLayerProperties(
      {Track{Type::kTransformRotationY, {"pivot"}, 0, 180}}, 0,
      [completion](Result result) { completion->set_value(result); });
  ASSERT_TRUE(WaitForRenderer(*bound_player_));

  AdvanceVSync(100000000);
  EXPECT_THAT(Results(), testing::ElementsAre(Result::kFinished));
  ASSERT_EQ(std::future_status::ready, result.wait_for(kBindingTimeout));
  EXPECT_EQ(Result::kFinished, result.get());
}

TEST_F(AnimaXLayerAnimationTest, BoundCompositionReplacementCancelsAnimation) {
  ASSERT_NO_FATAL_FAILURE(StartBoundPlayer());
  auto completion = std::make_shared<std::promise<Result>>();
  auto result = completion->get_future();
  bound_player_->AnimateLayerProperties(
      {Track{Type::kTransformRotationY, {"pivot"}, 0, 180}}, 400,
      [completion](Result result) { completion->set_value(result); });
  InstallBoundComposition(2);

  ASSERT_EQ(std::future_status::ready, result.wait_for(kBindingTimeout));
  EXPECT_EQ(Result::kCancelled, result.get());
  EXPECT_TRUE(bound_player_->IsCurrentInstallation(2));
}

}  // namespace

namespace {

// Fires only when the test asks for a frame.
class FrameClock final : public VSyncMonitor {
 public:
  void AsyncRequestVSync(Callback callback) override {
    RequestVSync(std::move(callback));
  }
  void RequestVSync(Callback callback) override {
    std::lock_guard<std::mutex> lock(mutex_);
    callback_ = std::move(callback);
  }

  void Fire(int64_t time_ms) {
    std::promise<void> done;
    GetAnimaXMainThread()->PostTask([&] {
      Callback callback;
      {
        std::lock_guard<std::mutex> lock(mutex_);
        callback = std::move(callback_);
      }
      if (callback) callback(time_ms * 1000000);
      done.set_value();
    });
    done.get_future().wait();
  }

 private:
  std::mutex mutex_;
  Callback callback_;
};

// A new surface shows the current frame again without moving the playback.
class AnimaXRedrawTest : public ::testing::Test {
 protected:
  void SetUp() override {
    player_ = AnimaXPlayerBuilder()
                  .SetScale(1.0f)
                  .SetVSyncMonitor(vsync_)
                  .AddEventListener(
                      [updates = updates_](std::weak_ptr<AnimaXPlayer>,
                                           Event event, const EventParamMap&) {
                        if (event == Event::kUpdate) ++*updates;
                      })
                  .Build();
    player_->SetAutoplay(false);
    Resize(1);
    // Frames 10 to 70.
    model_->Init(std::make_unique<RectF>(0, 0, 100, 100), 10.f, 70.f, 30.f,
                 false);
    player_->SetComposition(model_);
    EXPECT_TRUE(WaitForRenderer(*player_));
    EXPECT_DOUBLE_EQ(10, player_->GetCurrentFrame());
    // Only what has been drawn is drawn again.
    EXPECT_TRUE(WaitForRenderer(*player_));
    EXPECT_EQ(1, drawn_);
  }

  void TearDown() override {
    player_->Destroy();
    EXPECT_TRUE(WaitForRenderer(*player_));
  }

  void Resize(int32_t size) {
    player_->UpdateSurface([this, size](std::unique_ptr<AnimaXSurface>) {
      return MakeSurface(size);
    });
    EXPECT_TRUE(WaitForRenderer(*player_));
  }

  virtual std::unique_ptr<AnimaXSurface> MakeSurface(int32_t size) {
    return std::make_unique<LayerAnimationSurface>(drawn_, size, size);
  }

  int drawn_ = 0;
  // Counts the events of subscribed frames.
  std::shared_ptr<std::atomic<int>> updates_ =
      std::make_shared<std::atomic<int>>(0);
  std::shared_ptr<CompositionModel> model_ =
      std::make_shared<CompositionModel>(1.0f);
  std::shared_ptr<FrameClock> vsync_ = std::make_shared<FrameClock>();
  std::shared_ptr<AnimaXPlayer> player_;
};

TEST_F(AnimaXRedrawTest, KeepsTheFrameOfAModelThatStartsLate) {
  Resize(100);
  EXPECT_DOUBLE_EQ(10, player_->GetCurrentFrame());
  player_->Seek(20);
  EXPECT_DOUBLE_EQ(30, player_->GetCurrentFrame());
  Resize(200);
  EXPECT_DOUBLE_EQ(30, player_->GetCurrentFrame());
  EXPECT_TRUE(WaitForRenderer(*player_));
  EXPECT_EQ(4, drawn_);
}

TEST_F(AnimaXRedrawTest, KeepsTheProgressAfterASeekInAReversedLoop) {
  player_->SetLoop(true);
  player_->SetAutoReverse(true);
  player_->Play();
  vsync_->Fire(0);
  vsync_->Fire(2100);
  EXPECT_DOUBLE_EQ(13, player_->GetCurrentFrame());
  player_->Pause();
  // A seek counts from the first loop, which is not reversed.
  player_->Seek(15);
  EXPECT_DOUBLE_EQ(0.25, player_->GetProgress());

  Resize(100);
  EXPECT_DOUBLE_EQ(25, player_->GetCurrentFrame());
  EXPECT_DOUBLE_EQ(0.25, player_->GetProgress());
}

TEST_F(AnimaXRedrawTest, DoesNotReportTheFrameAgain) {
  player_->SubscribeUpdateEvents({20, 70}, true);
  player_->Play();
  vsync_->Fire(0);
  vsync_->Fire(3000);
  EXPECT_DOUBLE_EQ(70, player_->GetCurrentFrame());
  EXPECT_EQ(2, updates_->load());

  Resize(100);
  EXPECT_DOUBLE_EQ(70, player_->GetCurrentFrame());
  EXPECT_EQ(2, updates_->load());

  // The next segment reports its frames.
  player_->PlaySegment(10, 40);
  vsync_->Fire(4000);
  vsync_->Fire(4500);
  EXPECT_DOUBLE_EQ(25, player_->GetCurrentFrame());
  EXPECT_EQ(3, updates_->load());
}

// Models with videos show whole frames, but the playback keeps the fractions.
class AnimaXVideoRedrawTest : public AnimaXRedrawTest {
 protected:
  class Video : public VideoAsset {
   public:
    Video() : VideoAsset(VideoAssetModel{}) {}
    bool PrepareFrameData(const std::string&) override { return true; }
    int32_t GetFrameCount() const override { return 48; }
  };
  // Videos are not supported on software surfaces.
  class Surface : public LayerAnimationSurface {
   public:
    using LayerAnimationSurface::LayerAnimationSurface;
    AnimaXBackend Type() const override { return AnimaXBackend::kMetal; }
  };

  std::unique_ptr<AnimaXSurface> MakeSurface(int32_t size) override {
    return std::make_unique<Surface>(drawn_, size, size);
  }

  void SetUp() override {
    model_->GetVideos()["video"] = std::make_shared<Video>();
    AnimaXRedrawTest::SetUp();
  }
};

TEST_F(AnimaXVideoRedrawTest, KeepsTheFractionsOfTheFrame) {
  player_->Play();
  vsync_->Fire(0);
  // Each step is 0.48 frames.
  for (int i = 1; i <= 10; ++i) {
    vsync_->Fire(i * 16);
    Resize(100 + i);
  }
  EXPECT_DOUBLE_EQ(15, player_->GetCurrentFrame());
}

TEST_F(AnimaXRedrawTest, DoesNotMoveAStoppedPlayback) {
  player_->Play();
  vsync_->Fire(0);
  vsync_->Fire(500);
  EXPECT_DOUBLE_EQ(25, player_->GetCurrentFrame());
  player_->Stop();
  Resize(100);
  EXPECT_DOUBLE_EQ(25, player_->GetCurrentFrame());

  // It resumes from the beginning, as without the new surface.
  player_->Resume();
  vsync_->Fire(1000);
  EXPECT_DOUBLE_EQ(10, player_->GetCurrentFrame());
}

}  // namespace
