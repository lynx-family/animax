// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/video/video_player_service.h"

#include <memory>

#include "gtest/gtest.h"

using namespace lynx::animax;

namespace {

class MockVideoShader : public VideoShader {
 public:
  bool Valid() override { return true; }

  void Init(int32_t w, int32_t h, const std::array<float, 4>& rgb_frame,
            const std::array<float, 4>& a_frame) override {}

  void Draw(std::unique_ptr<TextureInfo> texture_info,
            const std::array<float, 16>& transform) override {}

  std::unique_ptr<Image> GetOutputImage(RealContext* context) override {
    return nullptr;
  }
};

class MockVideoPlayerProvider : public VideoPlayerProvider {
 public:
  explicit MockVideoPlayerProvider(std::weak_ptr<VideoAsset> asset)
      : asset_(std::move(asset)) {}
  std::unique_ptr<VideoPlayer> CreateVideoPlayer(
      std::shared_ptr<AnimaXAbility> ability) override {
    return nullptr;
  }

  std::unique_ptr<VideoShader> CreateVideoShader(
      std::shared_ptr<AnimaXAbility> ability) override {
    return std::make_unique<MockVideoShader>();
  }

  bool IsSupported(AnimaXAbility* ability, VideoAsset* asset) override {
    return asset && asset_.lock().get() == asset;
  }

 private:
  std::weak_ptr<VideoAsset> asset_;
};

class MockVideoAsset : public VideoAsset {
 public:
  using VideoAsset::VideoAsset;  // Inherit constructors
  static std::shared_ptr<VideoAsset> Make(VideoAssetModel model) {
    return std::shared_ptr<VideoAsset>(new MockVideoAsset(std::move(model)));
  }

  bool PrepareFrameData(const std::string& video_path) override {
    return false;
  }

  int32_t GetFrameCount() const override { return 240; }
};

TEST(MockVideoPlayerProvider, CreateVideoPlayer) {
  auto ability = std::make_shared<AnimaXAbility>();
  auto asset = MockVideoAsset::Make(VideoAssetModel());

  auto provider_0 =
      VideoPlayerService::GetInstance().GetProvider(ability, asset);
  auto player_0 = provider_0->CreateVideoPlayer(ability);
  auto shader_0 = provider_0->CreateVideoShader(ability);
  EXPECT_EQ(nullptr, player_0);
  EXPECT_EQ(nullptr, shader_0);

  // The service is process-wide; only claim this case's asset, including
  // under test shuffling and repetition.
  static int run = 0;
  const auto key = "mock_provider_" + std::to_string(++run);
  auto provider = std::make_shared<MockVideoPlayerProvider>(asset);
  bool ret = VideoPlayerService::GetInstance().RegisterProvider(key, provider);
  EXPECT_EQ(true, ret);

  ret = VideoPlayerService::GetInstance().RegisterProvider(key, nullptr);
  EXPECT_EQ(false, ret);

  ret = RegisterVideoPlayerProvider(key.c_str(), provider);
  EXPECT_EQ(false, ret);

  auto provider_1 =
      VideoPlayerService::GetInstance().GetProvider(ability, asset);
  auto player_1 = provider_1->CreateVideoPlayer(ability);
  auto shader_1 = provider_1->CreateVideoShader(ability);
  EXPECT_EQ(nullptr, player_1);
  EXPECT_NE(nullptr, shader_1);
}

TEST(AnimaXAbilityTest, DefaultBackendIsOpenGL) {
  AnimaXAbility ability;
  EXPECT_EQ(ability.GetBackend(), ContextBackend::kOpenGL);
}

TEST(AnimaXAbilityTest, SetBackendRoundTripsAllBackends) {
  AnimaXAbility ability;
  for (auto backend : {ContextBackend::kOpenGL, ContextBackend::kVulkan,
                       ContextBackend::kMetal, ContextBackend::kSoftware}) {
    ability.SetBackend(backend);
    EXPECT_EQ(ability.GetBackend(), backend);
  }
}

TEST(AnimaXAbilityTest, IsDownsampleVideoEnabledDefaultsToFalse) {
  AnimaXAbility ability;
  EXPECT_FALSE(ability.IsDownsampleVideoEnabled());
}

// VideoShader::BeginFrame defaults to returning a no-op scope (the GL backend
// keeps its context current). MockVideoShader does not override it, so this
// exercises the base implementation directly.
TEST(VideoShaderDefaultHooks, BeginFrameReturnsReadyScopeByDefault) {
  MockVideoShader shader;
  auto scope = shader.BeginFrame(nullptr, nullptr);
  EXPECT_NE(nullptr, scope);
  EXPECT_TRUE(scope->Ready());
}

}  // namespace
