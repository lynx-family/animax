// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <AnimaX/AnimaXService.h>

NS_ASSUME_NONNULL_BEGIN

/// Provides synchronous reads of settings for AnimaX.
@protocol AnimaXSettingService <AnimaXService>
/// Returns the value for the given key, or nil if unavailable. The value type depends on the key.
- (nullable id)settingValueForKey:(NSString *)key;
@end

NS_ASSUME_NONNULL_END
