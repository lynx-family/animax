// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <Foundation/Foundation.h>

#import <AnimaX/LayerPropertyType.h>

NS_ASSUME_NONNULL_BEGIN

typedef NS_ENUM(NSInteger, AnimaXLayerPropertyAnimationResult) {
  AnimaXLayerPropertyAnimationResultFinished = 0,
  AnimaXLayerPropertyAnimationResultCancelled,
  AnimaXLayerPropertyAnimationResultInvalid,
};

typedef void (^AnimaXLayerPropertyAnimationCompletion)(AnimaXLayerPropertyAnimationResult result);

/// A scalar property track on an existing layer. The step time is normalized to [0, 1].
@interface AnimaXLayerPropertyAnimationTrack : NSObject

@property(nonatomic, readonly) LayerPropertyType propertyType;
@property(nonatomic, copy, readonly) NSArray<NSString *> *keyPath;
@property(nonatomic, readonly) double fromValue;
@property(nonatomic, readonly) double toValue;
/// Pass nil for linear interpolation. Visibility tracks require a step time.
@property(nonatomic, strong, readonly, nullable) NSNumber *stepAt;

- (instancetype)initWithPropertyType:(LayerPropertyType)propertyType
                             keyPath:(NSArray<NSString *> *)keyPath
                           fromValue:(double)fromValue
                             toValue:(double)toValue
                              stepAt:(nullable NSNumber *)stepAt NS_DESIGNATED_INITIALIZER;
- (instancetype)init NS_UNAVAILABLE;
+ (instancetype)new NS_UNAVAILABLE;

@end

NS_ASSUME_NONNULL_END
