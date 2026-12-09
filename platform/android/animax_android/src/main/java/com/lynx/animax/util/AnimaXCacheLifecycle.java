// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.animax.util;

import android.app.Application;
import android.content.Context;
import android.os.Build;
import android.text.TextUtils;
import androidx.lifecycle.Lifecycle;
import androidx.lifecycle.LifecycleEventObserver;
import androidx.lifecycle.ProcessLifecycleOwner;

final class AnimaXCacheLifecycle {
  private static final LifecycleEventObserver sObserver =
      createObserver(AnimaXZipCache::onAppForeground, AnimaXZipCache::onAppBackground);

  private AnimaXCacheLifecycle() {}

  static void register(Context context) {
    AnimaXZipCache.refreshSettingsAsync();
    // AndroidX initializes its process lifecycle provider in the default application process.
    if (context == null
        || (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P
            && !TextUtils.equals(
                Application.getProcessName(), context.getApplicationInfo().processName))) {
      return;
    }
    // A Lifecycle registers the same observer only once and catches it up to its current state.
    UIThreadUtils.runOnUiThreadImmediately(
        () -> ProcessLifecycleOwner.get().getLifecycle().addObserver(sObserver));
  }

  static LifecycleEventObserver createObserver(Runnable foreground, Runnable background) {
    return (source, event) -> {
      if (event == Lifecycle.Event.ON_START) {
        foreground.run();
      } else if (event == Lifecycle.Event.ON_STOP) {
        // CREATED alone can also mean the first Activity has not started yet.
        background.run();
      }
    };
  }
}
