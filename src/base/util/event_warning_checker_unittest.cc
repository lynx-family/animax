// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#include "src/base/util/event_warning_checker.h"

#include <string>
#include <utility>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"

using namespace lynx::animax;
using testing::HasSubstr;

namespace {

struct RecordedWarnings {
  EventWarningChecker::WarningHandler Handler() {
    return [this](EventWarning warning, const std::string& message) {
      warnings.emplace_back(warning, message);
    };
  }

  std::vector<std::pair<EventWarning, std::string>> warnings;
};

}  // namespace

class EventWarningCheckerTest : public ::testing::Test {
 protected:
  EventWarningCheckerTest() = default;
  ~EventWarningCheckerTest() override = default;
};

TEST_F(EventWarningCheckerTest, CheckStartAndEndFrame) {
  bool valid = EventWarningChecker::CheckStartAndEndFrame(10, 5, 0, nullptr);
  EXPECT_EQ(valid, false);
}

TEST_F(EventWarningCheckerTest, CheckAssetCountOverLimit) {
  bool valid =
      EventWarningChecker::CheckAssetCountOverLimit(30, 20, 5, nullptr);
  EXPECT_EQ(valid, false);
}

TEST_F(EventWarningCheckerTest, CheckLottieFormat) {
  bool valid =
      EventWarningChecker::CheckLottieFormat("https://example.lottie", nullptr);
  EXPECT_EQ(valid, false);
}

TEST_F(EventWarningCheckerTest, CheckDynamicResourceLoadable) {
  bool valid =
      EventWarningChecker::CheckDynamicResourceLoadable(true, true, nullptr);
  EXPECT_EQ(valid, false);
}

TEST_F(EventWarningCheckerTest, CheckExecuteBeforeReady) {
  bool valid =
      EventWarningChecker::CheckExecuteBeforeReady(false, "pause", nullptr);
  EXPECT_EQ(valid, false);
}

TEST_F(EventWarningCheckerTest, CheckIllegalAlphaVideoSize) {
  bool valid = EventWarningChecker::CheckIllegalAlphaVideoSize(17, 17, nullptr);
  EXPECT_EQ(valid, false);
}

TEST_F(EventWarningCheckerTest, CheckVideoDurationWithinRecommendation) {
  struct Case {
    int frame_count;
    float frame_rate;
  };
  const Case cases[] = {
      {900, 30.f},       // exactly 30 seconds
      {720, 24.f},       // exactly 30 seconds
      {897, 29.9f},      // exactly 30 seconds, rounded float rate
      {900, 29.99998f},  // about 20 microseconds over, within the tolerance
      {300, 30.f},       // well within the recommendation
      {100000, 0.f},     // no frame rate, so no duration check
  };
  for (const auto& test_case : cases) {
    SCOPED_TRACE(testing::Message() << test_case.frame_count << " frames at "
                                    << test_case.frame_rate << " fps");
    RecordedWarnings recorded;
    EXPECT_TRUE(EventWarningChecker::CheckVideoDurationOverLimit(
        test_case.frame_count, test_case.frame_rate, recorded.Handler()));
    EXPECT_TRUE(recorded.warnings.empty());
  }
}

TEST_F(EventWarningCheckerTest, CheckVideoDurationOverLimit) {
  struct Case {
    int frame_count;
    float frame_rate;
    const char* reported;
  };
  const Case cases[] = {
      {901, 30.f, "duration = 30.0333s (limit 30s)"},
      {930, 29.97f, "duration = 31.031s (limit 30s)"},
      {900, 29.9995f, "duration = 30.0005s (limit 30s)"},
      {900, 29.9998f, "duration = 30.0002s (limit 30s)"},
  };
  for (const auto& test_case : cases) {
    SCOPED_TRACE(test_case.reported);
    RecordedWarnings recorded;
    EXPECT_FALSE(EventWarningChecker::CheckVideoDurationOverLimit(
        test_case.frame_count, test_case.frame_rate, recorded.Handler()));
    ASSERT_EQ(1u, recorded.warnings.size());
    EXPECT_EQ(EventWarning::kVideoDurationOverLimit,
              recorded.warnings[0].first);
    EXPECT_THAT(recorded.warnings[0].second, HasSubstr(test_case.reported));
  }
}

TEST_F(EventWarningCheckerTest, CheckVideoDurationOverLimitMessage) {
  RecordedWarnings recorded;
  EXPECT_FALSE(EventWarningChecker::CheckVideoDurationOverLimit(
      1800, 30.f, recorded.Handler()));
  ASSERT_EQ(1u, recorded.warnings.size());
  EXPECT_EQ(EventWarning::kVideoDurationOverLimit, recorded.warnings[0].first);
  EXPECT_EQ(
      "Video duration exceeds the recommended limit: duration = 60s (limit "
      "30s). This does not affect functionality, but a video is not streamed: "
      "the whole file is loaded before playback starts.",
      recorded.warnings[0].second);
}

TEST_F(EventWarningCheckerTest, CheckVideoDurationOverLimitWithoutHandler) {
  EXPECT_FALSE(
      EventWarningChecker::CheckVideoDurationOverLimit(1800, 30.f, nullptr));
}

TEST_F(EventWarningCheckerTest, CheckIllegalSubscribedStartFrame) {
  bool valid =
      EventWarningChecker::CheckIllegalSubscribedStartFrame(10, nullptr);
  EXPECT_EQ(valid, false);
}
