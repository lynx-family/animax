// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.animax.property;

import androidx.annotation.Keep;

/** Receives layer bounds on the UI thread. A failed lookup returns false and zero bounds. */
@Keep
public interface LayerBoundsCallback {
  void onResult(boolean success, float x, float y, float width, float height);
}
