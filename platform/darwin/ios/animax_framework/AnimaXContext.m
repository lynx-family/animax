// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <AnimaX/AnimaXContext.h>
#import <AnimaX/AnimaXSettingService.h>
#import <AnimaX/DefaultAnimaXAbility.h>
#import <UIKit/UIKit.h>
#import "AnimaXContext+Internal.h"

static BOOL IsSettingEnabled(id<AnimaXSettingService> service, NSString *key) {
  NSObject *value = [service settingValueForKey:key];
  if ([value isKindOfClass:[NSNumber class]]) {
    return [(NSNumber *)value isEqualToNumber:@YES];
  }
  if ([value isKindOfClass:[NSString class]]) {
    NSString *text = (NSString *)value;
    return [text isEqualToString:@"1"] || [text caseInsensitiveCompare:@"true"] == NSOrderedSame;
  }
  return NO;
}

@implementation AnimaXContext

+ (instancetype)contextWithDefaultAbility {
  return [[self alloc] initWithAbility:[[DefaultAnimaXAbility alloc] init]];
}

+ (instancetype)contextForResourceLoadingWithAbility:(BaseAnimaXAbility *)ability {
  AnimaXContext *context = [[self alloc] initWithAbility:nil];
  context.ability = ability;
  return context;
}

- (instancetype)initWithAbility:(BaseAnimaXAbility *)ability {
  if (self = [super init]) {
    _ability = ability;
    _scale = [UIScreen mainScreen].scale;
    id<AnimaXSettingService> settings =
        (id<AnimaXSettingService>)[ability getService:@protocol(AnimaXSettingService)];
    _disablePlaybackOnAssetLoadFailure =
        IsSettingEnabled(settings, @"ANIMAX_DISABLE_PLAYBACK_ON_ASSET_LOAD_FAILURE");
    _enableDownsampleVideo = IsSettingEnabled(settings, @"ANIMAX_ENABLE_DOWNSAMPLE_VIDEO");
    _enableResourceLoadReporting =
        IsSettingEnabled(settings, @"ANIMAX_ENABLE_RESOURCE_CACHE_REPORT");
  }
  return self;
}

- (AnimaXMonitorAbilityDelegate *)monitorDelegate {
  return [self.ability getMonitorDelegate];
}

@end
