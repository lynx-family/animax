// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.animax.util;

import androidx.annotation.NonNull;
import androidx.annotation.RestrictTo;
import com.lynx.animax.base.Status;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.Enumeration;
import java.util.List;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

public class UnzipUtil {
  private static final String TAG = "UnzipUtil";

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static final class ExtractedEntries {
    private final List<ZipEntry> entries = new ArrayList<>();

    public List<ZipEntry> getEntries() {
      return entries;
    }
  }

  @NonNull
  public static Status unzip(final String zipFilePath, final String dstDirectoryPath) {
    return unzip(zipFilePath, dstDirectoryPath, null);
  }

  @NonNull
  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static Status unzip(
      String zipFilePath, String dstDirectoryPath, ExtractedEntries extracted) {
    if (extracted != null) {
      extracted.entries.clear();
    }
    if (zipFilePath == null || zipFilePath.isEmpty() || dstDirectoryPath == null
        || dstDirectoryPath.isEmpty()) {
      return new Status("Missing ZIP or destination path");
    }

    // STORED entries with a data descriptor have no size in the local header.
    // ZipFile gets their size and CRC from the central directory.
    try (ZipFile zip = new ZipFile(zipFilePath)) {
      File root = new File(dstDirectoryPath).getCanonicalFile();
      makeDirectory(root);
      String prefix = root.getPath() + File.separator;
      byte[] buffer = new byte[8192];
      Enumeration<? extends ZipEntry> entries = zip.entries();
      while (entries.hasMoreElements()) {
        ZipEntry entry = entries.nextElement();
        String name = entry.getName();
        // An explicit "./" entry refers to the destination we already created.
        if ("./".equals(name) || name.contains("__MACOSX") || name.contains(".DS_Store")
            || name.contains("../")) {
          continue;
        }
        File target = new File(root, name);
        if (!target.getCanonicalPath().startsWith(prefix)) {
          throw new IOException("Invalid ZIP entry path: " + name);
        }
        if (entry.isDirectory()) {
          makeDirectory(target);
        } else {
          makeDirectory(target.getParentFile());
          extractFile(zip, entry, target, buffer);
        }
        if (extracted != null) {
          extracted.entries.add(entry);
        }
      }
    } catch (IOException | IllegalArgumentException | SecurityException e) {
      if (extracted != null) {
        extracted.entries.clear();
      }
      String message = "Failed to unzip: " + e.getMessage();
      AnimaXLog.e(TAG, message);
      return new Status(message);
    }
    return new Status(true);
  }

  private static void makeDirectory(File directory) throws IOException {
    if (!directory.isDirectory() && !directory.mkdirs() && !directory.isDirectory()) {
      throw new IOException("Failed to create directory: " + directory);
    }
  }

  private static void extractFile(ZipFile zip, ZipEntry entry, File target, byte[] buffer)
      throws IOException {
    // Keep an existing file intact until its replacement is verified and closed.
    boolean replace = target.exists();
    File output = replace ? File.createTempFile("unzip-", ".tmp", target.getParentFile()) : target;
    try {
      writeEntry(zip, entry, output, buffer);
      if (replace && !output.renameTo(target)) {
        throw new IOException("Failed to replace ZIP entry: " + entry.getName());
      }
    } catch (IOException | RuntimeException e) {
      output.delete();
      throw e;
    }
  }

  private static void writeEntry(ZipFile zip, ZipEntry entry, File target, byte[] buffer)
      throws IOException {
    CRC32 crc = new CRC32();
    long written = 0;
    InputStream input = zip.getInputStream(entry);
    if (input == null) {
      throw new IOException("Missing ZIP entry: " + entry.getName());
    }
    try (InputStream in = input; FileOutputStream out = new FileOutputStream(target)) {
      int count;
      while ((count = in.read(buffer)) != -1) {
        out.write(buffer, 0, count);
        crc.update(buffer, 0, count);
        written += count;
      }
      if (written != entry.getSize() || crc.getValue() != entry.getCrc()) {
        throw new IOException("Invalid size or CRC for " + entry.getName());
      }
    }
  }
}
