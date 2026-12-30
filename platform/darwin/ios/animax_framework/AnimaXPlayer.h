// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <AnimaX/AnimaXLayerPropertyAnimation.h>
#import <AnimaX/AnimaXPlayerProtocol.h>

#ifdef __cplusplus
#include <memory>

namespace lynx {
namespace animax {
class AnimaXPlayer;
}
}  // namespace lynx
#endif

@protocol AnimaXCompositionListenerProtocol <NSObject>

- (void)onCompositionReady;

@end

@class UIView;

@interface AnimaXPlayer : NSObject <AnimaXPlayerProtocol>

@property(nonatomic, weak) id<AnimaXCompositionListenerProtocol> compositionListener;
@property(nonatomic, weak, nullable) UIView *lifecycleView;
@property(nonatomic, assign, readonly) CGFloat scale;

/** Start an independent Alpha Video from frame zero, or hold its current image. */
- (void)setVideoLayerPlayback:(NSString *)assetId playing:(BOOL)playing;
/** Reports whether the current composition accepted the request. */
- (void)setVideoLayerPlayback:(NSString *)assetId
                      playing:(BOOL)playing
                   completion:(void (^_Nullable)(BOOL accepted))completion;

- (instancetype)initWithContext:(AnimaXContext *)context;
- (instancetype)initWithContext:(AnimaXContext *)context scale:(CGFloat)scale;

#ifdef __cplusplus
// Platform integrations use the existing player rather than creating another
// receiver or retaining a separate native lifetime.
- (std::shared_ptr<lynx::animax::AnimaXPlayer>)getPlayerShared;
#endif

/// Animates rotation, opacity or stepped visibility tracks on an already rendered composition.
/// The completion reports the final result on the main thread.
- (void)animateLayerProperties:(NSArray<AnimaXLayerPropertyAnimationTrack *> *_Nonnull)tracks
                    durationMs:(double)durationMs
                    completion:(nullable AnimaXLayerPropertyAnimationCompletion)completion;
/// Cancels the current batch and leaves its last applied pose in place.
- (void)cancelLayerPropertyAnimation;

@end
