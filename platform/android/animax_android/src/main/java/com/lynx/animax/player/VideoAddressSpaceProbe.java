// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.animax.player;

import android.media.MediaFormat;
import android.os.Build;
import android.system.Os;
import android.system.OsConstants;
import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.annotation.VisibleForTesting;
import com.lynx.animax.service.IAnimaXSettingService;
import com.lynx.animax.service.ServiceRegistry;
import com.lynx.animax.setting.AnimaXSettingValue;
import com.lynx.animax.util.AnimaXLog;
import com.lynx.animax.util.DeviceUtil;
import java.io.FileDescriptor;
import java.util.Locale;

/**
 * Checks whether a 32-bit process still has address space for the output buffers of a MediaTek
 * OMX video decoder before the decoder is started.
 *
 * <p>When a MediaTek OMX decoder renders to a surface, ACodec allocates one frame-sized buffer
 * per output slot in the app process. Some system releases write to these buffers without
 * checking the allocation, so a failed allocation crashes the process. Other vendors' OMX
 * decoders and Codec2 decoders do not allocate frame-sized buffers in the app process. The
 * probe reserves one frame-sized block per expected buffer with PROT_NONE mappings and releases
 * them right away, so it never touches memory.
 *
 * <p>The probe is off unless the {@link #SETTING_MODE} setting asks for it. In report mode a
 * failed probe is reported and the decoder starts as before; in block mode the decoder is not
 * started.
 */
final class VideoAddressSpaceProbe {
  private static final String TAG = "VideoAddressSpaceProbe";

  @VisibleForTesting static final String SETTING_MODE = "ANIMAX_VIDEO_ADDRESS_PROBE";
  @VisibleForTesting static final String SETTING_BLOCKS = "ANIMAX_VIDEO_ADDRESS_PROBE_BLOCKS";

  // MediaTek OMX HEVC decoders measured on several devices allocate six or seven frame-sized
  // output buffers.
  @VisibleForTesting static final int DEFAULT_BLOCKS = 7;
  @VisibleForTesting static final int MAX_BLOCKS = 16;

  // Decoders lay out frames with aligned strides and slice heights.
  private static final long FRAME_ALIGNMENT = 64;
  // Leaves room for vendor padding and allocator headers beyond the aligned YUV 4:2:0 frame.
  private static final long BLOCK_MARGIN_BYTES = 64 * 1024;

  private static final String DECODER_PREFIX = "OMX.MTK.";

  // Linux MAP_ANONYMOUS, the same on every Android ABI. OsConstants only exposes it since API 30,
  // and reading the field on older releases throws NoSuchFieldError.
  private static final int LINUX_MAP_ANONYMOUS = 0x20;

  enum Mode {
    OFF,
    REPORT,
    BLOCK,
  }

  static final VideoAddressSpaceProbe DISABLED = new VideoAddressSpaceProbe(Mode.OFF, 0);

  private final Mode mMode;
  private final int mBlocks;

  @VisibleForTesting
  VideoAddressSpaceProbe(@NonNull Mode mode, int blocks) {
    mMode = mode;
    mBlocks = blocks;
  }

  /** Reads the probe settings. Returns {@link #DISABLED} in a 64-bit process. */
  @NonNull
  static VideoAddressSpaceProbe fromSettings(@Nullable ServiceRegistry registry) {
    if (registry == null || !DeviceUtil.is32BitApp()) {
      return DISABLED;
    }
    IAnimaXSettingService service = registry.getService(IAnimaXSettingService.class);
    if (service == null) {
      return DISABLED;
    }
    Mode mode = parseMode(service.getValueByKey(SETTING_MODE));
    if (mode == Mode.OFF) {
      return DISABLED;
    }
    return new VideoAddressSpaceProbe(mode, parseBlocks(service.getValueByKey(SETTING_BLOCKS)));
  }

  @VisibleForTesting
  @NonNull
  static Mode parseMode(@Nullable AnimaXSettingValue value) {
    if (value == null) {
      return Mode.OFF;
    }
    String mode = value.getStringOrEmpty().trim();
    if ("report".equalsIgnoreCase(mode)) {
      return Mode.REPORT;
    }
    if ("block".equalsIgnoreCase(mode)) {
      return Mode.BLOCK;
    }
    return Mode.OFF;
  }

  @VisibleForTesting
  static int parseBlocks(@Nullable AnimaXSettingValue value) {
    long blocks = 0;
    if (value != null && value.isLong()) {
      blocks = value.getLongOrZero();
    } else if (value != null && !value.getStringOrEmpty().trim().isEmpty()) {
      try {
        blocks = Long.parseLong(value.getStringOrEmpty().trim());
      } catch (NumberFormatException e) {
        AnimaXLog.w(TAG, "Invalid " + SETTING_BLOCKS + ": " + value.getStringOrEmpty());
      }
    }
    if (blocks <= 0) {
      return DEFAULT_BLOCKS;
    }
    return (int) Math.min(blocks, MAX_BLOCKS);
  }

  boolean blocksDecoder() {
    return mMode == Mode.BLOCK;
  }

  @VisibleForTesting
  boolean appliesTo(@Nullable String decoderName) {
    return mMode != Mode.OFF && decoderName != null
        && decoderName.regionMatches(true, 0, DECODER_PREFIX, 0, DECODER_PREFIX.length());
  }

  /**
   * Probes the address space for the given decoder.
   *
   * @return A message describing the failure, or null when the probe does not apply or passes.
   */
  @Nullable
  String check(@NonNull String decoderName, @Nullable MediaFormat format) {
    if (!appliesTo(decoderName) || format == null || !format.containsKey(MediaFormat.KEY_WIDTH)
        || !format.containsKey(MediaFormat.KEY_HEIGHT)) {
      return null;
    }
    int width = format.getInteger(MediaFormat.KEY_WIDTH);
    int height = format.getInteger(MediaFormat.KEY_HEIGHT);
    long blockBytes = estimateBlockBytes(width, height);
    if (blockBytes <= 0) {
      return null;
    }
    int reserved = reserve(blockBytes, mBlocks);
    String result =
        String.format(Locale.US, "mode=%s, decoder=%s, size=%dx%d, block=%d, reserved=%d/%d",
            mMode.name().toLowerCase(Locale.US), decoderName, width, height, blockBytes, reserved,
            mBlocks);
    if (reserved >= mBlocks) {
      AnimaXLog.i(TAG, "Address space probe passed: " + result);
      return null;
    }
    // Log before the decoder starts: the report itself is sent asynchronously and may be lost
    // if the decoder then crashes the process.
    String message = "[AddressProbe] Not enough address space for decoder buffers: " + result;
    AnimaXLog.w(TAG, message);
    return message;
  }

  /** Estimates the size of one decoder output buffer for a frame. */
  @VisibleForTesting
  static long estimateBlockBytes(int width, int height) {
    if (width <= 0 || height <= 0) {
      return 0;
    }
    long alignedWidth = alignUp(width, FRAME_ALIGNMENT);
    long alignedHeight = alignUp(height, FRAME_ALIGNMENT);
    return alignedWidth * alignedHeight * 3 / 2 + BLOCK_MARGIN_BYTES;
  }

  private static long alignUp(long value, long alignment) {
    return (value + alignment - 1) / alignment * alignment;
  }

  /**
   * Reserves up to {@code blocks} blocks of {@code blockBytes} each, then releases them.
   *
   * @return How many blocks could be reserved before the first failure.
   */
  @VisibleForTesting
  static int reserve(long blockBytes, int blocks) {
    long[] addresses = new long[blocks];
    int reserved = 0;
    try {
      int mapAnonymous = Build.VERSION.SDK_INT >= Build.VERSION_CODES.R ? OsConstants.MAP_ANONYMOUS
                                                                        : LINUX_MAP_ANONYMOUS;
      // MAP_ANONYMOUS ignores the descriptor; an unset FileDescriptor is -1.
      FileDescriptor noFile = new FileDescriptor();
      for (; reserved < blocks; reserved++) {
        addresses[reserved] = Os.mmap(0, blockBytes, OsConstants.PROT_NONE,
            OsConstants.MAP_PRIVATE | mapAnonymous, noFile, 0);
      }
    } catch (Exception e) {
      // Normally ENOMEM: the next block does not fit. The probe must never fail the player, so
      // any other error also just ends the probe.
      AnimaXLog.i(TAG, "Reserved " + reserved + " of " + blocks + " blocks: " + e);
    } finally {
      for (int i = 0; i < reserved; i++) {
        try {
          Os.munmap(addresses[i], blockBytes);
        } catch (Exception e) {
          AnimaXLog.e(TAG, "Failed to release a probe block: " + e);
        }
      }
    }
    return reserved;
  }
}
