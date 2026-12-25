// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_PLAYER_INDEPENDENT_VIDEO_CLOCK_H_
#define ANIMAX_SRC_PLAYER_INDEPENDENT_VIDEO_CLOCK_H_

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

namespace lynx {
namespace animax {

// Owned by the renderer. Presentation, not submission of a decode request,
// starts the media clock so the initial poster is never mistaken for frame 0.
class IndependentVideoClock {
 public:
  // Lifecycle suspension holds the last valid frame. A new play request
  // replaces the clock instead, including when replaying the same asset.
  void Suspend(int32_t presented) {
    if (started_ns_ >= 0 && presented >= 0) {
      first_frame_ = presented;
    }
    requested_ns_ = started_ns_ = last_tick_ns_ = -1;
  }

  std::optional<int32_t> Target(int64_t timestamp_ns, double fps,
                                int32_t last_frame, double max_fps = 0) {
    if (requested_ns_ < 0) {
      requested_ns_ = timestamp_ns;
    }
    const auto anchor = started_ns_ < 0 ? requested_ns_ : started_ns_;
    // Use the same 1 ns rounding tolerance for both media and submission slots.
    const auto slot = [anchor](int64_t ns, double rate) {
      return std::floor((ns - anchor + 1) * rate / 1e9);
    };
    double frames = slot(timestamp_ns, fps);
    if (max_fps > 0 && std::isfinite(max_fps)) {
      // Main progress and decode retries share the same submission slot.
      const double tick = slot(timestamp_ns, max_fps);
      if (last_tick_ns_ >= anchor && tick <= slot(last_tick_ns_, max_fps)) {
        return std::nullopt;
      }
      if (max_fps < fps) frames = tick * fps / max_fps;
    }
    last_tick_ns_ = timestamp_ns;
    if (started_ns_ < 0) frames = 0;
    return static_cast<int32_t>(std::clamp(first_frame_ + frames, 0.0,
                                           static_cast<double>(last_frame)));
  }

  bool Finished(int64_t timestamp_ns, double fps, int32_t last_frame,
                int32_t target, int32_t presented) {
    if (started_ns_ < 0 && target == first_frame_ &&
        presented == first_frame_) {
      started_ns_ = timestamp_ns;
    }
    if (target == last_frame && presented == last_frame) {
      return true;
    }
    // Inactive, invisible or failed decoders may never present their frame.
    // Bound retries both at initial presentation and at the end of playback.
    constexpr int64_t kFrameRetryTimeoutNs = 2000000000;
    if (started_ns_ < 0) {
      return timestamp_ns - requested_ns_ > kFrameRetryTimeoutNs;
    }
    return timestamp_ns - started_ns_ >
           (last_frame - first_frame_) * 1e9 / fps + kFrameRetryTimeoutNs;
  }

 private:
  int32_t first_frame_ = 0;
  int64_t requested_ns_ = -1;
  int64_t started_ns_ = -1;
  int64_t last_tick_ns_ = -1;
};

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_PLAYER_INDEPENDENT_VIDEO_CLOCK_H_
