// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.animax.property;

import androidx.annotation.Keep;

/** Reports request acceptance on the UI thread, not playback completion. */
@Keep
public interface VideoPlaybackCallback {
  void onResult(boolean accepted);
}
