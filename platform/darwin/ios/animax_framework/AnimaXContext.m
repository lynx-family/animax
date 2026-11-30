// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <AnimaX/AnimaXContext.h>
#import <AnimaX/AnimaXSettingService.h>
#import <AnimaX/DefaultAnimaXAbility.h>
#import <UIKit/UIKit.h>
#import "AnimaXContext+Internal.h"
#import "util/AnimaXUtils.h"

static const NSInteger AnimaXPlaybackSettingUnset = -1;

@implementation AnimaXContext {
  NSInteger _disablePlaybackOnAssetLoadFailureValue;
  NSInteger _enableDownsampleVideoValue;
  NSInteger _enableResourceLoadReportingValue;
}

+ (instancetype)contextWithDefaultAbility {
  return [[self alloc] initWithAbility:[[DefaultAnimaXAbility alloc] init]];
}

- (instancetype)initWithAbility:(BaseAnimaXAbility *)ability {
  if (self = [super init]) {
    _ability = ability;
    _scale = [UIScreen mainScreen].scale;
    _disablePlaybackOnAssetLoadFailureValue = AnimaXPlaybackSettingUnset;
    _enableDownsampleVideoValue = AnimaXPlaybackSettingUnset;
    _enableResourceLoadReportingValue = AnimaXPlaybackSettingUnset;
  }
  return self;
}

- (AnimaXMonitorAbilityDelegate *)monitorDelegate {
  return [self.ability getMonitorDelegate];
}

#pragma mark - Playback Options

- (BOOL)disablePlaybackOnAssetLoadFailure {
  return _disablePlaybackOnAssetLoadFailureValue == 1;
}

- (void)setDisablePlaybackOnAssetLoadFailure:(BOOL)enabled {
  _disablePlaybackOnAssetLoadFailureValue = enabled ? 1 : 0;
}

- (BOOL)enableDownsampleVideo {
  return _enableDownsampleVideoValue == 1;
}

- (void)setEnableDownsampleVideo:(BOOL)enabled {
  _enableDownsampleVideoValue = enabled ? 1 : 0;
}

- (BOOL)enableResourceLoadReporting {
  return _enableResourceLoadReportingValue == 1;
}

- (void)setEnableResourceLoadReporting:(BOOL)enabled {
  _enableResourceLoadReportingValue = enabled ? 1 : 0;
}

- (void)applyPlaybackSettingsDefaults {
  id<AnimaXSettingService> settings =
      (id<AnimaXSettingService>)[self.ability getService:@protocol(AnimaXSettingService)];
  if (!settings) {
    return;
  }

  if (_disablePlaybackOnAssetLoadFailureValue == AnimaXPlaybackSettingUnset) {
    _disablePlaybackOnAssetLoadFailureValue = AnimaXObjToBool(
        [settings settingValueForKey:@"ANIMAX_DISABLE_PLAYBACK_ON_ASSET_LOAD_FAILURE"]);
  }
  if (_enableDownsampleVideoValue == AnimaXPlaybackSettingUnset) {
    _enableDownsampleVideoValue =
        AnimaXObjToBool([settings settingValueForKey:@"ANIMAX_ENABLE_DOWNSAMPLE_VIDEO"]);
  }
  if (_enableResourceLoadReportingValue == AnimaXPlaybackSettingUnset) {
    _enableResourceLoadReportingValue =
        AnimaXObjToBool([settings settingValueForKey:@"ANIMAX_ENABLE_RESOURCE_CACHE_REPORT"]);
  }
}

@end
