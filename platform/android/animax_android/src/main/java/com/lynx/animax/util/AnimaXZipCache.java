// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.animax.util;

import android.content.Context;
import android.os.Build;
import android.os.Process;
import android.os.SystemClock;
import android.system.Os;
import android.system.OsConstants;
import androidx.annotation.RestrictTo;
import com.lynx.animax.AnimaXResourceLoader;
import com.lynx.animax.AnimaXResourceLoader.TemporaryCacheMode;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.io.IOException;
import java.util.concurrent.atomic.AtomicBoolean;

/** Controls temporary ZIP release and idle-time cache expiration. */
public final class AnimaXZipCache {
  private static final String TAG = "AnimaXZipCache";
  private static final AtomicBoolean sCleanupRunning = new AtomicBoolean();
  private static volatile boolean sFullCacheCleanupEnabled;

  private AnimaXZipCache() {}

  /**
   * Releases SDK-owned temporary ZIPs after extraction. Disabled by default.
   * Call before loading resources. In-flight loads still release their ZIPs after disabling.
   */
  public static void setCleanupEnabled(boolean enabled) {
    AnimaXResourceLoader.setTemporaryCacheMode(
        enabled ? TemporaryCacheMode.ZIP_ONLY : TemporaryCacheMode.DISABLED);
  }

  /**
   * Enables three-day expiration across the entire AnimaX cache, including published packages.
   * Disabled by default. Configure before resource loading. Enable only if the host can rebuild
   * everything under cache/animax and coordinates cleanup with other users of the directory.
   */
  public static void setFullCacheCleanupEnabled(boolean enabled) {
    sFullCacheCleanupEnabled = enabled;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static boolean isFullCacheCleanupEnabled() {
    return sFullCacheCleanupEnabled;
  }

  /**
   * Schedules one background scan. Call during app idle time after SDK initialization.
   * A package expires only when every modification and every recorded file access is both
   * more than three days old and earlier than this process start. Directories use modification
   * time only. Entries in the shared scratch directory expire individually.
   *
   * @return whether a scan was scheduled
   */
  public static boolean cleanupLegacyCacheAsync() {
    if (!sFullCacheCleanupEnabled || !AnimaX.inst().hasInitialized()) {
      return false;
    }
    Context context = AnimaX.inst().getAppContext();
    if (context == null || !sCleanupRunning.compareAndSet(false, true)) {
      return false;
    }

    new Thread(() -> {
      try {
        File parent = context.getCacheDir();
        if (parent != null) {
          long now = System.currentTimeMillis();
          ExpiredCacheCleaner.cleanExpiredCache(new File(parent, "animax"), processStartMillis(now),
              now, () -> sFullCacheCleanupEnabled);
        }
      } catch (RuntimeException e) {
        AnimaXLog.e(TAG, "Unable to scan SDK cache: " + e);
      } finally {
        sCleanupRunning.set(false);
      }
    }, "AnimaXZipCache").start();
    return true;
  }

  private static long processStartMillis(long now) {
    long start;
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
      start = Process.getStartElapsedRealtime();
    } else {
      // Android 5 and 6 expose the process start through field 22 of /proc/self/stat.
      try (BufferedReader reader = new BufferedReader(new FileReader("/proc/self/stat"))) {
        String stat = reader.readLine();
        int end = stat == null ? -1 : stat.lastIndexOf(')');
        if (end < 0) {
          return 0;
        }
        String[] fields = stat.substring(end + 1).trim().split(" +", 21);
        long ticksPerSecond = Os.sysconf(OsConstants._SC_CLK_TCK);
        if (fields.length < 20 || ticksPerSecond <= 0) {
          return 0;
        }
        start = Long.parseLong(fields[19]) * 1000 / ticksPerSecond;
      } catch (IOException | NumberFormatException | SecurityException e) {
        return 0;
      }
    }
    long elapsed = SystemClock.elapsedRealtime();
    return start > 0 && start <= elapsed ? now - (elapsed - start) : 0;
  }
}
