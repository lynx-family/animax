// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <AnimaX/AnimaXServiceCenter.h>
#import <AnimaX/AnimaXServiceRegistry.h>
#import <XCTest/XCTest.h>

#include <atomic>
#include <memory>

@protocol AnimaXTestService <AnimaXService>
@end

@interface AnimaXTestServiceImpl : NSObject <AnimaXTestService>
@property(nonatomic, copy, nullable) dispatch_block_t onDealloc;
@end

@implementation AnimaXTestServiceImpl
- (void)dealloc {
  if (_onDealloc) {
    _onDealloc();
  }
}
@end

@interface AnimaXServiceTest : XCTestCase
@end

@implementation AnimaXServiceTest {
  AnimaXServiceScope *_scope;
}

- (void)setUp {
  [super setUp];
  // Services of other tests in the same process are left alone.
  _scope = [AnimaXServiceScope scopeWithValue:NSUUID.UUID.UUIDString];
}

- (void)testTheFirstOfConcurrentRegistrationsWins {
  AnimaXServiceCenter *center = AnimaXServiceCenter.sharedInstance;
  for (int i = 0; i < 500; ++i) {
    @autoreleasepool {
      AnimaXServiceScope *scope = [AnimaXServiceScope scopeWithValue:NSUUID.UUID.UUIDString];
      auto ready = std::make_shared<std::atomic<int>>(0);
      // Both threads register at the same moment, then look at what has been registered.
      id (^registerAndGet)(void) = ^{
        AnimaXTestServiceImpl *service = [[AnimaXTestServiceImpl alloc] init];
        ++*ready;
        while (*ready < 2) {
        }
        [center registerServiceWithScope:scope
                                protocol:@protocol(AnimaXTestService)
                                withImpl:service];
        return [center getServiceWithScope:scope protocol:@protocol(AnimaXTestService)];
      };
      __block id other;
      dispatch_group_t group = dispatch_group_create();
      dispatch_group_async(group, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        other = registerAndGet();
      });
      id service = registerAndGet();
      dispatch_group_wait(group, DISPATCH_TIME_FOREVER);
      XCTAssertNotNil(service);
      XCTAssertEqual(service, other);
      [center unregisterAllServicesWithScope:scope];
    }
  }
}

- (void)testTheFirstRegistrationWinsUntilAllAreRemoved {
  AnimaXServiceCenter *center = AnimaXServiceCenter.sharedInstance;
  AnimaXTestServiceImpl *first = [[AnimaXTestServiceImpl alloc] init];
  AnimaXTestServiceImpl *second = [[AnimaXTestServiceImpl alloc] init];
  [center registerServiceWithScope:_scope protocol:@protocol(AnimaXTestService) withImpl:first];
  [center registerServiceWithScope:_scope protocol:@protocol(AnimaXTestService) withImpl:second];
  XCTAssertEqual([center getServiceWithScope:_scope protocol:@protocol(AnimaXTestService)], first);

  [center unregisterAllServicesWithScope:_scope];
  XCTAssertNil([center getServiceWithScope:_scope protocol:@protocol(AnimaXTestService)]);
  [center registerServiceWithScope:_scope protocol:@protocol(AnimaXTestService) withImpl:second];
  XCTAssertEqual([center getServiceWithScope:_scope protocol:@protocol(AnimaXTestService)], second);
  [center unregisterAllServicesWithScope:_scope];
}

/// The service is always in the registry, in the center, or in both.
- (void)testAServiceIsFoundWhileItMovesBetweenTheRegistryAndTheCenter {
  AnimaXServiceCenter *center = AnimaXServiceCenter.sharedInstance;
  AnimaXServiceScope *scope = _scope;
  AnimaXServiceRegistry *registry = [[AnimaXServiceRegistry alloc] initWithScope:scope];
  AnimaXTestServiceImpl *service = [[AnimaXTestServiceImpl alloc] init];
  [center registerServiceWithScope:scope protocol:@protocol(AnimaXTestService) withImpl:service];

  auto missed = std::make_shared<std::atomic<int>>(0);
  dispatch_group_t group = dispatch_group_create();
  dispatch_group_async(group, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    for (int i = 0; i < 500000; ++i) {
      @autoreleasepool {
        if (![registry getService:@protocol(AnimaXTestService)]) {
          ++*missed;
        }
      }
    }
  });
  while (dispatch_group_wait(group, DISPATCH_TIME_NOW) != 0) {
    @autoreleasepool {
      [registry registerService:@protocol(AnimaXTestService) withImpl:service];
      [center unregisterServiceWithScope:scope protocol:@protocol(AnimaXTestService)];
      [center registerServiceWithScope:scope
                              protocol:@protocol(AnimaXTestService)
                              withImpl:service];
      [registry unregisterService:@protocol(AnimaXTestService)];
    }
  }
  XCTAssertEqual(missed->load(), 0);
  [center unregisterAllServicesWithScope:scope];
}

- (void)testTheRegistryCanBeReadWhileItChanges {
  AnimaXServiceRegistry *registry = [[AnimaXServiceRegistry alloc] initWithScope:_scope];
  dispatch_group_t group = dispatch_group_create();
  dispatch_group_async(group, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
    for (int i = 0; i < 100000; ++i) {
      @autoreleasepool {
        [registry getService:@protocol(AnimaXTestService)];
      }
    }
  });
  for (int i = 0; i < 100000; ++i) {
    @autoreleasepool {
      [registry registerService:@protocol(AnimaXTestService)
                       withImpl:[[AnimaXTestServiceImpl alloc] init]];
      [registry unregisterService:@protocol(AnimaXTestService)];
    }
  }
  dispatch_group_wait(group, DISPATCH_TIME_FOREVER);
  XCTAssertNil([registry getService:@protocol(AnimaXTestService)]);
}

/// The app can lock these objects for its own purposes.
- (void)testServicesAreAvailableWhileTheAppLocksTheObjects {
  AnimaXServiceCenter *center = AnimaXServiceCenter.sharedInstance;
  AnimaXServiceRegistry *registry = [[AnimaXServiceRegistry alloc] initWithScope:_scope];
  dispatch_group_t group = dispatch_group_create();
  @synchronized(center) {
    @synchronized(registry) {
      dispatch_group_async(group, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        // Not in the registry, so it is looked up in the center too.
        [registry getService:@protocol(AnimaXTestService)];
      });
      XCTAssertEqual(dispatch_group_wait(group, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)),
                     0);
    }
  }
}

/// Registers a service, removes it, and checks that another thread can use the services while it is
/// deallocated, for which the app may have to wait there.
- (void)removeServiceWith:(dispatch_block_t)remove
                 register:(void (^)(id<AnimaXService> service))add
                      get:(dispatch_block_t)get {
  __block BOOL isDeallocated = NO;
  __block BOOL isBlocked = NO;
  @autoreleasepool {
    AnimaXTestServiceImpl *service = [[AnimaXTestServiceImpl alloc] init];
    service.onDealloc = ^{
      isDeallocated = YES;
      dispatch_group_t group = dispatch_group_create();
      dispatch_group_async(group, dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), get);
      isBlocked =
          dispatch_group_wait(group, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) != 0;
    };
    add(service);
  }
  XCTAssertFalse(isDeallocated);
  @autoreleasepool {
    remove();
  }
  XCTAssertTrue(isDeallocated);
  XCTAssertFalse(isBlocked);
}

- (void)testTheRegistryIsNotLockedWhileAServiceIsDeallocated {
  AnimaXServiceRegistry *registry = [[AnimaXServiceRegistry alloc] initWithScope:_scope];
  void (^add)(id<AnimaXService>) = ^(id<AnimaXService> service) {
    [registry registerService:@protocol(AnimaXTestService) withImpl:service];
  };
  dispatch_block_t get = ^{
    [registry getService:@protocol(AnimaXTestService)];
  };
  [self
      removeServiceWith:^{
        [registry unregisterService:@protocol(AnimaXTestService)];
      }
               register:add
                    get:get];
  [self
      removeServiceWith:^{
        add([[AnimaXTestServiceImpl alloc] init]);
      }
               register:add
                    get:get];
  [self
      removeServiceWith:^{
        [registry releaseAll];
      }
               register:add
                    get:get];
}

- (void)testTheCenterIsNotLockedWhileAServiceIsDeallocated {
  AnimaXServiceCenter *center = AnimaXServiceCenter.sharedInstance;
  AnimaXServiceScope *scope = _scope;
  void (^add)(id<AnimaXService>) = ^(id<AnimaXService> service) {
    [center registerServiceWithScope:scope protocol:@protocol(AnimaXTestService) withImpl:service];
  };
  dispatch_block_t get = ^{
    [center getServiceWithScope:scope protocol:@protocol(AnimaXTestService)];
  };
  [self
      removeServiceWith:^{
        [center unregisterServiceWithScope:scope protocol:@protocol(AnimaXTestService)];
      }
               register:add
                    get:get];
  [self
      removeServiceWith:^{
        [center unregisterAllServicesWithScope:scope];
      }
               register:add
                    get:get];
}

@end
