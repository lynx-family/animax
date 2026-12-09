// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.animax.loader;

import android.content.Context;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.text.TextUtils;
import androidx.annotation.Keep;
import com.lynx.animax.AnimaXResourceLoader;
import com.lynx.animax.base.CalledByNative;
import com.lynx.animax.base.Status;
import com.lynx.animax.util.AnimaX;
import com.lynx.animax.util.AnimaXZipCache;
import com.lynx.animax.util.UnzipUtil;
import java.io.File;
import java.util.UUID;

public class AnimaXUnzipLoader {
  private static volatile boolean sZipDirectoryDeduplicationEnabled;

  /** Fallback for managed ZIP directory deduplication when the SDK setting is absent. */
  public static void setZipDirectoryDeduplicationEnabled(boolean enabled) {
    sZipDirectoryDeduplicationEnabled = enabled;
  }

  @Keep
  public static class UnzipResult {
    private String error;
    private String path;

    // Constructor
    public UnzipResult(String error, String path) {
      this.error = error;
      this.path = path;
    }

    // Getters
    public String getError() {
      return error;
    }

    public String getPath() {
      return path;
    }

    // Setters
    public void setError(String error) {
      this.error = error;
    }

    public void setPath(String path) {
      this.path = path;
    }
  }

  @CalledByNative
  public static String getError(UnzipResult result) {
    return result.getError();
  }

  @CalledByNative
  public static String getPath(UnzipResult result) {
    return result.getPath();
  }

  @CalledByNative
  public static UnzipResult unzip(final String zippedFilePath, final String unzippedFilePath) {
    if (null == zippedFilePath || zippedFilePath.isEmpty()) {
      return new UnzipResult("ZippedFilePath is null.", null);
    }
    if (null == unzippedFilePath || unzippedFilePath.isEmpty()) {
      return new UnzipResult("UnzippedFilePath is null.", null);
    }

    String outputPath = prepareLegacyOutput(unzippedFilePath);
    Status status = UnzipUtil.unzip(zippedFilePath, outputPath);

    if (!status.mSuccess) {
      return new UnzipResult(status.mErrMsg, null);
    }

    return new UnzipResult(null, outputPath);
  }

  private static String prepareLegacyOutput(String path) {
    File directory = new File(path);
    File parent = directory.getParentFile();
    if (parent == null || !"animax".equals(parent.getName())
        || !TextUtils.isDigitsOnly(directory.getName())) {
      return path;
    }
    Context context = AnimaX.inst().getAppContext();
    File cache = context == null ? null : context.getCacheDir();
    if (cache == null || !cache.equals(parent.getParentFile())) {
      return path;
    }
    // A sweep that already started may still detach this directory after its setting changes.
    // Rewriting an existing ZIP entry does not refresh the directory's modification time.
    AnimaXResourceLoader.PACKAGE_LOCK.lock();
    try {
      if (!OsConstants.S_ISDIR(Os.lstat(path).st_mode)
          || directory.setLastModified(System.currentTimeMillis())) {
        return path;
      }
    } catch (ErrnoException e) {
      if (e.errno == OsConstants.ENOENT) {
        return path; // The sweep moved it first. UnzipUtil will recreate it.
      }
    } finally {
      AnimaXResourceLoader.PACKAGE_LOCK.unlock();
    }
    // If the old directory cannot be marked in use, extract into a fresh cache entry.
    return new File(parent, "tmp_" + UUID.randomUUID() + ".dir").getPath();
  }

  @CalledByNative
  static UnzipResult unzipForCache(String zippedFilePath, String legacyPath, String cachePrefix) {
    if (!AnimaXZipCache.isDirectoryDeduplicationEnabled(sZipDirectoryDeduplicationEnabled)) {
      return unzip(zippedFilePath, legacyPath);
    }
    return UrlZipExtractor.extract(zippedFilePath, legacyPath, cachePrefix);
  }
}
