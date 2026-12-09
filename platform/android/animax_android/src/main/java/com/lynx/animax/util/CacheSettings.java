// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.animax.util;

import androidx.annotation.Nullable;
import com.lynx.animax.service.AnimaXServiceCenter;
import com.lynx.animax.service.IAnimaXSettingService;
import com.lynx.animax.service.ServiceScope;
import com.lynx.animax.setting.AnimaXSettingValue;

final class CacheSettings {
  static final String CLEANUP = "ANIMAX_ENABLE_CACHE_CLEANUP";
  static final String DEDUPLICATE = "ANIMAX_ENABLE_ZIP_DIRECTORY_DEDUPLICATION";
  // LynxAnimaX registers its settings adapter in this scope.
  private static final ServiceScope LYNX = ServiceScope.of("LynxAnimaX");

  // Written on the cache worker. Resource loading and manual scheduling only read these values.
  static volatile Boolean cleanup;
  static volatile Boolean deduplication;

  private CacheSettings() {}

  static synchronized void refresh() {
    cleanup = read(CLEANUP);
    deduplication = read(DEDUPLICATE);
  }

  @Nullable
  private static Boolean read(String key) {
    String value = AnimaX.inst().readCacheSetting(key);
    if (value == null || value.isEmpty()) {
      return null;
    }
    return "1".equals(value) || "true".equalsIgnoreCase(value);
  }

  @Nullable
  static String readRegistered(String key) {
    try {
      AnimaXServiceCenter center = AnimaXServiceCenter.inst();
      String value = readService(center.getService(IAnimaXSettingService.class), key);
      return value != null ? value
                           : readService(center.getService(LYNX, IAnimaXSettingService.class), key);
    } catch (RuntimeException | LinkageError unavailable) {
      // Some hosts initialize optional service implementations on the first lookup.
      return null;
    }
  }

  @Nullable
  private static String readService(@Nullable IAnimaXSettingService service, String key) {
    if (service == null) {
      return null;
    }
    AnimaXSettingValue value = service.getValueByKey(key);
    if (value != null && value.isBoolean()) {
      return Boolean.toString(value.getBooleanOrFalse());
    }
    String text = value == null ? "" : value.getStringOrEmpty();
    return text.isEmpty() ? null : text;
  }
}
