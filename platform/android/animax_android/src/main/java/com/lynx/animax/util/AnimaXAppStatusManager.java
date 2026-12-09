// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.animax.util;

import android.app.Activity;
import android.app.Application;
import android.content.ComponentCallbacks2;
import android.content.Context;
import android.content.res.Configuration;
import android.os.Build;
import android.os.Bundle;
import android.util.SparseBooleanArray;
import androidx.annotation.MainThread;
import androidx.annotation.RestrictTo;
import androidx.annotation.VisibleForTesting;
import java.util.Set;
import java.util.concurrent.CopyOnWriteArraySet;

/** Shares application visibility changes across AnimaX components. */
@RestrictTo(RestrictTo.Scope.LIBRARY)
public final class AnimaXAppStatusManager {
  public enum AppStatus { FOREGROUND, BACKGROUND }

  public interface AppStatusChangeListener {
    @MainThread void onAppForeground();
    @MainThread void onAppBackground();
  }

  private static final long BACKGROUND_DELAY_MS = 700L;
  private static final AnimaXAppStatusManager INSTANCE = new AnimaXAppStatusManager();
  private final Set<AppStatusChangeListener> mListeners = new CopyOnWriteArraySet<>();
  private volatile AppStatus mStatus = AppStatus.FOREGROUND;
  private boolean mRegistered;
  private volatile boolean mMainProcess;

  @VisibleForTesting
  AnimaXAppStatusManager() {}

  public static AnimaXAppStatusManager getInstance() {
    return INSTANCE;
  }

  synchronized void init(Context context) {
    if (mRegistered || context == null) {
      return;
    }
    Context app = context instanceof Application ? context : context.getApplicationContext();
    if (!(app instanceof Application)) {
      return;
    }
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
      String process = Application.getProcessName();
      mMainProcess = process != null && process.equals(app.getApplicationInfo().processName);
    }
    ((Application) app).registerActivityLifecycleCallbacks(mCallbacks);
    app.registerComponentCallbacks(mCallbacks);
    mRegistered = true;
  }

  boolean isMainProcess() {
    return mMainProcess;
  }

  /** Assume foreground until the system first confirms that the UI is hidden. */
  public AppStatus getAppStatus() {
    return mStatus;
  }

  /** Listeners receive only future status changes. Unregister when released. */
  public void registerAppSwitchListener(AppStatusChangeListener listener) {
    if (listener != null) {
      mListeners.add(listener);
    }
  }

  public void unregisterAppSwitchListener(AppStatusChangeListener listener) {
    mListeners.remove(listener);
  }

  @MainThread
  private void dispatch(AppStatus status) {
    if (mStatus == status) {
      return;
    }
    mStatus = status;
    // Iteration uses a snapshot so listeners can unregister during callbacks.
    for (AppStatusChangeListener listener : mListeners) {
      try {
        if (status == AppStatus.FOREGROUND) {
          listener.onAppForeground();
        } else {
          listener.onAppBackground();
        }
      } catch (RuntimeException e) {
        AnimaXLog.e("AnimaXAppStatusManager", "App status listener failed: " + e);
      }
    }
  }

  private final Callbacks mCallbacks = new Callbacks();

  private final class Callbacks
      implements Application.ActivityLifecycleCallbacks, ComponentCallbacks2 {
    // Count each started activity once without retaining it. Duplicate stops cannot
    // decrement another window's count or take the total below zero.
    private final SparseBooleanArray mStarted = new SparseBooleanArray();
    // A window already visible at registration may never send us a callback.
    private boolean mNeedsSync = true;
    // UI_HIDDEN can arrive before the last onStop.
    private boolean mUiHidden;
    private boolean mPending;
    private final Runnable mConfirmBackground = () -> {
      mPending = false;
      if (mStarted.size() == 0 && !mNeedsSync) {
        dispatch(AppStatus.BACKGROUND);
      }
    };

    private void cancelBackground() {
      mUiHidden = false;
      if (mPending) {
        UIThreadUtils.getUiThreadHandler().removeCallbacks(mConfirmBackground);
        mPending = false;
      }
    }

    @Override
    public void onActivityStarted(Activity activity) {
      cancelBackground();
      mStarted.put(System.identityHashCode(activity), true);
      dispatch(AppStatus.FOREGROUND);
    }

    @Override
    public void onActivityResumed(Activity activity) {
      if (!mStarted.get(System.identityHashCode(activity))) {
        // Registration missed onStart. Other already visible windows may be unknown.
        mNeedsSync = true;
        onActivityStarted(activity);
      } else {
        cancelBackground();
      }
    }

    @Override
    public void onActivityPaused(Activity activity) {
      if (!mStarted.get(System.identityHashCode(activity))) {
        mNeedsSync = true;
      }
    }

    @Override
    public void onActivityStopped(Activity activity) {
      int id = System.identityHashCode(activity);
      if (!mStarted.get(id)) {
        return;
      }
      mStarted.delete(id);
      if (activity.isChangingConfigurations()) {
        mUiHidden = false;
      } else if (mStarted.size() == 0 && (!mNeedsSync || mUiHidden)) {
        scheduleBackground();
      }
    }

    @Override
    public void onTrimMemory(int level) {
      if (level >= TRIM_MEMORY_UI_HIDDEN && mStarted.size() == 0) {
        scheduleBackground();
      } else if (mNeedsSync && level == TRIM_MEMORY_UI_HIDDEN) {
        mUiHidden = true;
      }
    }

    private void scheduleBackground() {
      mNeedsSync = false;
      mUiHidden = false;
      if (!mPending && mStatus != AppStatus.BACKGROUND) {
        mPending =
            UIThreadUtils.getUiThreadHandler().postDelayed(mConfirmBackground, BACKGROUND_DELAY_MS);
      }
    }

    @Override
    public void onConfigurationChanged(Configuration config) {}

    @Override
    public void onLowMemory() {}

    @Override
    public void onActivityDestroyed(Activity activity) {}

    @Override
    public void onActivityCreated(Activity activity, Bundle state) {}

    @Override
    public void onActivitySaveInstanceState(Activity activity, Bundle state) {}
  }
}
