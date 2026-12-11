// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.animax.setting.common;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import com.lynx.animax.service.IAnimaXSettingService;
import com.lynx.animax.setting.AnimaXSettingValue;
import com.lynx.animax.util.AnimaXLog;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collection;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.atomic.AtomicReference;
import org.json.JSONArray;
import org.json.JSONObject;

/** Default standalone settings backed by optional AB and host Settings providers. */
public class AnimaXCommonSettingService implements IAnimaXSettingService {
  private static final ConcurrentHashMap<String, Object> sMockValues = new ConcurrentHashMap<>();
  private static final AtomicReference<AnimaXSettingProvider> sABExperimentProvider =
      new AtomicReference<>(loadDefaultABExperimentProvider());
  @Nullable private static volatile AnimaXSettingProvider sHostProvider;

  /** Sets the AB provider. Returns whether the provider was set. */
  public static boolean setABExperimentProviderIfUnset(@Nullable AnimaXSettingProvider provider) {
    return provider != null && sABExperimentProvider.compareAndSet(null, provider);
  }

  /** Sets or clears the optional host Settings source. */
  public static void setHostSettingProvider(@Nullable AnimaXSettingProvider provider) {
    sHostProvider = provider;
  }

  /** Sets or clears a mock override. */
  public static void setMockValue(@NonNull String key, @Nullable Object value) {
    if (value == null) {
      sMockValues.remove(key);
    } else {
      sMockValues.put(key, value);
    }
  }

  @Override
  public AnimaXSettingValue getValueByKey(String key) {
    if (key == null || key.isEmpty()) {
      return AnimaXSettingValue.empty();
    }
    Object value = sMockValues.get(key);
    if (value == null) {
      value = stringValueForKeyFromABExperiment(key);
    }
    AnimaXSettingProvider provider = sHostProvider;
    if ((value == null || value == JSONObject.NULL) && provider != null) {
      try {
        value = provider.getValue(key);
      } catch (RuntimeException e) {
        AnimaXLog.w("AnimaXCommonSettingService", "Host setting read failed for " + key);
      }
    }
    return toSettingValue(value);
  }

  @Nullable
  private String stringValueForKeyFromABExperiment(String key) {
    AnimaXSettingProvider provider = sABExperimentProvider.get();
    if (provider == null) {
      return null;
    }
    Object value = provider.getValue(key);
    return value instanceof String && !"".equals(value) ? (String) value : null;
  }

  @Nullable
  private static AnimaXSettingProvider loadDefaultABExperimentProvider() {
    try {
      return Class.forName("com.lynx.animax.setting.china.AnimaXChinaABExperimentProvider")
          .asSubclass(AnimaXSettingProvider.class)
          .getConstructor()
          .newInstance();
    } catch (ClassNotFoundException ignored) {
      // Only the domestic AAR provides this class.
    } catch (ReflectiveOperationException | LinkageError | ClassCastException e) {
      AnimaXLog.w("AnimaXCommonSettingService", "Failed to load the default AB provider: " + e);
    }
    return null;
  }

  private static AnimaXSettingValue toSettingValue(@Nullable Object value) {
    if (value instanceof String) {
      return AnimaXSettingValue.fromString((String) value);
    }
    if (value instanceof Boolean) {
      return AnimaXSettingValue.fromBoolean((Boolean) value);
    }
    if (value instanceof Byte || value instanceof Short || value instanceof Integer
        || value instanceof Long) {
      return AnimaXSettingValue.fromLong(((Number) value).longValue());
    }
    if (value instanceof Float || value instanceof Double) {
      return AnimaXSettingValue.fromDouble(((Number) value).doubleValue());
    }
    if (value instanceof Object[]) {
      value = Arrays.asList((Object[]) value);
    }
    if (value instanceof Collection<?>) {
      Collection<?> collection = (Collection<?>) value;
      ArrayList<String> strings = new ArrayList<>(collection.size());
      for (Object item : collection) {
        if (!(item instanceof String)) {
          return AnimaXSettingValue.empty();
        }
        strings.add((String) item);
      }
      return AnimaXSettingValue.fromCollection(strings);
    }
    if (value instanceof JSONArray) {
      JSONArray array = (JSONArray) value;
      ArrayList<String> strings = new ArrayList<>(array.length());
      for (int i = 0; i < array.length(); i++) {
        Object item = array.opt(i);
        if (!(item instanceof String)) {
          return AnimaXSettingValue.empty();
        }
        strings.add((String) item);
      }
      return AnimaXSettingValue.fromCollection(strings);
    }
    return AnimaXSettingValue.empty();
  }
}
