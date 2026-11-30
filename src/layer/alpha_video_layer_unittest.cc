// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/layer/alpha_video_layer.h"

#include <array>
#include <future>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "include/player/animax_player.h"
#include "include/player/animax_player_builder.h"
#include "skity/graphic/bitmap.hpp"
#include "src/base/thread/task_runner.h"
#include "src/layer/composition_layer.h"
#include "src/parser/composition_parser.h"
#include "src/parser/layer_parser.h"
#include "src/player/animax_player_context.h"
#include "src/render/gpu_context_test_utils.h"
#include "src/render/image_gl.h"
#include "src/render/surface_sw.h"
#include "src/render/vk/context_vk.h"
#include "src/video/video_player_service.h"

namespace lynx {
namespace animax {
namespace {

constexpr char kAssetId[] = "alpha-recovery-test-video";

class PreparedVideo final : public VideoAsset {
 public:
  PreparedVideo() : VideoAsset({{0, 0, 4, 4}, {4, 0, 4, 4}, kAssetId, "", ""}) {
    video_width_ = 8;
    video_height_ = 4;
    frame_rate_ = 30;
    is_valid_ = true;
  }
  bool PrepareFrameData(const std::string&) override { return false; }
  int32_t GetFrameCount() const override { return 60; }
};

struct VideoProbe : AnimaXAbility {
  int images = 0, shaders = 0, players = 0;
  std::weak_ptr<VideoAsset> source;
  int attachments = 0;
  std::vector<int> frames;
};

class OutputImage final : public ImageGL {
 public:
  explicit OutputImage(VideoProbe& probe)
      : ImageGL(MakePixel(), nullptr), probe_(probe) {
    ++probe_.images;
  }
  ~OutputImage() override { --probe_.images; }

 private:
  static std::unique_ptr<Bitmap> MakePixel() {
    static constexpr uint8_t pixel[] = {255, 255, 255, 255};
    return Bitmap::MakeRGBA(1, 1, pixel, nullptr, nullptr);
  }
  VideoProbe& probe_;
};

class CountingShader final : public VideoShader {
 public:
  explicit CountingShader(VideoProbe& p) : probe_(p) { ++probe_.shaders; }
  ~CountingShader() override { --probe_.shaders; }
  bool Valid() override { return true; }
  void Init(int32_t, int32_t, const std::array<float, 4>&,
            const std::array<float, 4>&) override {}
  void Draw(std::unique_ptr<TextureInfo>,
            const std::array<float, 16>&) override {}
  std::unique_ptr<Image> GetOutputImage(RealContext*) override {
    return std::make_unique<OutputImage>(probe_);
  }

 private:
  VideoProbe& probe_;
};

class FrameRecorder final : public VideoPlayer {
 public:
  explicit FrameRecorder(VideoProbe& p) : probe_(p) { ++probe_.players; }
  ~FrameRecorder() override { --probe_.players; }
  std::unique_ptr<TextureInfo> UpdateTexture(int32_t frame) override {
    probe_.frames.push_back(frame);
    return nullptr;
  }
  const std::array<float, 16>& GetTransform() override { return transform_; }
  void AttachAsset(std::shared_ptr<VideoAsset> asset) override {
    EXPECT_EQ(asset, probe_.source.lock());
    ++probe_.attachments;
  }

 private:
  VideoProbe& probe_;
  const std::array<float, 16> transform_{};
};

class RecoveryVideoProvider final : public VideoPlayerProvider {
 public:
  bool IsSupported(AnimaXAbility*, VideoAsset* asset) override {
    return asset && asset->Model().id == kAssetId;
  }
  std::unique_ptr<VideoShader> CreateVideoShader(
      std::shared_ptr<AnimaXAbility> p) override {
    return std::make_unique<CountingShader>(static_cast<VideoProbe&>(*p));
  }
  std::unique_ptr<VideoPlayer> CreateVideoPlayer(
      std::shared_ptr<AnimaXAbility> p) override {
    return std::make_unique<FrameRecorder>(static_cast<VideoProbe&>(*p));
  }
};

TEST(AlphaVideoRecoveryTest,
     NestedVideoAndMatteRetireBeforeDeviceAndReattachAtCurrentFrame) {
  static const bool registered = RegisterVideoPlayerProvider(
      kAssetId, std::make_shared<RecoveryVideoProvider>());
  ASSERT_TRUE(registered);
  auto player = AnimaXPlayerBuilder().Build();
  auto done = std::make_shared<std::promise<void>>();
  auto result = done->get_future();
  auto gpu = GetAnimaXGPUThreadHolder(false);
  gpu->Get()->PostTask([player, done] {
    // Keep the completion signal outside the assertions so a failed
    // precondition does not turn into a timeout.
    [&] {
      constexpr char json[] = R"({"fr":30,"ip":0,"op":60,"w":4,"h":4,
        "layers":[{"ty":0,"ind":1,"refId":"nested","w":4,"h":4,"ks":{},"ip":0,"op":60}],
        "assets":[{"id":"nested","layers":[
          {"ty":1009,"ind":1,"refId":"alpha-recovery-test-video","ks":{},"ip":0,"op":60},
          {"ty":1009,"ind":2,"tt":1,"refId":"alpha-recovery-test-video","ks":{},"ip":0,"op":60}
        ]}]})";
      auto model = CompositionParser::Parse(json, sizeof(json) - 1, 1.f);
      ASSERT_TRUE(model);
      auto probe = std::make_shared<VideoProbe>();
      probe->source = model->GetVideos()[kAssetId] =
          std::make_shared<PreparedVideo>();
      auto context = std::make_shared<AnimaXPlayerContext>();
      context->weak_ability = probe;
      context->weak_player = player;
      auto root_model = LayerParser::Parse(*model);
      CompositionLayer root(*root_model, *model);
      root.SetPlayerContext(context);
      root.SetLayerModels(model->GetLayers());
      root.Init();
      SurfaceSW surface(std::make_unique<skity::Bitmap>(4, 4));
      Matrix matrix;
      root.SetProgress(.25f);
      root.Draw(*surface.GetCanvas(), matrix, 255);
      EXPECT_THAT(probe->frames, ::testing::ElementsAre(15, 15));
      ASSERT_EQ(probe->images, 2);

      bool destroyed = false;
      ContextVk cache([&] {
        return std::shared_ptr<skity::GPUContext>(
            new MockGPUContext, [&](skity::GPUContext* ctx) {
              EXPECT_EQ(probe->images, 0);
              EXPECT_EQ(probe->shaders, 0);
              EXPECT_EQ(probe->players, 0);
              delete ctx;
              destroyed = true;
            });
      });
      auto* old = cache.GetGPUContext().get();
      cache.AddInvalidationCallback(old, cache.Generation(), [&] {
        root.ResetRenderEnvironment();
        root.ResetRenderEnvironment();
        EXPECT_EQ(probe->attachments, 2);
      });
      cache.Invalidate(old, cache.Generation());
      ASSERT_TRUE(destroyed);
      ASSERT_TRUE(model->GetVideos().at(kAssetId)->IsValid());
      root.SetProgress(.75f);
      root.Draw(*surface.GetCanvas(), matrix, 255);
      root.Draw(*surface.GetCanvas(), matrix, 255);
      EXPECT_EQ(probe->attachments, 4);
      EXPECT_EQ(probe->images, 2);
      EXPECT_EQ(probe->players, 2);
      EXPECT_EQ(probe->shaders, 2);
      EXPECT_THAT(probe->frames,
                  ::testing::ElementsAre(15, 15, 45, 45, 45, 45));
    }();
    done->set_value();
  });
  EXPECT_EQ(result.wait_for(std::chrono::seconds(5)),
            std::future_status::ready);
  player->Destroy();
}

}  // namespace
}  // namespace animax
}  // namespace lynx
