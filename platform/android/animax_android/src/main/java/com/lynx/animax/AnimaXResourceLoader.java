// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.animax;

import static com.lynx.animax.util.StreamUtil.createFileInputStream;
import static com.lynx.animax.util.StreamUtil.getByteArrayFromInputStream;
import static com.lynx.animax.util.StreamUtil.saveFileFromInputStream;

import android.content.Context;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import androidx.annotation.RestrictTo;
import com.lynx.animax.base.CalledByNative;
import com.lynx.animax.util.AnimaX;
import com.lynx.animax.util.AnimaXCache;
import com.lynx.animax.util.AnimaXLog;
import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.UUID;

public class AnimaXResourceLoader {
  private static final String TAG = "AnimaXResourceLoader";

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public enum TemporaryCacheMode {
    DISABLED,
    ZIP_ONLY,
    ZIP_AND_AUDIO
  }

  private static volatile TemporaryCacheMode sTemporaryCacheMode = TemporaryCacheMode.DISABLED;

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static void setTemporaryCacheMode(TemporaryCacheMode mode) {
    sTemporaryCacheMode = mode;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static TemporaryCacheMode getTemporaryCacheMode() {
    return sTemporaryCacheMode;
  }

  // Only legacy extraction can recreate a missing directory at the same path.
  @androidx.annotation.Keep
  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static native boolean nativeRenewCachePackage(String path, boolean allowMissing);

  @androidx.annotation.Keep
  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static native void nativeOnAppStateChanged(boolean background, boolean enabled);

  @androidx.annotation.Keep
  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static native boolean nativeRequestManualSweep();

  @CalledByNative
  private static boolean isCacheCleanupEnabled(boolean manual) {
    return AnimaXCache.isCacheCleanupEnabled(manual);
  }

  @CalledByNative
  private static String getSettingValue(String key) {
    return AnimaXCache.getSettingValue(key);
  }

  @CalledByNative
  public static String getCacheDirectory() {
    Context context = AnimaX.inst().getAppContext();
    if (null == context) {
      return null;
    }
    File cacheDir;
    try {
      cacheDir = context.getCacheDir();
    } catch (RuntimeException unavailable) {
      // Application storage may not yet be accessible.
      return null;
    }
    if (null == cacheDir) {
      return null;
    }
    String cacheDirPath = cacheDir.getAbsolutePath();
    if (null == cacheDirPath) {
      return null;
    }
    File animaxCacheDir = new File(cacheDirPath, "animax");

    if (!animaxCacheDir.exists() && !animaxCacheDir.mkdirs()) {
      AnimaXLog.e(
          TAG, "Failed to make animax cache directory: " + animaxCacheDir.getAbsolutePath());
    }

    if (animaxCacheDir.exists() && animaxCacheDir.isFile()) {
      AnimaXLog.e(TAG,
          "Failed to make animax cache directory, path is a file: "
              + animaxCacheDir.getAbsolutePath());
    }

    return animaxCacheDir.getAbsolutePath();
  }

  private static final class TemporaryCachePrefix {
    static final String VALUE = "tmp_" + UUID.randomUUID().toString().replace("-", "") + "_";
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static String getTemporaryCachePrefix() {
    return TemporaryCachePrefix.VALUE;
  }

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static String getTemporaryCacheDirectory() {
    Context context = AnimaX.inst().getAppContext();
    File cacheDir = context == null ? null : context.getCacheDir();
    return cacheDir == null ? null : new File(cacheDir, "animax/.sdk-temporary-v1").getPath();
  }

  @CalledByNative
  private static String createTemporaryResourceFile(boolean zip) {
    TemporaryCacheMode mode = sTemporaryCacheMode;
    boolean managed = zip
        ? AnimaXCache.isTemporaryZipCleanupEnabled(mode != TemporaryCacheMode.DISABLED)
        : mode == TemporaryCacheMode.ZIP_AND_AUDIO;
    if (!managed) {
      return null;
    }

    try {
      return createTemporaryFile(prepareTemporaryCacheDirectory(), zip);
    } catch (IOException | SecurityException e) {
      AnimaXLog.e(TAG, "Failed to create a temporary resource file: " + e);
      return "";
    }
  }

  private static String createTemporaryFile(File directory, boolean zip) throws IOException {
    if (directory != null) {
      String prefix = getTemporaryCachePrefix() + (zip ? "zip_" : "audio_");
      try {
        return File.createTempFile(prefix, zip ? ".zip" : "", directory).getAbsolutePath();
      } catch (IOException e) {
        // The host may have removed the scratch directory after preparation.
        if (!zip || directory.exists()) {
          throw e;
        }
      }
    }
    if (!zip) {
      return null;
    }
    String cachePath = getCacheDirectory();
    if (cachePath == null) {
      return "";
    }
    return File.createTempFile("tmp_zip_", ".zip", new File(cachePath)).getAbsolutePath();
  }

  private static File prepareTemporaryCacheDirectory() {
    String path = getTemporaryCacheDirectory();
    if (path == null) {
      return null;
    }
    try {
      try {
        Os.mkdir(path, 0700);
      } catch (ErrnoException e) {
        if (e.errno != OsConstants.EEXIST) {
          throw e;
        }
      }
      return OsConstants.S_ISDIR(Os.lstat(path).st_mode) ? new File(path) : null;
    } catch (ErrnoException e) {
      return null;
    }
  }

  @CalledByNative
  public static byte[] readFile(String path) {
    FileInputStream fileInputStream = createFileInputStream(path);
    byte[] data = getByteArrayFromInputStream(fileInputStream);
    return data;
  }

  @CalledByNative
  public static boolean saveByteArrayIntoFile(String dstFilePath, byte[] data) {
    if (data == null) {
      return false;
    }
    InputStream inputStream = new ByteArrayInputStream(data);
    return saveFileFromInputStream(inputStream, dstFilePath);
  }
}
