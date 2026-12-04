// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.animax.util;

import androidx.annotation.NonNull;
import androidx.annotation.RestrictTo;
import com.lynx.animax.base.Status;
import java.io.BufferedOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

public class UnzipUtil {
  private static final String TAG = "UnzipUtil";

  @RestrictTo(RestrictTo.Scope.LIBRARY)
  public static final class ExtractedEntries {
    private final List<ZipEntry> entries = new ArrayList<>();
    private boolean reliable = true;

    public List<ZipEntry> getEntries() {
      return reliable ? entries : Collections.emptyList();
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
    ZipInputStream zipInputStream = getZipInputStream(zipFilePath);
    if (null == zipInputStream) {
      return new Status("open zip file error");
    }
    if (!makeDirectory(dstDirectoryPath)) {
      return new Status("make dst directory error");
    }

    while (true) {
      ZipEntry entry = getNextEntry(zipInputStream, extracted);
      if (null == entry) {
        break;
      }
      if (!processEntry(zipInputStream, entry, dstDirectoryPath, extracted)) {
        closeEntry(zipInputStream, extracted);
        closeZipInputStream(zipInputStream);
        return new Status("failed to extract entry: " + entry.getName());
      }
      closeEntry(zipInputStream, extracted);
    }
    closeZipInputStream(zipInputStream);
    return new Status(true);
  }

  private static ZipInputStream getZipInputStream(final String zipFilePath) {
    if (null == zipFilePath) {
      return null;
    }
    File zipFile = new File(zipFilePath);
    FileInputStream fileInputStream = null;
    try {
      fileInputStream = new FileInputStream(zipFile);
    } catch (FileNotFoundException e) {
      AnimaXLog.e(TAG, "new FileInputStream error: " + e.getMessage());
    }
    if (null == fileInputStream) {
      return null;
    }
    return new ZipInputStream(fileInputStream);
  }

  private static void closeZipInputStream(ZipInputStream zipInputStream) {
    try {
      zipInputStream.close();
    } catch (IOException e) {
      AnimaXLog.e(TAG, "zipInputStream close error: " + e.getMessage());
    }
  }

  private static boolean makeDirectory(final String directoryPath) {
    if (null == directoryPath) {
      return false;
    }
    boolean success = true;
    File directory = new File(directoryPath);
    if (!directory.exists()) {
      success = directory.mkdirs();
    }
    return success;
  }

  private static void skipReuse(ExtractedEntries extracted) {
    if (extracted != null) {
      extracted.reliable = false;
    }
  }

  private static ZipEntry getNextEntry(ZipInputStream zipInputStream, ExtractedEntries extracted) {
    ZipEntry entry = null;
    try {
      entry = zipInputStream.getNextEntry();
    } catch (IOException e) {
      AnimaXLog.e(TAG, "getNextEntry error: " + e.getMessage());
      skipReuse(extracted);
    }
    return entry;
  }

  private static void closeEntry(ZipInputStream zipInputStream, ExtractedEntries extracted) {
    try {
      zipInputStream.closeEntry();
    } catch (IOException e) {
      AnimaXLog.e(TAG, "closeEntry error: " + e.getMessage());
      skipReuse(extracted);
    }
  }

  private static boolean processEntry(ZipInputStream zipInputStream, ZipEntry entry,
      String dstDirectoryPath, ExtractedEntries extracted) {
    String name = entry.getName();
    if (null == name) {
      return false;
    }
    if (name.contains("__MACOSX") || name.contains(".DS_Store") || name.contains("../")) {
      // skip
      return true;
    }
    if (extracted != null) {
      // The stream can fill in the CRC and size when the entry is read to its end.
      extracted.entries.add(entry);
    }
    if (entry.isDirectory()) {
      File directory = new File(dstDirectoryPath + File.separator + name);
      return directory.mkdirs();
    }
    // is file - ensure parent directory exists before extracting
    File dstFile = new File(dstDirectoryPath + File.separator + name);
    File parentDir = dstFile.getParentFile();
    if (parentDir != null && !parentDir.exists()) {
      if (!parentDir.mkdirs()) {
        AnimaXLog.e(TAG, "failed to create parent directory: " + parentDir.getAbsolutePath());
        return false;
      }
    }
    return extractFile(zipInputStream, dstFile.getAbsolutePath(), extracted);
  }

  private static boolean extractFile(
      ZipInputStream zipInputStream, String dstFilePath, ExtractedEntries extracted) {
    FileOutputStream outputStream = null;
    try {
      outputStream = new FileOutputStream(dstFilePath);
    } catch (FileNotFoundException e) {
      AnimaXLog.e(TAG, "extractFile, create FileOutputStream error: " + e.getMessage());
    }
    if (null == outputStream) {
      return false;
    }
    BufferedOutputStream bufferedOutputStream = new BufferedOutputStream(outputStream);
    byte[] buffer = new byte[4096];
    int size;
    while (-1 != (size = readZipFile(zipInputStream, buffer, extracted))) {
      if (!writeToStream(buffer, size, bufferedOutputStream)) {
        skipReuse(extracted);
        break;
      }
    }
    try {
      bufferedOutputStream.close();
    } catch (IOException e) {
      AnimaXLog.e(TAG, "close bufferedOutputStream error: " + e.getMessage());
      skipReuse(extracted);
    }
    return true;
  }

  private static int readZipFile(
      ZipInputStream zipInputStream, byte[] buffer, ExtractedEntries extracted) {
    int size = -1;
    try {
      size = zipInputStream.read(buffer);
    } catch (IOException e) {
      AnimaXLog.e(TAG, "readZipFile error: " + e.getMessage());
      skipReuse(extracted);
      size = -1;
    }
    return size;
  }

  private static boolean writeToStream(byte[] buffer, int size, BufferedOutputStream stream) {
    try {
      stream.write(buffer, 0, size);
    } catch (IOException e) {
      AnimaXLog.e(TAG, "writeToStream error: " + e.getMessage());
      return false;
    }
    return true;
  }
}
