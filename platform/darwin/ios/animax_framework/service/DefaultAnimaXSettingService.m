// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <AnimaX/AnimaXServiceCenter.h>
#import <AnimaX/DefaultAnimaXSettingService.h>

// An optional adapter adds this class method at link time.
@interface DefaultAnimaXSettingService (DefaultABProvider)
+ (AnimaXSettingProvider)defaultABExperimentProvider;
@end

@interface DefaultAnimaXSettingService ()

@property(atomic, copy, nullable, direct) AnimaXSettingProvider abExperimentProvider;
@property(atomic, copy, nullable, direct) AnimaXSettingProvider hostSettingProvider;
@property(atomic, copy, direct) NSDictionary<NSString *, NSObject *> *mockValues;

@end

@implementation DefaultAnimaXSettingService

+ (void)load {
  [[AnimaXServiceCenter sharedInstance] registerService:@protocol(AnimaXSettingService)
                                               withImpl:[self sharedInstance]];
}

+ (instancetype)sharedInstance {
  static DefaultAnimaXSettingService *service;
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    service = [DefaultAnimaXSettingService new];
  });
  return service;
}

+ (BOOL)setABExperimentProviderIfUnset:(AnimaXSettingProvider)provider {
  if (!provider) {
    return NO;
  }
  DefaultAnimaXSettingService *service = [self sharedInstance];
  @synchronized(service) {
    if (service.abExperimentProvider) {
      return NO;
    }
    service.abExperimentProvider = provider;
    return YES;
  }
}

+ (void)setHostSettingProvider:(AnimaXSettingProvider)provider {
  [self sharedInstance].hostSettingProvider = provider;
}

+ (void)setMockValues:(NSDictionary<NSString *, NSObject *> *)values {
  [self sharedInstance].mockValues = values;
}

- (id)settingValueForKey:(NSString *)key {
  id mock = self.mockValues[key];
  if (mock) {
    return mock;
  }

  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    if ([DefaultAnimaXSettingService respondsToSelector:@selector(defaultABExperimentProvider)]) {
      [DefaultAnimaXSettingService
          setABExperimentProviderIfUnset:[DefaultAnimaXSettingService defaultABExperimentProvider]];
    }
  });

  AnimaXSettingProvider abProvider = self.abExperimentProvider;
  id value = abProvider ? abProvider(key) : nil;
  if (value && value != NSNull.null) {
    return value;
  }
  AnimaXSettingProvider provider = self.hostSettingProvider;
  return provider ? provider(key) : nil;
}

@end
