// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <AnimaX/AnimaXSettingService.h>

NS_ASSUME_NONNULL_BEGIN

typedef id _Nullable (^AnimaXSettingProvider)(NSString *key);

@protocol AnimaXDefaultABExperimentProvider <NSObject>
+ (AnimaXSettingProvider)defaultABExperimentProvider;
@end

@interface DefaultAnimaXSettingService : NSObject <AnimaXSettingService>

/// Registers the AB provider once. Call before the first default Settings lookup.
+ (BOOL)setABExperimentProviderIfUnset:(nullable AnimaXSettingProvider)provider;

/// Sets the fallback source for keys unavailable from the AB provider.
+ (void)setHostSettingProvider:(nullable AnimaXSettingProvider)provider;

/// Replaces the mock values used before consulting the providers.
+ (void)setMockValues:(NSDictionary<NSString *, NSObject *> *)values;

@end

NS_ASSUME_NONNULL_END
