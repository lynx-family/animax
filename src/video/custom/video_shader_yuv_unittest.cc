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

// A 4x1 I444 frame filled with one color.
std::shared_ptr<YUVFrameInfo> MakeColorFrame(
    const std::array<uint8_t, 3> &yuv) {
  auto frame = std::make_shared<YUVFrameInfo>();
  frame->SetWidth(4);
  frame->SetHeight(1);
  frame->SetYUVPixFmt(YUVPixFmt::kYUVPixFmtI444);
  for (uint32_t channel = 0; channel < YUVFrameInfo::kYUVChannels; ++channel) {
    const uint8_t plane[] = {yuv[channel], yuv[channel], yuv[channel],
                             yuv[channel]};
    frame->SetLineSize(channel, 4);
    frame->UpdateChannelData(channel, plane);
  }
  return frame;
}

// The rows of this frame are 6 bytes, which is not a multiple of the default
// 4-byte unpack alignment.
constexpr int32_t kUnalignedWidth = 6;
constexpr int32_t kUnalignedHeight = 2;

// A 6x2 I444 frame. Every row is black, four gray pixels, black, so the
// expected output does not depend on how the frame is flipped.
std::shared_ptr<YUVFrameInfo> MakeUnalignedFrame() {
  auto frame = std::make_shared<YUVFrameInfo>();
  frame->SetWidth(kUnalignedWidth);
  frame->SetHeight(kUnalignedHeight);
  frame->SetYUVPixFmt(YUVPixFmt::kYUVPixFmtI444);
  std::vector<uint8_t> y_plane;
  for (int32_t row = 0; row < kUnalignedHeight; ++row) {
    y_plane.insert(y_plane.end(),
                   {kYBlack, kYGray, kYGray, kYGray, kYGray, kYBlack});
  }
  const std::vector<uint8_t> chroma(kUnalignedWidth * kUnalignedHeight,
                                    kChromaNeutral);
  for (uint32_t channel = 0; channel < YUVFrameInfo::kYUVChannels; ++channel) {
    frame->SetLineSize(channel, kUnalignedWidth);
    frame->UpdateChannelData(channel,
                             channel == 0 ? y_plane.data() : chroma.data());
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
    return Compose(std::move(frame), kOutputWidth, kOutputHeight,
                   {0.5f, 0.f, 0.5f, 1.f}, a_frame);
  }

  // Composes `rgb_frame` of `frame` as rgb with `a_frame` as alpha into an
  // output of `width` x `height`, and returns the output RGBA bytes.
  std::vector<uint8_t> Compose(std::shared_ptr<YUVFrameInfo> frame,
                               int32_t width, int32_t height,
                               const std::array<float, 4> &rgb_frame,
                               const std::array<float, 4> &a_frame) {
    ReadableVideoShaderYUV shader;
    shader.Init(width, height, rgb_frame, a_frame);
    if (!shader.Valid()) {
      ADD_FAILURE() << "The video shader is not valid after Init.";
      return {};
    }
    shader.Draw(
        std::make_unique<TextureInfoFrameData>(std::move(frame), GL_TEXTURE_2D),
        {});

    std::vector<uint8_t> pixels(width * height * 4, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, shader.OutputFramebuffer());
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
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

TEST_F(VideoShaderYUVTest, ConvertsColorWithBT709LimitedRange) {
  // The shader converts every frame with the BT.709 limited-range matrix and
  // does not read the matrix or the range that the stream declares. The inputs
  // are the BT.709 limited-range values of the three primaries, drawn opaque.
  struct Input {
    const char *name;
    std::array<uint8_t, 3> yuv;
    std::array<uint8_t, 3> expected_rgb;
  };
  const Input inputs[] = {
      {"red", {63, 102, 240}, {255, 0, 0}},
      {"green", {173, 42, 26}, {0, 255, 0}},
      {"blue", {32, 240, 118}, {0, 0, 255}},
  };
  for (const auto &input : inputs) {
    SCOPED_TRACE(input.name);
    auto pixels = Compose(MakeColorFrame(input.yuv), {0.f, 0.f, 0.f, 0.f});
    ASSERT_EQ(pixels.size(), static_cast<size_t>(kOutputWidth * 4));
    for (int32_t pixel = 0; pixel < kOutputWidth; ++pixel) {
      const uint8_t *rgba = &pixels[pixel * 4];
      EXPECT_NEAR(input.expected_rgb[0], rgba[0], 2)
          << "pixel " << pixel << " red";
      EXPECT_NEAR(input.expected_rgb[1], rgba[1], 2)
          << "pixel " << pixel << " green";
      EXPECT_NEAR(input.expected_rgb[2], rgba[2], 2)
          << "pixel " << pixel << " blue";
      EXPECT_EQ(255, rgba[3]) << "pixel " << pixel << " alpha";
    }
  }
}

TEST_F(VideoShaderYUVTest, UploadsRowsThatAreNotFourByteAligned) {
  // The whole frame is rgb and is drawn opaque, one output pixel per frame
  // pixel. Rows read with the unpack state below, or with the default 4-byte
  // alignment, would start 2 bytes late from the second row on, and the black
  // columns would move.
  constexpr GLint kUnpackState = 8;
  glPixelStorei(GL_UNPACK_ALIGNMENT, kUnpackState);
  glPixelStorei(GL_UNPACK_ROW_LENGTH, kUnpackState);
  auto pixels = Compose(MakeUnalignedFrame(), kUnalignedWidth, kUnalignedHeight,
                        {0.f, 0.f, 1.f, 1.f}, {0.f, 0.f, 0.f, 0.f});
  ASSERT_EQ(pixels.size(),
            static_cast<size_t>(kUnalignedWidth * kUnalignedHeight * 4));
  for (int32_t row = 0; row < kUnalignedHeight; ++row) {
    for (int32_t column = 0; column < kUnalignedWidth; ++column) {
      SCOPED_TRACE(testing::Message()
                   << "row " << row << ", column " << column);
      const uint8_t expected =
          (column == 0 || column == kUnalignedWidth - 1) ? 0 : kGray;
      const uint8_t *rgba = &pixels[(row * kUnalignedWidth + column) * 4];
      EXPECT_NEAR(expected, rgba[0], 1) << "red";
      EXPECT_NEAR(expected, rgba[1], 1) << "green";
      EXPECT_NEAR(expected, rgba[2], 1) << "blue";
      EXPECT_EQ(255, rgba[3]) << "alpha";
    }
  }

  // The upload leaves the unpack state as it found it.
  GLint unpack_alignment = 0;
  GLint unpack_row_length = 0;
  glGetIntegerv(GL_UNPACK_ALIGNMENT, &unpack_alignment);
  glGetIntegerv(GL_UNPACK_ROW_LENGTH, &unpack_row_length);
  EXPECT_EQ(kUnpackState, unpack_alignment);
  EXPECT_EQ(kUnpackState, unpack_row_length);
}
