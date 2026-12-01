// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
package com.lynx.animax.property;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;

/** A scalar property track driven by the player's independent animation clock. */
public final class LayerPropertyAnimationTrack {
  @NonNull private final LayerPropertyType mType;
  @NonNull private final AnimaXKeyPath mKeyPath;
  private final double mFrom;
  private final double mTo;
  @Nullable private final Double mStepAt;

  /** Creates a linearly interpolated numeric track. */
  public LayerPropertyAnimationTrack(
      @NonNull LayerPropertyType type, @NonNull AnimaXKeyPath keyPath, double from, double to) {
    this(type, keyPath, from, to, null);
  }

  /**
   * Creates a track. A non-null stepAt switches from from to to at normalized progress [0, 1].
   * Visibility uses values 0 and 1 and requires stepAt.
   */
  public LayerPropertyAnimationTrack(@NonNull LayerPropertyType type,
      @NonNull AnimaXKeyPath keyPath, double from, double to, @Nullable Double stepAt) {
    if (type == null || keyPath == null) {
      throw new IllegalArgumentException("Track type and key path are required.");
    }
    mType = type;
    mKeyPath = new AnimaXKeyPath(keyPath.getKeysList().toArray(new String[0]));
    mFrom = from;
    mTo = to;
    mStepAt = stepAt;
  }

  @NonNull
  public LayerPropertyType getType() {
    return mType;
  }

  @NonNull
  public AnimaXKeyPath getKeyPath() {
    return mKeyPath;
  }

  public double getFrom() {
    return mFrom;
  }

  public double getTo() {
    return mTo;
  }

  @Nullable
  public Double getStepAt() {
    return mStepAt;
  }
}
