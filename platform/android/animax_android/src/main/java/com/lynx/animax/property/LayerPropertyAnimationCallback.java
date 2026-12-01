// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.animax.property;

import androidx.annotation.Keep;

/** Receives one terminal result on the UI thread for a property animation command. */
@Keep
public interface LayerPropertyAnimationCallback {
  int FINISHED = 0;
  int CANCELLED = 1;
  int INVALID = 2;

  /** Finished means the final frame was submitted; it is not a display presentation fence. */
  void onComplete(int result);
}
