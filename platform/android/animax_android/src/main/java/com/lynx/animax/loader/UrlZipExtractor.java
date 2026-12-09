// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.animax.loader;

import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructStat;
import android.util.Base64;
import com.lynx.animax.AnimaXResourceLoader;
import com.lynx.animax.base.Status;
import com.lynx.animax.loader.AnimaXUnzipLoader.UnzipResult;
import com.lynx.animax.util.UnzipUtil;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.zip.ZipEntry;

final class UrlZipExtractor {
  private UrlZipExtractor() {}

  static UnzipResult extract(String archivePath, String legacyPath, String cachePrefix) {
    File staging = createStaging(archivePath);
    if (staging == null) {
      return AnimaXUnzipLoader.unzip(archivePath, legacyPath);
    }
    boolean keepStaging = false;
    try {
      UnzipUtil.ExtractedEntries extracted = new UnzipUtil.ExtractedEntries();
      Status status = UnzipUtil.unzip(archivePath, staging.getPath(), extracted);
      if (!status.mSuccess) {
        return new UnzipResult(status.mErrMsg, null);
      }
      File published = publish(staging, cachePrefix, extracted);
      keepStaging = published == null;
      return new UnzipResult(null, keepStaging ? staging.getPath() : published.getPath());
    } finally {
      if (!keepStaging) {
        deleteTree(staging);
      }
    }
  }

  private static File createStaging(String archivePath) {
    String scratchPath = AnimaXResourceLoader.getTemporaryCacheDirectory();
    File archive = new File(archivePath).getAbsoluteFile();
    File parent = archive.getParentFile();
    String name = archive.getName();
    if (scratchPath == null || !new File(scratchPath).equals(parent) || !name.endsWith(".zip")) {
      return null;
    }
    try {
      String stagingName = name.substring(0, name.length() - ".zip".length()) + ".dir";
      File staging = new File(parent.getCanonicalFile(), stagingName);
      return staging.mkdir() ? staging : null;
    } catch (IOException | SecurityException e) {
      return null;
    }
  }

  private static File publish(
      File staging, String cachePrefix, UnzipUtil.ExtractedEntries extracted) {
    try {
      Map<String, ZipEntry> entries = new TreeMap<>();
      String stagingPrefix = staging.getPath() + File.separator;
      for (ZipEntry entry : extracted.getEntries()) {
        File file = new File(staging, entry.getName());
        if (!file.getPath().startsWith(stagingPrefix) || !file.equals(file.getCanonicalFile())
            || (!entry.isDirectory() && (entry.getSize() < 0 || entry.getCrc() < 0))
            || entries.put(file.getPath().substring(stagingPrefix.length()), entry) != null) {
          return null;
        }
      }
      if (entries.isEmpty()) {
        return null;
      }
      File path = new File(cachePrefix);
      String urlMd5 = path.getName().substring("zip_".length());
      File directory =
          new File(path.getParentFile().getCanonicalFile(), directoryName(urlMd5, entries));
      if (!directory.exists()) {
        try {
          Os.rename(staging.getPath(), directory.getPath());
          return directory;
        } catch (ErrnoException e) {
          if (e.errno != OsConstants.ENOTEMPTY && e.errno != OsConstants.EEXIST) {
            return null;
          }
        }
      }
      return repairAndRefresh(staging, directory, entries) ? directory : null;
    } catch (IOException | ErrnoException | NoSuchAlgorithmException | SecurityException e) {
      return null;
    }
  }

  private static String directoryName(String urlMd5, Map<String, ZipEntry> entries)
      throws NoSuchAlgorithmException {
    MessageDigest digest = MessageDigest.getInstance("SHA-256");
    for (Map.Entry<String, ZipEntry> item : entries.entrySet()) {
      ZipEntry entry = item.getValue();
      String metadata = item.getKey() + '\0'
          + (entry.isDirectory() ? "directory" : entry.getSize() + ":" + entry.getCrc()) + '\0';
      digest.update(metadata.getBytes(StandardCharsets.UTF_8));
    }
    StringBuilder version = new StringBuilder();
    for (byte value : digest.digest()) {
      version.append(Character.forDigit((value & 0xff) >>> 4, 16));
      version.append(Character.forDigit(value & 0xf, 16));
    }
    String key = urlMd5 + '\0' + version;
    byte[] hash = digest.digest(key.getBytes(StandardCharsets.UTF_8));
    return "zip_"
        + Base64.encodeToString(hash, Base64.URL_SAFE | Base64.NO_WRAP | Base64.NO_PADDING);
  }

  private static boolean repairAndRefresh(File staging, File directory,
      Map<String, ZipEntry> entries) throws IOException, ErrnoException {
    // Serialize the first touch with the cache cleaner's final check and rename.
    AnimaXResourceLoader.PACKAGE_LOCK.lock();
    try {
      if (!OsConstants.S_ISDIR(Os.lstat(directory.getPath()).st_mode)
          || !directory.setLastModified(System.currentTimeMillis())) {
        return false;
      }
    } finally {
      AnimaXResourceLoader.PACKAGE_LOCK.unlock();
    }
    Set<File> paths = new HashSet<>();
    paths.add(directory);
    for (Map.Entry<String, ZipEntry> item : entries.entrySet()) {
      ZipEntry entry = item.getValue();
      File file = new File(directory, item.getKey());
      if (!file.equals(file.getCanonicalFile())) {
        return false;
      }
      StructStat stat = statIfPresent(file);
      if (stat == null) {
        boolean repaired = entry.isDirectory()
            ? makeDirectory(file)
            : restoreFile(staging, item.getKey(), file, entry.getSize());
        if (!repaired) {
          return false;
        }
        stat = Os.lstat(file.getPath());
      }
      boolean matches = entry.isDirectory()
          ? OsConstants.S_ISDIR(stat.st_mode)
          : OsConstants.S_ISREG(stat.st_mode) && stat.st_size == entry.getSize();
      if (!matches) {
        return false;
      }
      // The host can expire both files and directories, including implicit ZIP parents.
      for (File path = file; paths.add(path);) {
        path = path.getParentFile();
      }
    }
    long now = System.currentTimeMillis();
    for (File path : paths) {
      if (!path.setLastModified(now)) {
        return false;
      }
    }
    return true;
  }

  private static StructStat statIfPresent(File file) throws ErrnoException {
    try {
      return Os.lstat(file.getPath());
    } catch (ErrnoException e) {
      if (e.errno == OsConstants.ENOENT) {
        return null;
      }
      throw e;
    }
  }

  private static boolean makeDirectory(File path) {
    return path.isDirectory() || path.mkdirs() || path.isDirectory();
  }

  private static boolean restoreFile(File staging, String relativePath, File file, long size)
      throws IOException, ErrnoException {
    if (!makeDirectory(file.getParentFile())) {
      return false;
    }
    File temporary = File.createTempFile("repair-", ".tmp", staging);
    try {
      try (FileInputStream input = new FileInputStream(new File(staging, relativePath))) {
        try (FileOutputStream output = new FileOutputStream(temporary)) {
          byte[] buffer = new byte[32 * 1024];
          int count;
          while ((count = input.read(buffer)) != -1) {
            output.write(buffer, 0, count);
          }
        }
      }
      if (temporary.length() != size) {
        return false;
      }
      if (statIfPresent(file) == null) {
        Os.rename(temporary.getPath(), file.getPath());
      }
      return true;
    } finally {
      temporary.delete();
    }
  }

  private static void deleteTree(File path) {
    try {
      if (OsConstants.S_ISDIR(Os.lstat(path.getPath()).st_mode)) {
        File[] children = path.listFiles();
        if (children != null) {
          for (File child : children) {
            deleteTree(child);
          }
        }
      }
      path.delete();
    } catch (ErrnoException | SecurityException e) {
      // A directory left behind is eligible for the temporary cache sweep.
    }
  }
}
