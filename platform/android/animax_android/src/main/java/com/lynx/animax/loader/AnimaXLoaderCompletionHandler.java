// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

package com.lynx.animax.loader;

import android.os.SystemClock;
import androidx.annotation.RestrictTo;
import com.lynx.animax.base.CalledByNative;
import com.lynx.animax.util.AnimaXLog;
import java.util.concurrent.atomic.AtomicBoolean;

@RestrictTo(RestrictTo.Scope.LIBRARY)
public class AnimaXLoaderCompletionHandler implements IAnimaXLoaderCompletionHandler {
  private IAnimaXLoaderCompletionHandler mResourceLoadObserver;
  // What the host reported when it completed the request, recorded before the player handles the
  // response. The player may start another request that reuses the same response object. Only
  // recorded while an observer is set.
  private long mCompleteTime;
  private String mCacheSource;
  private boolean mFromMemory;
  private boolean mRequestReused;

  void setResourceLoadObserver(IAnimaXLoaderCompletionHandler observer) {
    mResourceLoadObserver = observer;
  }

  long getCompleteTime() {
    return mCompleteTime;
  }

  String getCacheSource() {
    return mCacheSource;
  }

  boolean isFromMemory() {
    return mFromMemory;
  }

  boolean isRequestReused() {
    return mRequestReused;
  }

  private final long mNativePtr;
  private final AtomicBoolean mCompleted = new AtomicBoolean(false);
  public AnimaXLoaderCompletionHandler(long nativePtr) {
    this.mNativePtr = nativePtr;
  }

  @CalledByNative
  static public AnimaXLoaderCompletionHandler createCompletionHandler(long nativePtr) {
    return new AnimaXLoaderCompletionHandler(nativePtr);
  }

  @Override
  public void onComplete(AnimaXLoaderResponse<?> response) {
    if (!mCompleted.getAndSet(true)) {
      IAnimaXLoaderCompletionHandler observer = mResourceLoadObserver;
      mResourceLoadObserver = null;
      if (observer != null) {
        mCompleteTime = SystemClock.elapsedRealtime();
        if (response != null) {
          mCacheSource = response.getCacheSource();
          mFromMemory = response.isFromMemory();
          mRequestReused = response.isRequestReused();
        }
      }
      nativeOnComplete(this.mNativePtr, AnimaXLoaderResponseNativeAdapter.create(response));
      if (observer != null) {
        try {
          observer.onComplete(response);
        } catch (RuntimeException ignored) {
          AnimaXLog.w("AnimaXResourceLoad", "Could not report the completed load.");
        }
      }
    }
  }

  public native void nativeOnComplete(
      long nativePtr, AnimaXLoaderResponseNativeAdapter loaderResponse);
}
