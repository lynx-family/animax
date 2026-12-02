// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.animax.util;

import android.content.Context;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import androidx.annotation.RestrictTo;
import com.lynx.animax.AnimaXResourceLoader;
import com.lynx.animax.AnimaXResourceLoader.TemporaryCacheMode;
import java.io.File;
import java.util.concurrent.atomic.AtomicBoolean;

/** Controls cleanup of SDK-owned temporary files. */
public final class AnimaXZipCache {
  private static final String TAG = "AnimaXZipCache";
  private static final AtomicBoolean sLegacyCleanupRunning = new AtomicBoolean();
  private static volatile boolean sLegacyNumericCleanupEnabled;

  private AnimaXZipCache() {}

  /**
   * Enables management of SDK temporary files. Disabled by default.
   * Call before loading resources. Call cleanupLegacyCacheAsync separately to schedule a scan.
   * ZIP output directory deduplication is configured separately.
   * In-flight ZIP loads still release their temporary ZIPs after disabling.
   */
  public static void setCleanupEnabled(boolean enabled) {
    AnimaXResourceLoader.setTemporaryCacheMode(
        enabled ? TemporaryCacheMode.ZIP_AND_AUDIO : TemporaryCacheMode.DISABLED);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static boolean isCleanupEnabled() {
    return AnimaXResourceLoader.getTemporaryCacheMode() != TemporaryCacheMode.DISABLED;
  }

  /**
   * Enables cleanup of legacy numeric files in the SDK cache root. Disabled by default.
   * Enable only after a full APK upgrade has stopped old app processes, when only the SDK writes
   * to this directory and the host and SDK will never reopen these legacy paths.
   */
  public static void setLegacyNumericCleanupEnabled(boolean enabled) {
    sLegacyNumericCleanupEnabled = enabled;
  }

  private static boolean isLegacyNumericCleanupEnabled() {
    return sLegacyNumericCleanupEnabled;
  }

  /**
   * Scans the SDK's scratch directory for temporary ZIPs, audio files, and extraction leftovers
   * when cleanup is enabled. Only entries from a previous process start and last modified over
   * 7 days ago are eligible. Run the scan only when AnimaX loading and cleanup share one app
   * process.
   *
   * <p>The separate legacy numeric cleanup switch permits scanning ordinary numeric files in the
   * SDK cache root. An eligible file was last modified before the app upgrade and over 7 days ago.
   * Both scans skip entries whose filesystem access time indicates use within the last 7 days.
   * Filesystems may omit access-time updates.
   *
   * <p>Call during app idle time to minimize disk contention. The SDK must have been initialized.
   *
   * @return whether the scan was scheduled. Returns false if both switches
   *     are off, the SDK has not been initialized, or a scan is in progress.
   */
  public static boolean cleanupLegacyCacheAsync() {
    return startLegacyCacheCleanup() != null;
  }

  static Thread startLegacyCacheCleanup() {
    if ((!isCleanupEnabled() && !sLegacyNumericCleanupEnabled) || !AnimaX.inst().hasInitialized()) {
      return null;
    }
    Context appContext = AnimaX.inst().getAppContext();
    if (appContext == null || !sLegacyCleanupRunning.compareAndSet(false, true)) {
      return null;
    }

    Thread worker = new Thread(() -> {
      try {
        long now = System.currentTimeMillis();
        if (isCleanupEnabled()) {
          cleanScratchDirectory(now);
        }
        if (sLegacyNumericCleanupEnabled) {
          cleanLegacyNumericFiles(appContext, now);
        }
      } catch (RuntimeException e) {
        AnimaXLog.e(TAG, "Unable to scan SDK cache: " + e);
      } finally {
        sLegacyCleanupRunning.set(false);
      }
    }, "AnimaXZipCache");
    worker.start();
    return worker;
  }

  private static void cleanScratchDirectory(long now) {
    String path = AnimaXResourceLoader.getTemporaryCacheDirectory();
    if (path != null) {
      LegacyCacheCleaner.clean(new File(path), AnimaXResourceLoader.getTemporaryCachePrefix(), now,
          AnimaXZipCache::isCleanupEnabled);
    }
  }

  private static void cleanLegacyNumericFiles(Context context, long now) {
    PackageInfo app;
    try {
      app = context.getPackageManager().getPackageInfo(context.getPackageName(), 0);
    } catch (PackageManager.NameNotFoundException e) {
      AnimaXLog.e(TAG, "Unable to read app upgrade time: " + e);
      return;
    }
    if (app.firstInstallTime <= 0 || app.lastUpdateTime <= app.firstInstallTime
        || app.lastUpdateTime > now) {
      return;
    }
    String cacheDirectory = AnimaXResourceLoader.getCacheDirectory();
    if (cacheDirectory != null) {
      LegacyCacheCleaner.cleanLegacyNumericFiles(new File(cacheDirectory), app.lastUpdateTime, now,
          AnimaXZipCache::isLegacyNumericCleanupEnabled);
    }
  }
}
