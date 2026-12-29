// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <AnimaX/AnimaXServiceCenter.h>
#import <AnimaX/AnimaXServiceRegistry.h>
#include <mutex>

@interface AnimaXServiceRegistry ()
@property(nonatomic, strong) NSMutableDictionary<NSString *, id<AnimaXService>> *services;
@end

@implementation AnimaXServiceRegistry {
  // Guards the services, since compositions can be loaded on any thread, which looks up services.
  // What is removed is released after unlocking, because that can run the app's code.
  std::mutex _mutex;
}

- (instancetype)initWithScope:(AnimaXServiceScope *)scope {
  self = [super init];
  if (self) {
    _scope = scope;
    _services = [NSMutableDictionary dictionary];
  }
  return self;
}

- (nullable id<AnimaXService>)getService:(Protocol *)proto {
  if (!proto) {
    return nil;
  }

  NSString *key = NSStringFromProtocol(proto);
  // Both steps are one read, so that a service that moves between the tables is not missed. The
  // service center never calls back, so it can be locked while this is.
  std::lock_guard<std::mutex> lock(_mutex);
  // 1) Attempt retrieval from instance-level registry
  id<AnimaXService> service = self.services[key];
  // 2) If not found, fallback to global service center with the same scope
  if (!service) {
    service = [[AnimaXServiceCenter sharedInstance] getServiceWithScope:_scope protocol:proto];
  }
  return service;
}

- (void)registerService:(Protocol *)proto withImpl:(id<AnimaXService>)impl {
  if (!proto || !impl) {
    return;
  }
  NSString *key = NSStringFromProtocol(proto);
  NS_VALID_UNTIL_END_OF_SCOPE id<AnimaXService> replaced;
  {
    std::lock_guard<std::mutex> lock(_mutex);
    replaced = self.services[key];
    self.services[key] = impl;
  }
}

- (void)unregisterService:(Protocol *)proto {
  if (!proto) {
    return;
  }
  NSString *key = NSStringFromProtocol(proto);
  NS_VALID_UNTIL_END_OF_SCOPE id<AnimaXService> removed;
  {
    std::lock_guard<std::mutex> lock(_mutex);
    removed = self.services[key];
    [self.services removeObjectForKey:key];
  }
}

- (void)releaseAll {
  NS_VALID_UNTIL_END_OF_SCOPE NSDictionary *removed;
  {
    std::lock_guard<std::mutex> lock(_mutex);
    removed = [self.services copy];
    [self.services removeAllObjects];
  }
}

@end
