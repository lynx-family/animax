// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <AnimaX/AnimaXServiceCenter.h>
#import <AnimaX/DefaultAnimaXSettingService.h>
#import <objc/runtime.h>
#include <mutex>
#include "src/base/log/log.h"

@interface DefaultAnimaXSettingService (Private)
+ (instancetype)sharedInstance;
@end

@implementation AnimaXServiceCenter {
  // Guards the services, including the dictionaries in them. What is removed is released after
  // unlocking, because that can run the app's code.
  std::mutex _mutex;
  NSMutableDictionary<AnimaXServiceScope *, NSMutableDictionary<NSString *, id<AnimaXService>> *>
      *_scopedServices;
}

+ (instancetype)sharedInstance {
  static AnimaXServiceCenter *sInstance = nil;
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    sInstance = [[self alloc] initPrivate];
  });
  return sInstance;
}

- (instancetype)init {
  // Use +[AnimaXServiceCenter sharedInstance] instead.
  DCHECK(false);
  return nil;
}

- (instancetype)initPrivate {
  self = [super init];
  if (self) {
    _scopedServices = [NSMutableDictionary dictionary];
    // Initialize default scope
    _scopedServices[[AnimaXServiceScope defaultScope]] = [NSMutableDictionary dictionary];
  }
  return self;
}

#pragma mark - Public Methods

- (void)registerService:(Protocol *)proto withImpl:(id<AnimaXService>)impl {
  [self registerServiceWithScope:[AnimaXServiceScope defaultScope] protocol:proto withImpl:impl];
}

- (nullable id<AnimaXService>)getService:(Protocol *)proto {
  return [self getServiceWithScope:[AnimaXServiceScope defaultScope] protocol:proto];
}

- (void)unregisterService:(Protocol *)proto {
  [self unregisterServiceWithScope:[AnimaXServiceScope defaultScope] protocol:proto];
}

- (void)unregisterAllServices {
  [self unregisterAllServicesWithScope:[AnimaXServiceScope defaultScope]];
}

- (void)registerServiceWithScope:(AnimaXServiceScope *)scope
                        protocol:(Protocol *)proto
                        withImpl:(id<AnimaXService>)impl {
  if (!proto || !impl || !scope) {
    return;
  }

  if (protocol_isEqual(proto, @protocol(AnimaXSettingService)) &&
      [scope isEqual:[AnimaXServiceScope defaultScope]] &&
      impl != [DefaultAnimaXSettingService sharedInstance]) {
    ANIMAX_LOGE("Use DefaultAnimaXSettingService providers for default scope.");
    return;
  }

  NSString *key = NSStringFromProtocol(proto);
  {
    std::lock_guard<std::mutex> lock(_mutex);
    NSMutableDictionary<NSString *, id<AnimaXService>> *servicesForScope = _scopedServices[scope];
    if (!servicesForScope) {
      servicesForScope = [NSMutableDictionary dictionary];
      _scopedServices[scope] = servicesForScope;
    }
    if (!servicesForScope[key]) {
      servicesForScope[key] = impl;
      return;
    }
  }
  ANIMAX_LOGE("Failed to register: " << key.UTF8String << " is already registered in scope "
                                     << scope.description.UTF8String);
}

- (nullable id<AnimaXService>)getServiceWithScope:(AnimaXServiceScope *)scope
                                         protocol:(Protocol *)proto {
  if (!proto || !scope) {
    return nil;
  }
  NSString *key = NSStringFromProtocol(proto);
  {
    std::lock_guard<std::mutex> lock(_mutex);
    // Retained before unlocking.
    id<AnimaXService> service = _scopedServices[scope][key];
    return service;
  }
}

- (void)unregisterServiceWithScope:(AnimaXServiceScope *)scope protocol:(Protocol *)proto {
  if (!scope || !proto) {
    return;
  }
  NSString *key = NSStringFromProtocol(proto);
  NS_VALID_UNTIL_END_OF_SCOPE id<AnimaXService> removed;
  {
    std::lock_guard<std::mutex> lock(_mutex);
    removed = _scopedServices[scope][key];
    [_scopedServices[scope] removeObjectForKey:key];
  }
}

- (void)unregisterAllServicesWithScope:(AnimaXServiceScope *)scope {
  if (!scope) {
    return;
  }
  NS_VALID_UNTIL_END_OF_SCOPE NSDictionary *removed;
  {
    std::lock_guard<std::mutex> lock(_mutex);
    removed = _scopedServices[scope];
    [_scopedServices removeObjectForKey:scope];
  }
}

@end
