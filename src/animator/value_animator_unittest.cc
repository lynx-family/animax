// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/animator/value_animator.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "gtest/gtest.h"
#include "include/player/vsync_monitor.h"

namespace lynx {
namespace animax {
namespace {

constexpr int64_t kNanosecondsPerSecond = 1000000000;

int64_t FrameTimeNs(int64_t frame_index, int32_t refresh_rate) {
  return (frame_index * kNanosecondsPerSecond + refresh_rate / 2) /
         refresh_rate;
}

class FakeVSyncMonitor final : public VSyncMonitor {
 public:
  void AsyncRequestVSync(Callback callback) override {
    if (!pending_callback_) {
      pending_callback_ = std::move(callback);
    }
  }

  void Fire(int64_t timestamp_ns) {
    if (!pending_callback_) {
      ADD_FAILURE() << "No pending VSync callback";
      return;
    }
    auto callback = std::move(pending_callback_);
    callback(timestamp_ns);
  }

  bool HasPendingCallback() const {
    return static_cast<bool>(pending_callback_);
  }

 private:
  Callback pending_callback_;
};

class RecordingValueAnimatorListener final : public ValueAnimatorListener {
 public:
  void OnStart() override {}
  void OnResume() override {}
  void OnPause() override {}
  void OnProgress(double progress, double frame) override {
    progress_ = progress;
    frame_ = frame;
    ++progress_count_;
    if (auto callback = std::exchange(next_progress_callback_, {})) {
      callback();
    }
  }
  void OnNewLoop(int32_t) override {}
  void OnEnd() override {}
  void OnCancel() override {}
  void OnWarning(EventWarning, const std::string&) override {}
  void OnRerender() override {}

  double progress() const { return progress_; }
  double frame() const { return frame_; }
  size_t progress_count() const { return progress_count_; }
  void SetNextProgressCallback(std::function<void()> callback) {
    next_progress_callback_ = std::move(callback);
  }

 private:
  double progress_ = 0.0;
  double frame_ = 0.0;
  size_t progress_count_ = 0;
  std::function<void()> next_progress_callback_;
};

class ValueAnimatorTest : public testing::Test {
 protected:
  void SetUp() override {
    vsync_monitor_ = std::make_shared<FakeVSyncMonitor>();
    listener_ = std::make_shared<RecordingValueAnimatorListener>();
    animator_ = ValueAnimator::Create(vsync_monitor_, listener_);
    animator_->SetOriginFrameProperty(0.0, 1000.0, 30.0);
  }

  size_t FireVSyncs(int64_t first_timestamp_ns, int32_t callback_count,
                    int32_t refresh_rate) {
    const size_t initial_progress_count = listener_->progress_count();
    for (int32_t index = 0; index < callback_count; ++index) {
      vsync_monitor_->Fire(first_timestamp_ns +
                           FrameTimeNs(index, refresh_rate));
    }
    return listener_->progress_count() - initial_progress_count;
  }

  std::shared_ptr<FakeVSyncMonitor> vsync_monitor_;
  std::shared_ptr<RecordingValueAnimatorListener> listener_;
  std::shared_ptr<ValueAnimator> animator_;
};

TEST_F(ValueAnimatorTest, SamplesTruncatedMicrosecondsAtFrameBoundaries) {
  constexpr float kEndFrame = 299.99f;
  animator_->SetOriginFrameProperty(0.0, kEndFrame, 30.0);
  animator_->Start();

  for (int64_t i = 0; i < 300; ++i) {
    SCOPED_TRACE(i);
    vsync_monitor_->Fire(i * 1000000 / 30 * 1000);
    ASSERT_EQ(static_cast<size_t>(i + 1), listener_->progress_count());
    // A single ULP below this inclusive start would select the previous layer.
    ASSERT_EQ(static_cast<float>(i) / kEndFrame,
              static_cast<float>(listener_->progress()));
  }
}

TEST_F(ValueAnimatorTest, CorrectsProgressWithoutChangingTheClock) {
  animator_->Start();
  vsync_monitor_->Fire(0);
  vsync_monitor_->Fire(33333000);
  EXPECT_DOUBLE_EQ(0.99999, listener_->frame());
  EXPECT_DOUBLE_EQ(1.0 / 1000, listener_->progress());

  // Fixed 33333 us increments eventually drift outside the tolerance.
  vsync_monitor_->Fire(133332000);
  EXPECT_DOUBLE_EQ(3.99996, listener_->frame());
  EXPECT_DOUBLE_EQ(3.99996 / 1000, listener_->progress());
}

TEST_F(ValueAnimatorTest, NearBoundarySeekKeepsRawFrameAcrossResume) {
  animator_->SeekToFrame(0.99999);
  EXPECT_DOUBLE_EQ(0.99999, listener_->frame());
  EXPECT_DOUBLE_EQ(1.0 / 1000, listener_->progress());
  animator_->Resume();
  vsync_monitor_->Fire(0);
  animator_->SetSpeed(0.0);
  vsync_monitor_->Fire(33333000);
  EXPECT_DOUBLE_EQ(0.99999, listener_->frame());
  EXPECT_DOUBLE_EQ(1.0 / 1000, listener_->progress());
}

TEST_F(ValueAnimatorTest, DoesNotSnapToSegmentEnd) {
  animator_->SetPlaySegments(0.0, 1.0);
  animator_->Start();
  vsync_monitor_->Fire(0);
  vsync_monitor_->Fire(33333000);
  EXPECT_DOUBLE_EQ(0.99999 / 1000, listener_->progress());
  EXPECT_TRUE(animator_->IsAnimating());
}

TEST_F(ValueAnimatorTest, ScalesProgressToleranceForReversePlayback) {
  animator_->SetMaxFrameRate(120.0);
  animator_->SetOriginFrameProperty(10.0, 110.0, 30.0);
  animator_->SeekToFrame(10.0);
  animator_->SetSpeed(-2.0);
  animator_->Start();
  vsync_monitor_->Fire(0);
  vsync_monitor_->Fire(16666000);
  EXPECT_DOUBLE_EQ(19.00004, listener_->frame());
  EXPECT_DOUBLE_EQ(0.09, listener_->progress());
}

TEST_F(ValueAnimatorTest, LimitsSteady120HzVSyncTo30Fps) {
  animator_->SetMaxFrameRate(30.0);
  animator_->Start();

  EXPECT_EQ(8u, FireVSyncs(0, 31, 120));
}

TEST_F(ValueAnimatorTest, Accepts60HzVSyncAt60FpsDeadline) {
  animator_->SetMaxFrameRate(60.0);
  animator_->Start();

  EXPECT_EQ(61u, FireVSyncs(0, 61, 60));
}

TEST_F(ValueAnimatorTest, Accepts60HzVSyncAt60FpsAfterFourDaysUptime) {
  animator_->SetMaxFrameRate(60.0);
  animator_->Start();

  constexpr int64_t kFourDaysNs = 4 * 24 * 60 * 60 * kNanosecondsPerSecond;
  EXPECT_EQ(61u, FireVSyncs(kFourDaysNs, 61, 60));
}

TEST_F(ValueAnimatorTest, AdvancesDeadlinePastAcceptedLongRunningVSync) {
  animator_->SetMaxFrameRate(60.0);
  animator_->SetLoopCount(0);
  animator_->Start();
  vsync_monitor_->Fire(0);
  ASSERT_EQ(1u, listener_->progress_count());

  constexpr int64_t kPreviousLongRunningVSyncNs = 569855616666666;
  vsync_monitor_->Fire(kPreviousLongRunningVSyncNs);
  ASSERT_EQ(2u, listener_->progress_count());

  constexpr int64_t kLongRunningVSyncNs = 569855633333332;
  vsync_monitor_->Fire(kLongRunningVSyncNs);
  ASSERT_EQ(3u, listener_->progress_count());

  vsync_monitor_->Fire(kLongRunningVSyncNs + FrameTimeNs(1, 120));
  EXPECT_EQ(3u, listener_->progress_count());
}

TEST_F(ValueAnimatorTest, ResumeAfterOneSecondPauseKeeps30FpsLimit) {
  animator_->SetMaxFrameRate(30.0);
  animator_->Start();
  FireVSyncs(0, 7, 120);

  animator_->Pause();
  const int64_t pause_callback_time_ns = FrameTimeNs(7, 120);
  vsync_monitor_->Fire(pause_callback_time_ns);
  EXPECT_FALSE(vsync_monitor_->HasPendingCallback());

  animator_->Resume();
  const int64_t first_resumed_vsync_ns =
      pause_callback_time_ns + kNanosecondsPerSecond;
  EXPECT_EQ(8u, FireVSyncs(first_resumed_vsync_ns, 31, 120));
}

TEST_F(ValueAnimatorTest, DelayedCallbackDoesNotCatchUpMissedFrames) {
  animator_->SetMaxFrameRate(30.0);
  animator_->Start();
  FireVSyncs(0, 7, 120);

  const int64_t delayed_vsync_ns = FrameTimeNs(6, 120) + kNanosecondsPerSecond;
  vsync_monitor_->Fire(delayed_vsync_ns);

  const int64_t next_vsync_ns = delayed_vsync_ns + FrameTimeNs(1, 120);
  EXPECT_EQ(8u, FireVSyncs(next_vsync_ns, 30, 120));
}

TEST_F(ValueAnimatorTest, ChangingMaxFrameRateRebuildsDeadline) {
  animator_->SetMaxFrameRate(30.0);
  animator_->Start();
  vsync_monitor_->Fire(0);
  ASSERT_EQ(1u, listener_->progress_count());

  animator_->SetMaxFrameRate(60.0);
  vsync_monitor_->Fire(FrameTimeNs(1, 120));
  EXPECT_EQ(1u, listener_->progress_count());

  vsync_monitor_->Fire(FrameTimeNs(3, 120));
  EXPECT_EQ(2u, listener_->progress_count());
}

TEST_F(ValueAnimatorTest, LayerFrameRunsAfterTimelineOnSameVSync) {
  animator_->SetMaxFrameRate(30.0);
  animator_->Start();
  animator_->RequestLayerPropertyFrame([this](int64_t timestamp_ns) {
    EXPECT_EQ(0, timestamp_ns);
    EXPECT_EQ(1u, listener_->progress_count());
  });
  vsync_monitor_->Fire(0);

  size_t layer_frames = 0;
  animator_->RequestLayerPropertyFrame(
      [this, &layer_frames](int64_t timestamp_ns) {
        EXPECT_EQ(FrameTimeNs(4, 120), timestamp_ns);
        EXPECT_EQ(2u, listener_->progress_count());
        ++layer_frames;
      });
  vsync_monitor_->Fire(FrameTimeNs(1, 120));
  EXPECT_EQ(0u, layer_frames);
  vsync_monitor_->Fire(FrameTimeNs(4, 120));
  EXPECT_EQ(1u, layer_frames);
}

TEST_F(ValueAnimatorTest, LayerFramesUsePlayerLimitWhileTimelineIsPaused) {
  animator_->SetMaxFrameRate(30.0);
  size_t layer_frames = 0;
  for (int index = 0; index <= 120; ++index) {
    if (!vsync_monitor_->HasPendingCallback()) {
      animator_->RequestLayerPropertyFrame(
          [&layer_frames](int64_t) { ++layer_frames; });
    }
    vsync_monitor_->Fire(FrameTimeNs(index, 120));
  }
  EXPECT_EQ(31u, layer_frames);
  EXPECT_EQ(0u, listener_->progress_count());
  EXPECT_FALSE(vsync_monitor_->HasPendingCallback());
}

TEST_F(ValueAnimatorTest, IdleRateChangeAllowsNextLayerFrameImmediately) {
  animator_->SetMaxFrameRate(30.0);
  animator_->Start();
  vsync_monitor_->Fire(0);

  animator_->Pause();
  animator_->SetMaxFrameRate(60.0);
  size_t layer_frames = 0;
  animator_->RequestLayerPropertyFrame(
      [&layer_frames](int64_t) { ++layer_frames; });
  vsync_monitor_->Fire(FrameTimeNs(1, 120));

  EXPECT_EQ(1u, layer_frames);
  EXPECT_EQ(1u, listener_->progress_count());
  EXPECT_FALSE(vsync_monitor_->HasPendingCallback());
}

TEST_F(ValueAnimatorTest, ProgressListenerSchedulesLayerWorkForNextVSync) {
  animator_->SetMaxFrameRate(60.0);
  animator_->Start();
  size_t first_calls = 0;
  size_t next_calls = 0;
  animator_->RequestLayerPropertyFrame(
      [&first_calls](int64_t) { ++first_calls; });
  listener_->SetNextProgressCallback([this, &next_calls] {
    animator_->RequestLayerPropertyFrame(
        [&next_calls](int64_t) { ++next_calls; });
  });

  vsync_monitor_->Fire(0);
  EXPECT_EQ(1u, first_calls);
  EXPECT_EQ(0u, next_calls);
  vsync_monitor_->Fire(FrameTimeNs(1, 60));
  EXPECT_EQ(1u, next_calls);
}

TEST_F(ValueAnimatorTest, EmptyLayerFrameRequestKeepsExistingWork) {
  animator_->RequestLayerPropertyFrame({});
  EXPECT_FALSE(vsync_monitor_->HasPendingCallback());
  size_t layer_frames = 0;
  animator_->RequestLayerPropertyFrame(
      [&layer_frames](int64_t) { ++layer_frames; });
  animator_->RequestLayerPropertyFrame({});
  vsync_monitor_->Fire(0);
  EXPECT_EQ(1u, layer_frames);
}

TEST_F(ValueAnimatorTest, SharedVSyncMonitorAllowsRetryAfterHandoff) {
  animator_->Start();
  auto replacement = ValueAnimator::Create(vsync_monitor_, listener_);
  replacement->SetOriginFrameProperty(0.0, 1000.0, 30.0);
  replacement->Start();
  animator_.reset();
  vsync_monitor_->Fire(0);
  EXPECT_FALSE(vsync_monitor_->HasPendingCallback());

  size_t layer_frames = 0;
  replacement->RequestLayerPropertyFrame(
      [&layer_frames](int64_t) { ++layer_frames; });
  ASSERT_TRUE(vsync_monitor_->HasPendingCallback());
  vsync_monitor_->Fire(FrameTimeNs(1, 60));
  EXPECT_EQ(1u, layer_frames);
  EXPECT_EQ(1u, listener_->progress_count());
}

}  // namespace
}  // namespace animax
}  // namespace lynx
