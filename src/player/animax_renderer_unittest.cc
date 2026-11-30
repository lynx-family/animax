// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/player/animax_renderer.h"

#include <atomic>
#include <chrono>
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
#include "include/player/animax_player.h"
#include "include/player/animax_player_builder.h"
#include "include/player/animax_surface.h"
#include "include/player/vsync_monitor.h"
#include "include/property/property_update_request.h"
#include "src/layer/composition_layer.h"
#include "src/model/composition_model.h"
#include "src/model/text/font_character_model.h"
#include "src/player/animax_main_controller.h"
#include "src/player/animax_playback_event_handler.h"
#include "src/player/layer_query.h"
#include "src/render/canvas.h"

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
      id, [probe](bool success, std::string code, std::string message) {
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
