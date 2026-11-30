// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.animax.setting.common;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;

/** Optional fallback source for standalone AnimaX settings. */
public interface AnimaXSettingProvider {
  /** Returns a scalar or list of strings, or null when the key is unavailable. */
  @Nullable Object getValue(@NonNull String key);
}
