// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_RESOURCE_ASSET_AUDIO_ASSET_MODEL_H_
#define ANIMAX_SRC_RESOURCE_ASSET_AUDIO_ASSET_MODEL_H_

#include <cstdint>
#include <string>

namespace lynx {
namespace animax {

// The clock an audio asset follows, declared by its "playback" and "syncTo".
enum class AudioClock : uint8_t {
  // No declaration: the composition timeline, within the layer's in and out
  // points.
  kComposition = 0,
  // "playback": "independent" with a "syncTo" key: the video asset named by
  // sync_to. An empty sync_to names no usable video. Check for it before any
  // video lookup: a video asset declared without an ID is stored under the
  // empty ID.
  kVideo = 1,
  // "playback": "independent" without a "syncTo" key: the audio's own clock.
  kSelf = 2,
};

struct AudioAssetModel {
  /**
   *  {
          "id": "audio_0",
          "u": "images/",
          "p": "aud_0.mp3", # do not support src-polyfill.
          "e": 0,
          "playback": "independent", # optional
          "syncTo": "video_0" # optional
      }
   */

  std::string id;         // id
  std::string dir_name;   // u
  std::string file_name;  // p

  // Declared by "playback" and "syncTo".
  AudioClock clock = AudioClock::kComposition;
  // "syncTo" if it is a string. Always empty unless clock is kVideo.
  std::string sync_to{};
};

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_RESOURCE_ASSET_AUDIO_ASSET_MODEL_H_
