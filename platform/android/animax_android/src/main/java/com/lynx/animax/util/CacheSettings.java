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

  private CacheSettings() {}

  // Checking the registry does not call the host settings implementation.
  static boolean hasService() {
    AnimaXServiceCenter center = AnimaXServiceCenter.inst();
    return center.getService(IAnimaXSettingService.class) != null
        || center.getService(LYNX, IAnimaXSettingService.class) != null;
  }

  static boolean enabled(String key, boolean fallback) {
    Boolean value = readBoolean(key);
    return value != null ? value : fallback;
  }

  // Missing services and transient failures must not disable later lookups.
  @Nullable
  static Boolean readBoolean(String key) {
    try {
      AnimaXServiceCenter center = AnimaXServiceCenter.inst();
      String value = readService(center.getService(IAnimaXSettingService.class), key);
      if (value == null) {
        value = readService(center.getService(LYNX, IAnimaXSettingService.class), key);
      }
      return value == null ? null : "1".equals(value) || "true".equalsIgnoreCase(value);
    } catch (RuntimeException | LinkageError unavailable) {
      return null;
    }
  }

  // Empty means unset. Null means a lookup failed and no service returned a value.
  @Nullable
  static String readValue(String key) {
    boolean failed = false;
    for (ServiceScope scope : new ServiceScope[] {ServiceScope.DEFAULT, LYNX}) {
      try {
        String value = readService(
            AnimaXServiceCenter.inst().getService(scope, IAnimaXSettingService.class), key);
        if (value != null) {
          return value;
        }
      } catch (RuntimeException | LinkageError unavailable) {
        failed = true;
      }
    }
    return failed ? null : "";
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
