// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/base/util/ios/lifecycle_manager.h"

#import <AnimaX/AnimaXMonitorService.h>
#import <AnimaX/AnimaXServiceCenter.h>
#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>
#include "base/include/no_destructor.h"
#include "src/base/util/expired_cache.h"
#include "src/base/util/ios/cache_package_guard.h"

// Standalone AnimaX does not link LynxServiceAPI. Use the same optional
// Trail service as LynxEnv when the host provides it.
@protocol AnimaXCacheTrail <NSObject>
+ (id<AnimaXCacheTrail>)getInstanceWithProtocol:(Protocol *)protocol;
- (NSString *)stringValueForTrailKey:(NSString *)key;
@end

@interface AnimaXPlayer (LifecycleManager)
- (void)onAppEnterForeground;
- (void)onAppEnterBackground;
@end

namespace lynx {
namespace animax {

namespace {

bool ShouldNotifyPlayer(::AnimaXPlayer *player, UIScene *scene) {
  UIView *view = player.lifecycleView;
  BOOL is_scene_notification = scene != nil;

  // Without a lifecycle view, the player cannot be matched to a UIScene. In this case, only
  // application-level notifications can be used as a fallback.
  if (!view) {
    return !is_scene_notification;
  }

  if (@available(iOS 13.0, *)) {
    UIScene *player_scene = view.window.windowScene;
    if (is_scene_notification) {
      // Scene notifications should only affect players attached to the same window scene.
      return player_scene == scene;
    } else if (player_scene == nil) {
      // Application notifications are a fallback for legacy apps or players not attached to a
      // scene yet. Players with a scene should rely on scene notifications to avoid duplicate
      // foreground/background callbacks.
      return true;
    } else {
      return false;
    }
  } else {
    // UIScene is unavailable before iOS 13, so only application-level notifications are valid.
    return !is_scene_notification;
  }
}

void SetCacheExpirationDays(NSString *days) {
  const char *bytes = [days isKindOfClass:NSString.class] ? days.UTF8String : nullptr;
  if (bytes) {
    expired_cache::SetExpirationDays(
        std::string(bytes, [days lengthOfBytesUsingEncoding:NSUTF8StringEncoding]));
  }
}

expired_cache::Request IOSCacheRequest() {
  return {[]() -> std::string {
            @autoreleasepool {
              NSString *cache =
                  NSSearchPathForDirectoriesInDomains(NSCachesDirectory, NSUserDomainMask, YES)
                      .firstObject;
              const char *path = cache.fileSystemRepresentation;
              return path ? path : "";
            }
          },
          [](const std::function<void()> &detach, bool) {
            std::unique_lock<std::shared_timed_mutex> guard(IOSPackageMutex(), std::try_to_lock);
            if (guard.owns_lock()) detach();
          },
          expired_cache::Layout::kIOS};
}

}  // namespace

bool IOSCacheCleanupEnabled() {
  // A writer and a sweep must agree on the setting for the process lifetime.
  static const bool enabled = []() -> bool {
    NSString *key = @"ANIMAX_ENABLE_CACHE_CLEANUP";
    NSString *daysKey = @"ANIMAX_CACHE_EXPIRATION_DAYS";
    Class services = NSClassFromString(@"LynxServices");
    Protocol *protocol = NSProtocolFromString(@"LynxServiceTrailProtocol");
    if (protocol && [services respondsToSelector:@selector(getInstanceWithProtocol:)]) {
      id<AnimaXCacheTrail> trail =
          [(Class<AnimaXCacheTrail>)services getInstanceWithProtocol:protocol];
      if ([trail respondsToSelector:@selector(stringValueForTrailKey:)]) {
        NSString *value = [trail stringValueForTrailKey:key];
        if (![value isKindOfClass:NSString.class] ||
            !([value isEqualToString:@"1"] || [value.lowercaseString isEqualToString:@"true"]))
          return false;
        SetCacheExpirationDays([trail stringValueForTrailKey:daysKey]);
        return true;
      }
    }
    NSUserDefaults *defaults = [NSUserDefaults standardUserDefaults];
    if (![defaults boolForKey:key]) return false;
    SetCacheExpirationDays([defaults stringForKey:daysKey]);
    return true;
  }();
  return enabled;
}

LifecycleManager &LifecycleManager::Instance() {
  static base::NoDestructor<LifecycleManager> instance;
  return *instance;
}

LifecycleManager::LifecycleManager() {
  // EnsureCacheDirectory also initializes this manager for preload-only use.
  expired_cache::CacheStartMillis();
  expired_cache::SetReporter([](const char *name, const expired_cache::SweepMetrics &metrics) {
    @autoreleasepool {
      NSString *eventName = @(name);
      NSMutableDictionary *props = [NSMutableDictionary dictionary];
      for (const auto &[key, value] : metrics) props[@(key)] = @(value);
      dispatch_async(dispatch_get_main_queue(), ^{
        id<AnimaXMonitorService> monitor =
            (id<AnimaXMonitorService>)[[AnimaXServiceCenter sharedInstance]
                getService:@protocol(AnimaXMonitorService)];
        if ([monitor respondsToSelector:@selector(reportWithName:params:)]) {
          [monitor reportWithName:eventName params:props];
        }
      });
    }
  });
  application_lifecycle_listeners_ = [NSHashTable weakObjectsHashTable];
  // Ensure the callback runs on main thread to avoid threading issues.
  listeners_ = [NSHashTable weakObjectsHashTable];
  if (@available(iOS 13.0, *)) {
    scene_foreground_observer_ = [[NSNotificationCenter defaultCenter]
        addObserverForName:UISceneWillEnterForegroundNotification
                    object:nil
                     queue:[NSOperationQueue mainQueue]
                usingBlock:^(NSNotification *_Nonnull note) {
                  UIScene *scene = (UIScene *)note.object;
                  if (![scene isKindOfClass:UIScene.class]) {
                    return;
                  }
                  this->NotifyAppEnterForeground(scene);
                }];
    scene_background_observer_ = [[NSNotificationCenter defaultCenter]
        addObserverForName:UISceneDidEnterBackgroundNotification
                    object:nil
                     queue:[NSOperationQueue mainQueue]
                usingBlock:^(NSNotification *_Nonnull note) {
                  UIScene *scene = (UIScene *)note.object;
                  if (![scene isKindOfClass:UIScene.class]) {
                    return;
                  }
                  this->NotifyAppEnterBackground(scene);
                }];
  }
  app_foreground_observer_ = [[NSNotificationCenter defaultCenter]
      addObserverForName:UIApplicationWillEnterForegroundNotification
                  object:nil
                   queue:[NSOperationQueue mainQueue]
              usingBlock:^(NSNotification *_Nonnull note) {
                expired_cache::OnAppForeground();
                this->NotifyAppEnterForeground(nil);
              }];
  app_background_observer_ = [[NSNotificationCenter defaultCenter]
      addObserverForName:UIApplicationDidEnterBackgroundNotification
                  object:nil
                   queue:[NSOperationQueue mainQueue]
              usingBlock:^(NSNotification *_Nonnull note) {
                expired_cache::OnAppBackground(IOSCacheCleanupEnabled(), IOSCacheRequest());
                this->NotifyAppEnterBackground(nil);
              }];
  application_active_observer_ = [[NSNotificationCenter defaultCenter]
      addObserverForName:UIApplicationDidBecomeActiveNotification
                  object:nil
                   queue:[NSOperationQueue mainQueue]
              usingBlock:^(NSNotification *_Nonnull note) {
                this->NotifyApplicationDidBecomeActive();
              }];
}

LifecycleManager::~LifecycleManager() {
  [[NSNotificationCenter defaultCenter] removeObserver:scene_foreground_observer_];
  [[NSNotificationCenter defaultCenter] removeObserver:scene_background_observer_];
  [[NSNotificationCenter defaultCenter] removeObserver:app_foreground_observer_];
  [[NSNotificationCenter defaultCenter] removeObserver:app_background_observer_];
  [[NSNotificationCenter defaultCenter] removeObserver:application_active_observer_];
}

void LifecycleManager::AddListener(::AnimaXPlayer *player) {
  // Ensure listener addition runs on main thread to avoid threading issues.
  if (![NSThread isMainThread]) {
    dispatch_async(dispatch_get_main_queue(), ^{
      this->AddListener(player);
    });
    return;
  }
  if (!player) {
    return;
  }
  [listeners_ addObject:player];
}

void LifecycleManager::AddApplicationLifecycleListener(
    id<AnimaXApplicationLifecycleListener> listener) {
  // Ensure listener addition runs on main thread to avoid threading issues.
  if (![NSThread isMainThread]) {
    __weak id<AnimaXApplicationLifecycleListener> weak_listener = listener;
    dispatch_async(dispatch_get_main_queue(), ^{
      id<AnimaXApplicationLifecycleListener> strong_listener = weak_listener;
      if (strong_listener) {
        this->AddApplicationLifecycleListener(strong_listener);
      }
    });
    return;
  }
  [application_lifecycle_listeners_ addObject:listener];
}

bool LifecycleManager::IsApplicationActive() const {
  return UIApplication.sharedApplication.applicationState == UIApplicationStateActive;
}

void LifecycleManager::NotifyAppEnterForeground(UIScene *scene) {
  for (::AnimaXPlayer *player in listeners_) {
    if (!ShouldNotifyPlayer(player, scene)) {
      continue;
    }
    [player onAppEnterForeground];
  }
}

void LifecycleManager::NotifyAppEnterBackground(UIScene *scene) {
  for (::AnimaXPlayer *player in listeners_) {
    if (!ShouldNotifyPlayer(player, scene)) {
      continue;
    }
    [player onAppEnterBackground];
  }
}

void LifecycleManager::NotifyApplicationDidBecomeActive() {
  NSArray<id<AnimaXApplicationLifecycleListener>> *listeners =
      [application_lifecycle_listeners_ allObjects];
  for (id<AnimaXApplicationLifecycleListener> listener in listeners) {
    [listener onAnimaXApplicationDidBecomeActive];
  }
}

}  // namespace animax
}  // namespace lynx
