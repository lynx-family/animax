// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/vk/surface_vk.h"

#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "skity/graphic/bitmap.hpp"

namespace lynx {
namespace animax {
namespace {

using testing::_;
using testing::Return;
using testing::StrictMock;

class MockNativeWindowVK : public skity::GPUNativeWindowVK {
 public:
  MOCK_METHOD(skity::GPUContext*, GetContext, (), (const, override));
  MOCK_METHOD(skity::GPUPresenter*, GetPresenter, (), (const, override));
  MOCK_METHOD(uint32_t, GetWidth, (), (const, override));
  MOCK_METHOD(uint32_t, GetHeight, (), (const, override));
  MOCK_METHOD(bool, Resize, (uint32_t, uint32_t), (override));
};

class MockPresenter : public skity::GPUPresenter {
 public:
  MOCK_METHOD(skity::GPUSurfaceAcquireResult, AcquireNextSurface,
              (const skity::GPUSurfaceAcquireDescriptor&), (override));
  MOCK_METHOD(skity::GPUPresenterStatus, Present,
              (std::unique_ptr<skity::GPUSurface>), (override));
};

class MockFrameSurface : public skity::GPUSurface {
 public:
  MOCK_METHOD(uint32_t, GetWidth, (), (const, override));
  MOCK_METHOD(uint32_t, GetHeight, (), (const, override));
  MOCK_METHOD(float, ContentScale, (), (const, override));
  MOCK_METHOD(skity::Canvas*, LockCanvas, (bool), (override));
  MOCK_METHOD(void, Flush, (), (override));
  MOCK_METHOD(std::shared_ptr<skity::Pixmap>, ReadPixels, (const skity::Rect&),
              (override));
};

class SurfaceVkTest : public testing::Test {
 protected:
  SurfaceVkTest()
      : bitmap_(4, 4),
        canvas_(skity::Canvas::MakeSoftwareCanvas(&bitmap_)),
        surface_(&window_, true) {
    EXPECT_CALL(window_, GetPresenter()).WillRepeatedly(Return(&presenter_));
  }

  MockFrameSurface* AcquireFrame(uint32_t sample_count = 4) {
    auto frame = std::make_unique<StrictMock<MockFrameSurface>>();
    auto* raw_frame = frame.get();
    EXPECT_CALL(*raw_frame, LockCanvas(true)).WillOnce(Return(canvas_.get()));
    EXPECT_CALL(*raw_frame, GetWidth()).WillOnce(Return(4));
    EXPECT_CALL(*raw_frame, GetHeight()).WillOnce(Return(4));
    EXPECT_CALL(window_, GetContext()).WillOnce(Return(nullptr));
    EXPECT_CALL(presenter_, AcquireNextSurface(_))
        .WillOnce([frame = std::move(frame), sample_count](
                      const skity::GPUSurfaceAcquireDescriptor& desc) mutable {
          EXPECT_EQ(desc.sample_count, sample_count);
          EXPECT_FLOAT_EQ(desc.content_scale, 1.f);
          skity::GPUSurfaceAcquireResult result;
          result.status = skity::GPUPresenterStatus::kSuccess;
          result.surface = std::move(frame);
          return result;
        });
    EXPECT_NE(surface_.GetCanvas(), nullptr);
    return raw_frame;
  }

  StrictMock<MockNativeWindowVK> window_;
  StrictMock<MockPresenter> presenter_;
  skity::Bitmap bitmap_;
  std::unique_ptr<skity::Canvas> canvas_;
  SurfaceVk surface_;
};

TEST_F(SurfaceVkTest, SuccessfulFrameCanBePresentedOnce) {
  auto* frame = AcquireFrame();
  EXPECT_CALL(*frame, Flush()).Times(1);
  EXPECT_CALL(presenter_, Present(_))
      .WillOnce(Return(skity::GPUPresenterStatus::kSuccess));

  surface_.Flush();
  surface_.Flush();
  EXPECT_EQ(surface_.GetStatus(), skity::GPUPresenterStatus::kSuccess);
}

TEST_F(SurfaceVkTest, AntiAliasingChangeUsesSameWindowAndPresenter) {
  auto* first = AcquireFrame();
  EXPECT_CALL(*first, Flush());
  EXPECT_CALL(presenter_, Present(_))
      .WillOnce(Return(skity::GPUPresenterStatus::kSuccess));
  surface_.Flush();
  surface_.SetAntiAliasing(false);
  AcquireFrame(1);
}

TEST_F(SurfaceVkTest, PresentErrorAllowsNextFrameOnTheSamePresenter) {
  auto* frame = AcquireFrame();
  EXPECT_CALL(*frame, Flush()).Times(1);
  EXPECT_CALL(presenter_, Present(_))
      .WillOnce(Return(skity::GPUPresenterStatus::kError));

  surface_.Flush();
  EXPECT_EQ(surface_.GetStatus(), skity::GPUPresenterStatus::kError);
  EXPECT_FALSE(surface_.NeedsRecovery());
  surface_.Flush();
  surface_.Clear();
  surface_.Destroy();
  AcquireFrame();
  EXPECT_EQ(surface_.GetStatus(), skity::GPUPresenterStatus::kSuccess);
}

TEST_F(SurfaceVkTest, PresentDeviceLostStopsFurtherGpuCalls) {
  auto* frame = AcquireFrame();
  EXPECT_CALL(*frame, Flush()).Times(1);
  EXPECT_CALL(presenter_, Present(_))
      .WillOnce(Return(skity::GPUPresenterStatus::kDeviceLost));

  surface_.Flush();
  EXPECT_EQ(surface_.GetStatus(), skity::GPUPresenterStatus::kDeviceLost);
  EXPECT_TRUE(surface_.NeedsRecovery());
  EXPECT_EQ(surface_.GetCanvas(), nullptr);
  surface_.Flush();
  surface_.Clear();
  surface_.Destroy();
  EXPECT_EQ(surface_.GetStatus(), skity::GPUPresenterStatus::kDeviceLost);
}

TEST_F(SurfaceVkTest, PresentOutOfDateStopsFurtherAcquisition) {
  auto* frame = AcquireFrame();
  EXPECT_CALL(*frame, Flush()).Times(1);
  EXPECT_CALL(presenter_, Present(_))
      .WillOnce(Return(skity::GPUPresenterStatus::kNeedRecreate));

  surface_.Flush();
  EXPECT_EQ(surface_.GetStatus(), skity::GPUPresenterStatus::kNeedRecreate);
  EXPECT_TRUE(surface_.NeedsRecovery());
  EXPECT_EQ(surface_.GetCanvas(), nullptr);
  surface_.Destroy();
}

TEST_F(SurfaceVkTest, AcquireFailureIsRetainedWithoutRetry) {
  EXPECT_CALL(presenter_, AcquireNextSurface(_))
      .WillOnce([](const skity::GPUSurfaceAcquireDescriptor&) {
        skity::GPUSurfaceAcquireResult result;
        result.status = skity::GPUPresenterStatus::kNeedRecreate;
        return result;
      });
  EXPECT_EQ(surface_.GetCanvas(), nullptr);
  EXPECT_EQ(surface_.GetStatus(), skity::GPUPresenterStatus::kNeedRecreate);
  EXPECT_EQ(surface_.GetCanvas(), nullptr);
  surface_.Flush();
}

TEST_F(SurfaceVkTest, AcquireDeviceLostStopsFurtherGpuCalls) {
  EXPECT_CALL(presenter_, AcquireNextSurface(_))
      .WillOnce([](const skity::GPUSurfaceAcquireDescriptor&) {
        skity::GPUSurfaceAcquireResult result;
        result.status = skity::GPUPresenterStatus::kDeviceLost;
        return result;
      });
  EXPECT_EQ(surface_.GetCanvas(), nullptr);
  EXPECT_EQ(surface_.GetStatus(), skity::GPUPresenterStatus::kDeviceLost);
  EXPECT_TRUE(surface_.NeedsRecovery());
  EXPECT_EQ(surface_.GetCanvas(), nullptr);
  surface_.Flush();
  surface_.Destroy();
}

TEST_F(SurfaceVkTest, AcquireErrorAllowsNextFrameOnTheSamePresenter) {
  EXPECT_CALL(presenter_, AcquireNextSurface(_))
      .WillOnce([](const skity::GPUSurfaceAcquireDescriptor&) {
        skity::GPUSurfaceAcquireResult result;
        result.status = skity::GPUPresenterStatus::kError;
        return result;
      });
  EXPECT_EQ(surface_.GetCanvas(), nullptr);
  EXPECT_EQ(surface_.GetStatus(), skity::GPUPresenterStatus::kError);
  EXPECT_FALSE(surface_.NeedsRecovery());
  surface_.Flush();
  AcquireFrame();
  EXPECT_EQ(surface_.GetStatus(), skity::GPUPresenterStatus::kSuccess);
}

TEST_F(SurfaceVkTest, MissingFrameIsAnError) {
  EXPECT_CALL(presenter_, AcquireNextSurface(_))
      .Times(2)
      .WillRepeatedly([](const skity::GPUSurfaceAcquireDescriptor&) {
        skity::GPUSurfaceAcquireResult result;
        result.status = skity::GPUPresenterStatus::kSuccess;
        return result;
      });
  EXPECT_EQ(surface_.GetCanvas(), nullptr);
  EXPECT_EQ(surface_.GetStatus(), skity::GPUPresenterStatus::kError);
  EXPECT_EQ(surface_.GetCanvas(), nullptr);
}

TEST_F(SurfaceVkTest, MissingCanvasDiscardsWithoutPresenting) {
  auto frame = std::make_unique<StrictMock<MockFrameSurface>>();
  EXPECT_CALL(*frame, LockCanvas(true)).WillOnce(Return(nullptr));
  EXPECT_CALL(presenter_, AcquireNextSurface(_))
      .WillOnce([frame = std::move(frame)](
                    const skity::GPUSurfaceAcquireDescriptor&) mutable {
        skity::GPUSurfaceAcquireResult result;
        result.status = skity::GPUPresenterStatus::kSuccess;
        result.surface = std::move(frame);
        return result;
      });
  EXPECT_EQ(surface_.GetCanvas(), nullptr);
  EXPECT_EQ(surface_.GetStatus(), skity::GPUPresenterStatus::kNeedRecreate);
  surface_.Flush();
}

TEST_F(SurfaceVkTest, RetiredContextFrameIsDiscardedWithoutGpuCalls) {
  AcquireFrame();
  surface_.Discard();
  EXPECT_EQ(surface_.GetStatus(), skity::GPUPresenterStatus::kNeedRecreate);
  EXPECT_EQ(surface_.GetCanvas(), nullptr);
  surface_.Flush();
  surface_.Destroy();
}

TEST_F(SurfaceVkTest, RetiredPresenterFrameIsNotFlushedOrPresented) {
  AcquireFrame();
  StrictMock<MockPresenter> replacement;
  EXPECT_CALL(window_, GetPresenter()).WillRepeatedly(Return(&replacement));

  surface_.Flush();
  EXPECT_EQ(surface_.GetStatus(), skity::GPUPresenterStatus::kSuccess);
}

TEST(SurfaceVkInputTest, MissingWindowFailsSafely) {
  SurfaceVk surface(nullptr, false);
  EXPECT_EQ(surface.GetCanvas(), nullptr);
  EXPECT_EQ(surface.GetStatus(), skity::GPUPresenterStatus::kError);
  surface.Flush();
  surface.Destroy();
}

TEST(SurfaceVkInputTest, MissingPresenterFailsSafely) {
  StrictMock<MockNativeWindowVK> window;
  EXPECT_CALL(window, GetPresenter()).WillOnce(Return(nullptr));
  SurfaceVk surface(&window, false);
  EXPECT_EQ(surface.GetCanvas(), nullptr);
  EXPECT_EQ(surface.GetStatus(), skity::GPUPresenterStatus::kNeedRecreate);
  surface.Flush();
}

}  // namespace
}  // namespace animax
}  // namespace lynx
