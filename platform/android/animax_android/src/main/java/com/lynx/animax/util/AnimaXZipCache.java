// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.animax.util;

import android.content.Context;
import androidx.annotation.RestrictTo;
import com.lynx.animax.AnimaXResourceLoader;
import com.lynx.animax.AnimaXResourceLoader.TemporaryCacheMode;
import java.io.File;
import java.util.concurrent.Future;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.ThreadPoolExecutor;
import java.util.concurrent.TimeUnit;

/** Controls temporary ZIP release and idle-time cache expiration. */
public final class AnimaXZipCache {
  private static final String TAG = "AnimaXZipCache";
  private static final ThreadPoolExecutor sWorker = new ThreadPoolExecutor(
      0, 1, 5, TimeUnit.SECONDS, new LinkedBlockingQueue<>(), task -> new Thread(task, TAG));
  private static volatile boolean sFullCacheCleanupEnabled;

  private AnimaXZipCache() {}

  /**
   * Fallback for temporary ZIP release when the SDK cleanup setting is absent.
   * Call before loading resources. In-flight loads still release their ZIPs after disabling.
   */
  public static void setCleanupEnabled(boolean enabled) {
    AnimaXResourceLoader.setTemporaryCacheMode(
        enabled ? TemporaryCacheMode.ZIP_ONLY : TemporaryCacheMode.DISABLED);
  }

  /**
   * Fallback for manual cache expiration when the SDK cleanup setting is absent.
   * Disabled by default. Configure before resource loading. Enable only if the host can rebuild
   * everything under cache/animax and coordinates cleanup with other users of the directory.
   */
  public static void setFullCacheCleanupEnabled(boolean enabled) {
    sFullCacheCleanupEnabled = enabled;
    if (!enabled && !isFullCacheCleanupEnabled()) {
      onAppForeground();
    }
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static boolean isFullCacheCleanupEnabled() {
    return isTemporaryZipCleanupEnabled(sFullCacheCleanupEnabled);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static boolean isTemporaryZipCleanupEnabled(boolean fallback) {
    Boolean setting = CacheSettings.cleanup;
    return setting != null ? setting : fallback;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static boolean isDirectoryDeduplicationEnabled(boolean fallback) {
    Boolean setting = CacheSettings.deduplication;
    return setting != null ? setting : fallback;
  }

  static Future<?> refreshSettingsAsync() {
    return sWorker.submit(CacheSettings::refresh);
  }

  static void onAppForeground() {
    if (AnimaX.inst().hasInitialized()) {
      AnimaXResourceLoader.nativeCancelCacheSweep();
    }
  }

  static void onAppBackground() {
    if (AnimaX.inst().hasInitialized()) {
      AnimaXResourceLoader.nativeScheduleCacheSweep(false);
    }
  }

  // Called on the native maintenance worker, including for manual scans.
  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static String getAppCacheForSweep(boolean manual) {
    CacheSettings.refresh();
    if (!(manual ? isFullCacheCleanupEnabled() : Boolean.TRUE.equals(CacheSettings.cleanup))) {
      return null;
    }
    Context context = AnimaX.inst().getAppContext();
    try {
      File cacheDir = context == null ? null : context.getCacheDir();
      return cacheDir == null ? null : cacheDir.getAbsolutePath();
    } catch (RuntimeException unavailable) {
      // A host Context may not yet have access to application storage.
      return null;
    }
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
    return isFullCacheCleanupEnabled() && AnimaX.inst().hasInitialized()
        && AnimaX.inst().getAppContext() != null
        && AnimaXResourceLoader.nativeScheduleCacheSweep(true);
  }
}
