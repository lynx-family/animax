// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/video/custom/video_shader_yuv.h"

#include <GL/osmesa.h>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

#include "gtest/gtest.h"
#include "src/base/thread/thread_assert.h"
#include "src/render/texture_info_frame_data.h"
#include "src/video/custom/yuv_frame_info.h"

using namespace lynx::animax;

namespace {

// Exposes the output framebuffer so that the composed pixels can be read.
class ReadableVideoShaderYUV : public VideoShaderYUV {
 public:
  GLuint OutputFramebuffer() const { return fbo_; }
};

// With neutral chroma, these limited-range Y values decode to black, gray,
// light gray and white. kYGray decodes to kGray and kYLightGray to kLightGray
// in every RGB channel.
constexpr uint8_t kYBlack = 16;
constexpr uint8_t kYGray = 126;
constexpr uint8_t kYLightGray = 180;
constexpr uint8_t kYWhite = 235;
constexpr uint8_t kChromaNeutral = 128;
constexpr uint8_t kGray = 128;
constexpr uint8_t kLightGray = 191;

constexpr int32_t kOutputWidth = 2;
constexpr int32_t kOutputHeight = 1;

// A 4x1 I444 frame whose left half and right half each hold one Y value.
std::shared_ptr<YUVFrameInfo> MakeFrame(uint8_t left_y, uint8_t right_y) {
  auto frame = std::make_shared<YUVFrameInfo>();
  frame->SetWidth(4);
  frame->SetHeight(1);
  frame->SetYUVPixFmt(YUVPixFmt::kYUVPixFmtI444);
  const uint8_t y_plane[] = {left_y, left_y, right_y, right_y};
  const uint8_t chroma[] = {kChromaNeutral, kChromaNeutral, kChromaNeutral,
                            kChromaNeutral};
  for (uint32_t channel = 0; channel < YUVFrameInfo::kYUVChannels; ++channel) {
    frame->SetLineSize(channel, 4);
    frame->UpdateChannelData(channel, channel == 0 ? y_plane : chroma);
  }
  return frame;
}

}  // namespace

class VideoShaderYUVTest : public ::testing::Test {
 protected:
  void SetUp() override {
    previous_thread_ = ThreadAssert::GetCurrent();
    ThreadAssert::Init(ThreadAssert::Type::kGPU);
    context_ = OSMesaCreateContextExt(OSMESA_RGBA, 0, 0, 0, nullptr);
    buffer_ = std::make_unique<uint8_t[]>(4);
    ASSERT_NE(context_, nullptr);
    ASSERT_TRUE(
        OSMesaMakeCurrent(context_, buffer_.get(), GL_UNSIGNED_BYTE, 1, 1));
  }

  void TearDown() override {
    if (context_) {
      OSMesaDestroyContext(context_);
      context_ = nullptr;
    }
    ThreadAssert::Init(previous_thread_);
  }

  // Composes the right half of `frame` as rgb with `a_frame` as alpha, and
  // returns the output RGBA bytes.
  std::vector<uint8_t> Compose(std::shared_ptr<YUVFrameInfo> frame,
                               const std::array<float, 4> &a_frame) {
    ReadableVideoShaderYUV shader;
    shader.Init(kOutputWidth, kOutputHeight, {0.5f, 0.f, 0.5f, 1.f}, a_frame);
    if (!shader.Valid()) {
      ADD_FAILURE() << "The video shader is not valid after Init.";
      return {};
    }
    shader.Draw(
        std::make_unique<TextureInfoFrameData>(std::move(frame), GL_TEXTURE_2D),
        {});

    std::vector<uint8_t> pixels(kOutputWidth * kOutputHeight * 4, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, shader.OutputFramebuffer());
    glReadPixels(0, 0, kOutputWidth, kOutputHeight, GL_RGBA, GL_UNSIGNED_BYTE,
                 pixels.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return pixels;
  }

  OSMesaContext context_ = nullptr;
  std::unique_ptr<uint8_t[]> buffer_;
  ThreadAssert::Type previous_thread_ = ThreadAssert::Type::kUnknown;
};

TEST_F(VideoShaderYUVTest, ComposesAlphaFromAlphaPart) {
  // Alpha on the left, rgb on the right. The output is (min(rgb, a), a).
  struct Input {
    uint8_t alpha_y;
    uint8_t rgb_y;
    uint8_t expected_rgb;
    uint8_t expected_alpha;
  };
  const Input inputs[] = {
      // Gray rgb under light gray alpha: rgb is kept as is.
      {kYLightGray, kYGray, kGray, kLightGray},
      // White rgb over gray alpha: rgb is limited to alpha.
      {kYGray, kYWhite, kGray, kGray},
  };
  for (const auto &input : inputs) {
    SCOPED_TRACE(testing::Message() << "alpha Y " << int(input.alpha_y)
                                    << ", rgb Y " << int(input.rgb_y));
    auto pixels =
        Compose(MakeFrame(input.alpha_y, input.rgb_y), {0.f, 0.f, 0.5f, 1.f});
    ASSERT_EQ(pixels.size(), static_cast<size_t>(kOutputWidth * 4));
    for (int32_t pixel = 0; pixel < kOutputWidth; ++pixel) {
      const uint8_t *rgba = &pixels[pixel * 4];
      EXPECT_NEAR(input.expected_rgb, rgba[0], 1)
          << "pixel " << pixel << " red";
      EXPECT_NEAR(input.expected_rgb, rgba[1], 1)
          << "pixel " << pixel << " green";
      EXPECT_NEAR(input.expected_rgb, rgba[2], 1)
          << "pixel " << pixel << " blue";
      EXPECT_NEAR(input.expected_alpha, rgba[3], 1)
          << "pixel " << pixel << " alpha";
    }
  }
}

TEST_F(VideoShaderYUVTest, DrawsOpaqueWithEmptyAlphaPart) {
  // Black on the left, where an empty alpha part collapses to, and gray rgb on
  // the right. The output keeps the gray rgb and is fully opaque.
  const std::array<float, 4> empty_alpha_parts[] = {
      {0.f, 0.f, 0.f, 0.f},
      {0.f, 0.f, 0.f, 1.f},
      {0.f, 0.f, 0.5f, 0.f},
  };
  for (const auto &a_frame : empty_alpha_parts) {
    SCOPED_TRACE(testing::Message()
                 << "alpha part " << a_frame[2] << "x" << a_frame[3]);
    auto pixels = Compose(MakeFrame(kYBlack, kYGray), a_frame);
    ASSERT_EQ(pixels.size(), static_cast<size_t>(kOutputWidth * 4));
    for (int32_t pixel = 0; pixel < kOutputWidth; ++pixel) {
      const uint8_t *rgba = &pixels[pixel * 4];
      EXPECT_NEAR(kGray, rgba[0], 1) << "pixel " << pixel << " red";
      EXPECT_NEAR(kGray, rgba[1], 1) << "pixel " << pixel << " green";
      EXPECT_NEAR(kGray, rgba[2], 1) << "pixel " << pixel << " blue";
      EXPECT_EQ(255, rgba[3]) << "pixel " << pixel << " alpha";
    }
  }
}
