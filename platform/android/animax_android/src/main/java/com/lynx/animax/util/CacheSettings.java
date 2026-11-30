// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.animax.util;

import androidx.annotation.Nullable;
import com.lynx.animax.service.AnimaXCommonSettingService;
import com.lynx.animax.service.IAnimaXSettingService;
import com.lynx.animax.service.ServiceRegistry;
import com.lynx.animax.service.ServiceScope;
import com.lynx.animax.setting.AnimaXSettingValue;

final class CacheSettings {
  static final String CLEANUP = "ANIMAX_ENABLE_CACHE_CLEANUP";
  static final String DEDUPLICATE = "ANIMAX_ENABLE_ZIP_DIRECTORY_DEDUPLICATION";
  private static final ServiceRegistry DEFAULT = new ServiceRegistry(ServiceScope.DEFAULT);
  private static final ServiceRegistry LYNX = new ServiceRegistry(ServiceScope.of("LynxAnimaX"));

  private CacheSettings() {}

  @Nullable
  private static IAnimaXSettingService getService() {
    IAnimaXSettingService service = LYNX.getService(IAnimaXSettingService.class);
    return service != null ? service : DEFAULT.getService(IAnimaXSettingService.class);
  }

  // Skip scheduling a cleanup lookup when the built-in service has no source.
  static boolean hasService() {
    IAnimaXSettingService service = getService();
    return service != null
        && (service.getClass() != AnimaXCommonSettingService.class
            || AnimaXCommonSettingService.hasSourceForKey(CLEANUP));
  }

  static boolean enabled(String key, boolean fallback) {
    Boolean value = readBoolean(key);
    return value != null ? value : fallback;
  }

  // Missing services and transient failures must not disable later lookups.
  @Nullable
  static Boolean readBoolean(String key) {
    String value = readValue(key);
    if (value == null || value.isEmpty()) {
      return null;
    }
    return "1".equals(value) || "true".equalsIgnoreCase(value);
  }

  // Empty means unset. Null means the lookup failed.
  @Nullable
  static String readValue(String key) {
    try {
      IAnimaXSettingService service = getService();
      AnimaXSettingValue value = service == null ? null : service.getValueByKey(key);
      if (value != null && value.isBoolean()) {
        return Boolean.toString(value.getBooleanOrFalse());
      }
      return value == null ? "" : value.getStringOrEmpty();
    } catch (RuntimeException | LinkageError unavailable) {
      return null;
    }
  }
}
