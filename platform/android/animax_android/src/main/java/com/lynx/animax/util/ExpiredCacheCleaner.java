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
import java.util.ArrayDeque;
import java.util.Collections;
import java.util.UUID;
import java.util.concurrent.TimeUnit;
import java.util.regex.Pattern;

final class ExpiredCacheCleaner {
  private static final String TRASH_DIRECTORY = ".sdk-trash-v1";
  private static final Pattern TRASH_ENTRY =
      Pattern.compile("sweep_[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}");

  interface Enabled {
    boolean get();
  }

  static void cleanExpiredCache(
      File root, long processStartMillis, long nowMillis, Enabled enabled) {
    long cutoff = Math.min(processStartMillis, nowMillis - TimeUnit.DAYS.toMillis(3));
    if (root == null || cutoff <= 0 || !enabled.get() || !isDirectory(lstat(root))) {
      return;
    }
    File trash = new File(root, TRASH_DIRECTORY);
    trash.mkdir();
    StructStat trashStat = lstat(trash);
    if (!isDirectory(trashStat)) {
      return;
    }
    // A previous sweep may have stopped after detaching a package.
    File[] detached = trash.listFiles();
    if (detached != null) {
      for (File entry : detached) {
        if (!enabled.get() || !isSameDirectory(trashStat, lstat(trash))) {
          return;
        }
        if (TRASH_ENTRY.matcher(entry.getName()).matches() && isDirectory(lstat(entry))) {
          deleteTree(entry);
        }
      }
    }
    File scratch = new File(root, ".sdk-temporary-v1");
    for (File container : new File[] {root, scratch}) {
      StructStat containerStat = lstat(container);
      File[] entries = isDirectory(containerStat) ? container.listFiles() : null;
      if (entries == null) {
        continue;
      }
      for (File entry : entries) {
        if (!enabled.get()) {
          return;
        }
        if (entry.equals(trash) || entry.equals(scratch)) {
          continue;
        }
        StructStat original = lstat(entry);
        if (!isExpiredTree(entry, original, cutoff)) {
          continue;
        }
        File target = isDirectory(original) ? new File(trash, "sweep_" + UUID.randomUUID()) : null;
        // Reusing a published package refreshes its directory timestamp under this same lock.
        synchronized (AnimaXResourceLoader.class) {
          if (!enabled.get() || !isSameDirectory(trashStat, lstat(trash))
              || !isSameDirectory(containerStat, lstat(container))) {
            return;
          }
          StructStat current = lstat(entry);
          if (!isUnchangedEntry(original, current) || lastActivityMillis(current) >= cutoff) {
            continue;
          }
          if (target == null) {
            entry.delete();
            continue;
          }
          if (!entry.renameTo(target)) {
            continue;
          }
        }
        deleteTree(target);
      }
    }
  }

  private static boolean isExpiredTree(File entry, StructStat stat, long cutoff) {
    ArrayDeque<File> pending = new ArrayDeque<>();
    while (true) {
      if (stat == null || lastActivityMillis(stat) >= cutoff) {
        return false;
      }
      if (isDirectory(stat)) {
        File[] children = entry.listFiles();
        if (children == null) {
          return false;
        }
        Collections.addAll(pending, children);
      } else if (!OsConstants.S_ISREG(stat.st_mode)) {
        return false;
      }
      entry = pending.pollLast();
      if (entry == null) {
        return true;
      }
      stat = lstat(entry);
    }
  }

  private static void deleteTree(File file) {
    ArrayDeque<File> pending = new ArrayDeque<>();
    ArrayDeque<File> directories = new ArrayDeque<>();
    pending.add(file);
    while (!pending.isEmpty()) {
      File entry = pending.removeLast();
      StructStat stat = lstat(entry);
      if (isDirectory(stat)) {
        File[] children = entry.listFiles();
        if (children != null) {
          Collections.addAll(pending, children);
          directories.addFirst(entry);
        }
      } else if (stat != null) {
        entry.delete();
      }
    }
    for (File directory : directories) {
      directory.delete();
    }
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

  private static long lastActivityMillis(StructStat stat) {
    // Listing a directory can update its access time. Only count reads for ordinary files.
    boolean file = OsConstants.S_ISREG(stat.st_mode);
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O_MR1) {
      long modified = stat.st_mtime * 1000 + stat.st_mtim.tv_nsec / 1_000_000;
      // cspell:ignore atim
      return file ? Math.max(modified, stat.st_atime * 1000 + stat.st_atim.tv_nsec / 1_000_000)
                  : modified;
    }
    // Earlier Android releases expose whole seconds only, so keep the boundary second.
    long seconds = file ? Math.max(stat.st_mtime, stat.st_atime) : stat.st_mtime;
    return seconds * 1000 + 999;
  }

  private static boolean isUnchangedEntry(StructStat original, StructStat current) {
    if (current == null || original.st_dev != current.st_dev || original.st_ino != current.st_ino
        || original.st_mode != current.st_mode || original.st_mtime != current.st_mtime
        || original.st_ctime != current.st_ctime) {
      return false;
    }
    // cspell:ignore ctim
    return Build.VERSION.SDK_INT < Build.VERSION_CODES.O_MR1
        || (original.st_mtim.tv_nsec == current.st_mtim.tv_nsec
            && original.st_ctim.tv_nsec == current.st_ctim.tv_nsec);
  }
}
