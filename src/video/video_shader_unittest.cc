// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/video/video_shader.h"

#include "gtest/gtest.h"

using namespace lynx::animax;

TEST(VideoShaderTest, IsNotOpaqueWithAlphaPart) {
  // Side-by-side layout: alpha on the left half, rgb on the right half.
  EXPECT_FALSE(VideoShader::IsOpaque({0.f, 0.f, 0.5f, 1.f}));
  // Alpha below rgb, at a nonzero offset.
  EXPECT_FALSE(VideoShader::IsOpaque({0.f, 0.5f, 1.f, 0.5f}));
}

TEST(VideoShaderTest, IsOpaqueWithEmptyAlphaPart) {
  // Zero width.
  EXPECT_TRUE(VideoShader::IsOpaque({0.5f, 0.f, 0.f, 1.f}));
  // Zero height.
  EXPECT_TRUE(VideoShader::IsOpaque({0.f, 0.5f, 0.5f, 0.f}));
  // Zero width and height, as when only the rgb part is declared.
  EXPECT_TRUE(VideoShader::IsOpaque({0.f, 0.f, 0.f, 0.f}));
}
