// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.animax.util;

import android.os.Build;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructStat;
import com.lynx.animax.AnimaXResourceLoader;
import java.io.File;
import java.util.concurrent.TimeUnit;
import java.util.regex.Pattern;

final class LegacyCacheCleaner {
  private static final long MINIMUM_AGE_MILLIS = TimeUnit.DAYS.toMillis(7);
  private static final String STARTUP_TAG = "tmp_[0-9a-f]{32}_";
  private static final String UUID_PATTERN =
      "[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}";
  // File.createTempFile's random suffix varies across Android versions.
  private static final Pattern TEMPORARY_FILE_NAME =
      Pattern.compile(STARTUP_TAG + "(?:zip_.+\\.zip|audio_.+|entry_.+\\.tmp)");
  private static final Pattern TEMPORARY_DIRECTORY_NAME =
      Pattern.compile(STARTUP_TAG + "staging_" + UUID_PATTERN);
  private static final Pattern LEGACY_NUMERIC_NAME = Pattern.compile("(?:0|[1-9][0-9]{0,19})");
  private static final String MAX_LEGACY_NUMERIC_NAME = "18446744073709551615";

  interface Enabled {
    boolean get();
  }

  static void clean(File scratchDirectory, String currentPrefix, long nowMillis, Enabled enabled) {
    long cutoff = nowMillis - MINIMUM_AGE_MILLIS;
    StructStat root = lstat(scratchDirectory);
    if (!isDirectory(root) || cutoff <= 0 || !enabled.get()) {
      return;
    }
    File[] entries = scratchDirectory.listFiles();
    if (entries == null) {
      return;
    }
    for (File entry : entries) {
      if (!enabled.get()) {
        break;
      }
      String name = entry.getName();
      if (name.startsWith(currentPrefix)) {
        continue;
      }
      boolean temporaryFile = TEMPORARY_FILE_NAME.matcher(name).matches();
      if (!temporaryFile && !TEMPORARY_DIRECTORY_NAME.matcher(name).matches()) {
        continue;
      }
      if (!isSameDirectory(root, lstat(scratchDirectory))) {
        break;
      }
      StructStat original = lstat(entry);
      if (!isEligible(original, temporaryFile, cutoff, cutoff)) {
        continue;
      }
      if (temporaryFile) {
        entry.delete();
        continue;
      }
      if (!hasOnlyOldEntries(entry, cutoff)) {
        continue;
      }
      if (!enabled.get() || !isSameDirectory(root, lstat(scratchDirectory))) {
        break;
      }
      // Listing a directory can update its access time.
      if (isUnchangedDirectory(original, lstat(entry))) {
        deleteTree(entry);
      }
    }
  }

  static void cleanLegacyNumericFiles(
      File directory, long appUpdateTimeMillis, long nowMillis, Enabled enabled) {
    if (directory == null || nowMillis <= MINIMUM_AGE_MILLIS || appUpdateTimeMillis <= 0
        || appUpdateTimeMillis > nowMillis || !enabled.get()) {
      return;
    }
    StructStat root = lstat(directory);
    if (!isDirectory(root)) {
      return;
    }
    long accessCutoff = nowMillis - MINIMUM_AGE_MILLIS;
    long modificationCutoff = Math.min(accessCutoff, appUpdateTimeMillis);

    // The host guarantees a full upgrade and no reuse of these legacy paths.
    File[] entries = directory.listFiles();
    if (entries == null) {
      return;
    }
    for (File entry : entries) {
      if (!enabled.get()) {
        break;
      }
      String name = entry.getName();
      if (!LEGACY_NUMERIC_NAME.matcher(name).matches()
          || (name.length() == MAX_LEGACY_NUMERIC_NAME.length()
              && name.compareTo(MAX_LEGACY_NUMERIC_NAME) > 0)) {
        continue;
      }
      if (!isSameDirectory(root, lstat(directory))) {
        break;
      }
      if (isEligible(lstat(entry), true, modificationCutoff, accessCutoff)) {
        AnimaXResourceLoader.nativeUnlinkLegacyCacheFile(entry.getAbsolutePath());
      }
    }
  }

  private static boolean isEligible(
      StructStat stat, boolean temporaryFile, long modificationCutoff, long accessCutoff) {
    if (stat == null || stat.st_mtime <= 0 || modifiedMillis(stat) >= modificationCutoff
        || (stat.st_atime > 0 && accessedMillis(stat) >= accessCutoff)) {
      return false;
    }
    return temporaryFile ? OsConstants.S_ISREG(stat.st_mode) && stat.st_nlink == 1
                         : isDirectory(stat);
  }

  private static boolean hasOnlyOldEntries(File directory, long cutoff) {
    File[] entries = directory.listFiles();
    if (entries == null) {
      return false;
    }
    for (File entry : entries) {
      StructStat child = lstat(entry);
      boolean directoryChild = isDirectory(child);
      if (!isEligible(child, !directoryChild, cutoff, cutoff)
          || (directoryChild && !hasOnlyOldEntries(entry, cutoff))) {
        return false;
      }
    }
    return true;
  }

  private static void deleteTree(File file) {
    StructStat stat = lstat(file);
    if (stat == null) {
      return;
    }
    if (isDirectory(stat)) {
      File[] children = file.listFiles();
      if (children == null) {
        return;
      }
      for (File child : children) {
        deleteTree(child);
      }
    }
    file.delete();
  }

  private static StructStat lstat(File file) {
    try {
      return Os.lstat(file.getAbsolutePath());
    } catch (ErrnoException ignored) {
      return null;
    }
  }

  private static boolean isDirectory(StructStat stat) {
    return stat != null && OsConstants.S_ISDIR(stat.st_mode);
  }

  private static boolean isSameDirectory(StructStat original, StructStat current) {
    return isDirectory(current) && original.st_dev == current.st_dev
        && original.st_ino == current.st_ino;
  }

  private static long modifiedMillis(StructStat stat) {
    long seconds = stat.st_mtime * 1000;
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O_MR1) {
      return seconds + stat.st_mtim.tv_nsec / 1_000_000;
    }
    // Earlier Android releases expose whole seconds only, so keep the boundary second.
    return seconds + 999;
  }

  private static long accessedMillis(StructStat stat) {
    long seconds = stat.st_atime * 1000;
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O_MR1) {
      // cspell:ignore atim
      return seconds + stat.st_atim.tv_nsec / 1_000_000;
    }
    return seconds + 999;
  }

  private static boolean isUnchangedDirectory(StructStat original, StructStat current) {
    if (!isSameDirectory(original, current) || original.st_mtime != current.st_mtime
        || original.st_ctime != current.st_ctime) {
      return false;
    }
    // cspell:ignore ctim
    return Build.VERSION.SDK_INT < Build.VERSION_CODES.O_MR1
        || (original.st_mtim.tv_nsec == current.st_mtim.tv_nsec
            && original.st_ctim.tv_nsec == current.st_ctim.tv_nsec);
  }
}
