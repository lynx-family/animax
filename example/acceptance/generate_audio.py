#!/usr/bin/env python3
# Copyright 2026 The Lynx Authors. All rights reserved.
# Licensed under the Apache License Version 2.0 that can be found in the
# LICENSE file in the root directory of this source tree.
# cspell:ignore drawbox hstack bitexact libx libmp movflags faststart
"""Generates the audio acceptance assets used by the example apps.

Every signal is synthesized here: sine tones, short beeps, solid color layers
and drawn boxes. Requires an ffmpeg build with libx264 and libmp3lame.

    python3 generate_audio.py [--ffmpeg /path/to/ffmpeg]

Outputs (into ./assets):
  tone_{wav,m4a,mp3,aac}.zip  Lottie, 3.2 s at 30 fps. A 0.8 s 440 Hz tone
      plays on an audio layer from 0.8 s to 2.4 s, so it loops once inside the
      layer. The green band shows the layer interval; the yellow flash at
      1.6 s marks the loop seam. The WAV tone is sample exact and loops
      without a discontinuity; compressed formats may add encoder padding.
  av_sync_beat.zip  Lottie, 4 s at 60 fps. A 1 s WAV with a 50 ms 1 kHz beep
      at its start loops on an audio layer that covers the composition. The
      screen flashes for 50 ms at every second, green at 0 s.
  video_av_sync.zip  Video package (config.json and video.mp4), 4 s at 30 fps
      with an AAC track. The screen flashes for two frames at every second,
      green at 0 s; the beep at 0 s is 1.5 kHz, the others are 1 kHz.
  All visuals show 16 progress boxes that light up in order across the loop.
"""

import argparse
import json
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import wave
import zipfile

SAMPLE_RATE = 44100
TONE_HZ = 440
TONE_AMPLITUDE = 0.25
BEEP_AMPLITUDE = 0.5
BEEP_MS = 50
BEEP_RAMP_MS = 3
SIZE = 240
PROGRESS_BOXES = 16
ZIP_DATE = (2026, 1, 1, 0, 0, 0)


def write_wav(path, samples):
  with wave.open(path, "wb") as out:
    out.setnchannels(1)
    out.setsampwidth(2)
    out.setframerate(SAMPLE_RATE)
    out.writeframes(b"".join(
        struct.pack("<h", int(round(s * 32767))) for s in samples))


def tone(seconds):
  count = int(round(seconds * SAMPLE_RATE))
  # A whole number of cycles keeps the loop seam continuous.
  assert (TONE_HZ * count) % SAMPLE_RATE == 0
  return [
      TONE_AMPLITUDE * math.sin(2 * math.pi * TONE_HZ * i / SAMPLE_RATE)
      for i in range(count)
  ]


def beeps(seconds, starts_and_hz):
  samples = [0.0] * int(round(seconds * SAMPLE_RATE))
  length = int(SAMPLE_RATE * BEEP_MS / 1000)
  ramp = int(SAMPLE_RATE * BEEP_RAMP_MS / 1000)
  for start_s, hz in starts_and_hz:
    start = int(round(start_s * SAMPLE_RATE))
    for i in range(length):
      # Raised-cosine ramps keep the beep itself free of clicks.
      edge = min(i, length - 1 - i)
      gain = 1.0 if edge >= ramp else 0.5 - 0.5 * math.cos(math.pi * edge /
                                                           ramp)
      samples[start + i] = BEEP_AMPLITUDE * gain * math.sin(
          2 * math.pi * hz * i / SAMPLE_RATE)
  return samples


def run_ffmpeg(ffmpeg, args):
  subprocess.run([ffmpeg, "-hide_banner", "-loglevel", "error", "-y"] + args,
                 check=True)


def encode_audio(ffmpeg, wav_path, out_path, fmt):
  codec = {
      "m4a": ["-c:a", "aac", "-b:a", "64k", "-f", "mp4"],
      "mp3": ["-c:a", "libmp3lame", "-b:a", "64k", "-f", "mp3"],
      "aac": ["-c:a", "aac", "-b:a", "64k", "-f", "adts"],
  }[fmt]
  run_ffmpeg(ffmpeg, ["-i", wav_path, "-map_metadata", "-1", "-fflags",
                      "+bitexact", "-flags:a", "+bitexact"] + codec +
             [out_path])


def solid(ind, name, color, width, height, center, in_frame, out_frame):
  return {
      "ddd": 0,
      "ind": ind,
      "ty": 1,
      "nm": name,
      "sr": 1,
      "ks": {
          "o": {"a": 0, "k": 100},
          "r": {"a": 0, "k": 0},
          "p": {"a": 0, "k": [center[0], center[1], 0]},
          "a": {"a": 0, "k": [width / 2, height / 2, 0]},
          "s": {"a": 0, "k": [100, 100, 100]},
      },
      "ao": 0,
      "sw": width,
      "sh": height,
      "sc": color,
      "ip": in_frame,
      "op": out_frame,
      "st": 0,
      "bm": 0,
  }


def full_screen(ind, name, color, in_frame, out_frame):
  return solid(ind, name, color, SIZE, SIZE, (SIZE / 2, SIZE / 2), in_frame,
               out_frame)


def progress_boxes(first_ind, total_frames):
  step = total_frames / PROGRESS_BOXES
  return [
      solid(first_ind + i, "progress_%d" % i, "#ffffff", 10, 12,
            (13 + i * 14, SIZE - 14), round(i * step), total_frames)
      for i in range(PROGRESS_BOXES)
  ]


def lottie(name, frame_rate, total_frames, audio_file, audio_layer_range,
           visual_layers):
  in_frame, out_frame = audio_layer_range
  audio_layer = {
      "ddd": 0,
      "ind": 1,
      "ty": 6,
      "nm": "audio",
      "refId": "audio_0",
      "sr": 1,
      "ip": in_frame,
      "op": out_frame,
      "st": in_frame,
      "bm": 0,
  }
  return {
      "v": "5.7.4",
      "fr": frame_rate,
      "ip": 0,
      "op": total_frames,
      "w": SIZE,
      "h": SIZE,
      "nm": name,
      "ddd": 0,
      "assets": [{"id": "audio_0", "u": "audio/", "p": audio_file, "e": 0}],
      "layers": [audio_layer] + visual_layers,
      "markers": [],
  }


def write_zip(path, entries):
  with zipfile.ZipFile(path, "w") as archive:
    for name, data in entries:
      info = zipfile.ZipInfo(name, date_time=ZIP_DATE)
      info.compress_type = zipfile.ZIP_DEFLATED
      info.external_attr = 0o644 << 16
      archive.writestr(info, data)


def read(path):
  with open(path, "rb") as f:
    return f.read()


def json_bytes(value):
  return json.dumps(value, separators=(",", ":")).encode("utf-8")


def make_tone_assets(ffmpeg, work_dir, out_dir):
  frame_rate, total_frames = 30, 96
  wav_path = os.path.join(work_dir, "tone.wav")
  write_wav(wav_path, tone(0.8))
  visuals = [
      solid(2, "loop_seam", "#ffd000", 200, 120, (SIZE / 2, SIZE / 2 - 10), 48,
            51),
      solid(3, "audio_layer_active", "#20c040", 200, 120,
            (SIZE / 2, SIZE / 2 - 10), 24, 72),
  ] + progress_boxes(4, total_frames) + [
      full_screen(4 + PROGRESS_BOXES, "background", "#202020", 0, total_frames)
  ]
  for fmt in ("wav", "m4a", "mp3", "aac"):
    audio_name = "tone." + fmt
    audio_path = os.path.join(work_dir, audio_name)
    if fmt != "wav":
      encode_audio(ffmpeg, wav_path, audio_path, fmt)
    model = lottie("tone_" + fmt, frame_rate, total_frames, audio_name,
                   (24, 72), visuals)
    write_zip(os.path.join(out_dir, "tone_%s.zip" % fmt),
              [("data.json", json_bytes(model)),
               ("audio/" + audio_name, read(audio_path))])


def make_lottie_sync_asset(work_dir, out_dir):
  frame_rate, total_frames = 60, 240
  wav_path = os.path.join(work_dir, "beat.wav")
  write_wav(wav_path, beeps(1.0, [(0.0, 1000)]))
  flash_frames = BEEP_MS * frame_rate // 1000
  visuals = [full_screen(2, "flash_0", "#20c040", 0, flash_frames)]
  for second in range(1, 4):
    start = second * frame_rate
    visuals.append(
        full_screen(2 + second, "flash_%d" % second, "#ffffff", start,
                    start + flash_frames))
  visuals += progress_boxes(6, total_frames)
  visuals.append(
      full_screen(6 + PROGRESS_BOXES, "background", "#000000", 0,
                  total_frames))
  model = lottie("av_sync_beat", frame_rate, total_frames, "beat.wav",
                 (0, total_frames), visuals)
  write_zip(os.path.join(out_dir, "av_sync_beat.zip"),
            [("data.json", json_bytes(model)),
             ("audio/beat.wav", read(wav_path))])


def make_video_sync_asset(ffmpeg, work_dir, out_dir):
  frame_rate, seconds = 30, 4
  wav_path = os.path.join(work_dir, "video_beats.wav")
  write_wav(wav_path, beeps(seconds, [(0, 1500), (1, 1000), (2, 1000),
                                      (3, 1000)]))
  rgb = [
      "color=c=black:s={0}x{0}:r={1}:d={2}".format(SIZE, frame_rate, seconds),
      "drawbox=x=0:y=0:w={0}:h={0}:color=0x20c040:t=fill:"
      "enable='lt(n,2)'".format(SIZE),
      "drawbox=x=0:y=0:w={0}:h={0}:color=white:t=fill:"
      "enable='gte(n,{1})*lt(mod(n,{1}),2)'".format(SIZE, frame_rate),
  ]
  for i in range(PROGRESS_BOXES):
    rgb.append("drawbox=x={}:y={}:w=10:h=12:color=white:t=fill:"
               "enable='gte(t,{})'".format(8 + i * 14, SIZE - 20,
                                           seconds * i / PROGRESS_BOXES))
  # The alpha region on the left is opaque; the color region is on the right.
  graph = ("color=c=white:s={0}x{0}:r={1}:d={2}[a];{3}[rgb];"
           "[a][rgb]hstack=inputs=2,format=yuv420p[v]").format(
               SIZE, frame_rate, seconds, ",".join(rgb))
  video_path = os.path.join(work_dir, "video.mp4")
  run_ffmpeg(ffmpeg, [
      "-i", wav_path, "-filter_complex", graph, "-map", "[v]", "-map", "0:a",
      "-map_metadata", "-1", "-fflags", "+bitexact", "-flags:v", "+bitexact",
      "-flags:a", "+bitexact", "-c:v", "libx264", "-profile:v", "baseline",
      "-crf", "30", "-g", str(frame_rate), "-c:a", "aac", "-b:a", "64k",
      "-movflags", "+faststart", "-shortest", video_path
  ])
  config = {
      "portrait": {
          "path": "video.mp4",
          "aFrame": [0, 0, SIZE, SIZE],
          "rgbFrame": [SIZE, 0, SIZE, SIZE],
      }
  }
  write_zip(os.path.join(out_dir, "video_av_sync.zip"),
            [("config.json", json_bytes(config)),
             ("video.mp4", read(video_path))])


def main():
  parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
  parser.add_argument("--ffmpeg", default="ffmpeg")
  parser.add_argument("--out",
                      default=os.path.join(os.path.dirname(
                          os.path.abspath(__file__)), "assets"))
  args = parser.parse_args()
  if not shutil.which(args.ffmpeg):
    sys.exit("ffmpeg not found: " + args.ffmpeg)
  os.makedirs(args.out, exist_ok=True)
  work_dir = tempfile.mkdtemp()
  try:
    make_tone_assets(args.ffmpeg, work_dir, args.out)
    make_lottie_sync_asset(work_dir, args.out)
    make_video_sync_asset(args.ffmpeg, work_dir, args.out)
  finally:
    shutil.rmtree(work_dir)


if __name__ == "__main__":
  main()
