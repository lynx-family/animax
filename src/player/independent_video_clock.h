// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_PLAYER_INDEPENDENT_VIDEO_CLOCK_H_
#define ANIMAX_SRC_PLAYER_INDEPENDENT_VIDEO_CLOCK_H_

#include <algorithm>
#include <cstdint>

namespace lynx {
namespace animax {

// Owned by the renderer. Presentation, not submission of a decode request,
// starts the media clock so the initial poster is never mistaken for frame 0.
class IndependentVideoClock {
 public:
  int32_t Target(int64_t timestamp_ns, double fps, int32_t last_frame) {
    if (requested_ns_ < 0) {
      requested_ns_ = timestamp_ns;
    }
    const auto elapsed = started_ns_ < 0 ? 0 : timestamp_ns - started_ns_;
    return static_cast<int32_t>(
        std::clamp(elapsed * fps / 1e9, 0.0, static_cast<double>(last_frame)));
  }

  bool Finished(int64_t timestamp_ns, double fps, int32_t last_frame,
                int32_t target, int32_t presented) {
    if (started_ns_ < 0 && target == 0 && presented == 0) {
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
           last_frame * 1e9 / fps + kFrameRetryTimeoutNs;
  }

 private:
  int64_t requested_ns_ = -1;
  int64_t started_ns_ = -1;
};

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_PLAYER_INDEPENDENT_VIDEO_CLOCK_H_
