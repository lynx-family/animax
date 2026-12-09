// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.animax.util;

import android.os.AsyncTask;
import androidx.annotation.Nullable;
import androidx.annotation.RestrictTo;
import com.lynx.animax.AnimaXResourceLoader;
import com.lynx.animax.AnimaXResourceLoader.TemporaryCacheMode;
import java.util.concurrent.RejectedExecutionException;

/** Controls temporary ZIP release and idle-time cache expiration. */
public final class AnimaXCache {
  static final AnimaXAppStatusManager.AppStatusChangeListener APP_STATUS_LISTENER =
      new AnimaXAppStatusManager.AppStatusChangeListener() {
        @Override
        public void onAppForeground() {
          AnimaXCache.onAppForeground();
        }

        @Override
        public void onAppBackground() {
          AnimaXCache.onAppBackground();
        }
      };

  private static volatile Boolean sCacheExpirationEnabled;

  // A foreground transition invalidates both pending lookups before cancelling native work.
  private static final Object[] PENDING_CHECKS = new Object[2];

  private AnimaXCache() {}

  /**
   * Fallback for temporary ZIP release when the SDK cleanup setting is absent.
   * Call before loading resources. In-flight loads still release their ZIPs after disabling.
   */
  public static void setTemporaryZipCleanupEnabled(boolean enabled) {
    AnimaXResourceLoader.setTemporaryCacheMode(
        enabled ? TemporaryCacheMode.ZIP_ONLY : TemporaryCacheMode.DISABLED);
  }

  /**
   * Explicitly disabling expiration vetoes both automatic and manual scans.
   * Enabling it permits manual scans when the SDK cleanup setting is absent.
   * Disabled by default. Configure before resource loading. Enable only if the host can rebuild
   * everything under cache/animax. The package lock is process-local. Hosts sharing this
   * directory across processes must coordinate access or leave expiration disabled.
   */
  public static void setCacheExpirationEnabled(boolean enabled) {
    sCacheExpirationEnabled = enabled;
    if (!enabled) {
      onAppForeground();
    }
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static boolean isCacheExpirationEnabled() {
    return Boolean.TRUE.equals(sCacheExpirationEnabled);
  }

  @Nullable
  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static String getSettingValue(String key) {
    return CacheSettings.readValue(key);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static boolean isTemporaryZipCleanupEnabled(boolean fallback) {
    return CacheSettings.enabled(CacheSettings.CLEANUP, fallback);
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static boolean isDirectoryDeduplicationEnabled(boolean fallback) {
    return CacheSettings.enabled(CacheSettings.DEDUPLICATE, fallback);
  }

  static synchronized void onAppForeground() {
    PENDING_CHECKS[0] = PENDING_CHECKS[1] = null;
    if (AnimaX.inst().hasInitialized()) {
      AnimaXResourceLoader.nativeOnAppStateChanged(false, false);
    }
  }

  static boolean onAppBackground() {
    // All processes can cancel manual work. Only a verified main process may start a scan.
    return AnimaXAppStatusManager.getInstance().isMainProcess() && resolveSetting(false);
  }

  // Resolve the platform setting off the UI thread. Forward the background event
  // only if no foreground transition invalidated the lookup in the meantime.
  @SuppressWarnings("deprecation")
  private static synchronized boolean resolveSetting(boolean manual) {
    int slot = manual ? 1 : 0;
    if (PENDING_CHECKS[slot] != null || Boolean.FALSE.equals(sCacheExpirationEnabled)
        || !AnimaX.inst().hasInitialized() || AnimaX.inst().getAppContext() == null) {
      return false;
    }
    if (!CacheSettings.hasService()) {
      return manual && isCacheExpirationEnabled()
          && AnimaXResourceLoader.nativeRequestManualSweep();
    }

    Object token = new Object();
    PENDING_CHECKS[slot] = token;
    try {
      AsyncTask.THREAD_POOL_EXECUTOR.execute(() -> {
        Boolean setting = CacheSettings.readBoolean(CacheSettings.CLEANUP);
        synchronized (AnimaXCache.class) {
          if (PENDING_CHECKS[slot] != token) {
            return;
          }
          PENDING_CHECKS[slot] = null;
          if (Boolean.FALSE.equals(sCacheExpirationEnabled)) {
            return;
          }
          if (!manual) {
            AnimaXResourceLoader.nativeOnAppStateChanged(true, Boolean.TRUE.equals(setting));
          } else if (setting != null ? setting : isCacheExpirationEnabled()) {
            AnimaXResourceLoader.nativeRequestManualSweep();
          }
        }
      });
      return true;
    } catch (RejectedExecutionException rejected) {
      PENDING_CHECKS[slot] = null;
      return false;
    }
  }

  // Called on the native maintenance worker, including for manual scans.
  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static boolean isCacheCleanupEnabled(boolean manual) {
    return CacheSettings.enabled(CacheSettings.CLEANUP, manual && isCacheExpirationEnabled())
        && !Boolean.FALSE.equals(sCacheExpirationEnabled);
  }

  /**
   * Schedules one background scan. Call during app idle time after SDK initialization.
   * A package expires only when every modification and every recorded file access is both
   * older than the configured interval (default three days) and earlier than SDK cache
   * initialization. Directories use modification time only. Shared scratch entries expire
   * individually.
   *
   * A confirmed background-to-foreground transition cancels pending and active scans.
   * A quick return before background confirmation does not cancel a manual scan.
   * Call again at the next idle opportunity if needed.
   *
   * @return whether the request was queued. A disabled setting skips the scan.
   */
  public static boolean cleanupExpiredCacheAsync() {
    return resolveSetting(true);
  }
}
