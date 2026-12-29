// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <AnimaX/AnimaXImageView.h>
#import <AnimaX/AnimaXKeyPath.h>
#import <AnimaX/AnimaXPropertyCallback.h>
#import <AnimaX/AnimaXValueCallback.h>
#import <AnimaX/AnimaXView.h>
#import <AnimaX/DefaultAnimaXSettingService.h>

#import <XCTest/XCTest.h>
#import <objc/runtime.h>

#import "AnimaXContext+Internal.h"
#import "AnimaXSurfaceDrawable+Internal.h"

#include <cstring>
#include <functional>
#include <memory>

#include "include/player/animax_player.h"
#include "src/model/composition_model.h"
#include "src/parser/composition_parser.h"

#pragma mark Test Classes

@interface AnimaXView (ApplicationLifecycleUnitTest)
- (void)onAnimaXApplicationDidBecomeActive;
- (BOOL)isAnimaXSurfaceCreationAllowed;
@end

@interface TestLifecycleAnimaXView : AnimaXView
@property(nonatomic, assign) BOOL surfaceCreationAllowed;
@end

@implementation TestLifecycleAnimaXView
- (BOOL)isAnimaXSurfaceCreationAllowed {
  return self.surfaceCreationAllowed;
}
@end

@interface TestPlayer : NSObject <AnimaXPlayerProtocol>
@property(nonatomic, assign) NSInteger adoptCount;
@property(nonatomic, strong) id lastDrawable;
@property(nonatomic, assign) int visibilityFlag;
@property(nonatomic, assign) BOOL hasHandleTap;
@end

@implementation TestPlayer
- (void)adoptAnimaXSurfaceDrawable:(id)drawable {
  self.lastDrawable = drawable;
  self.adoptCount++;
}
- (void)updateVisibilityState:(BOOL)visible forType:(VisibilityState)state {
  if (visible) {
    self.visibilityFlag &= ~state;
  } else {
    self.visibilityFlag |= state;
  }
}

- (void)handleTapAtPoint:(CGPoint)point {
  _hasHandleTap = YES;
}
- (int64_t)memoryUsageBytes {
  return 0;
}
- (double)progress {
  return 0;
}
@end

@interface TestStartListener : NSObject <AnimaXAnimationListener>
@property(nonatomic, copy) void (^onReadyBlock)(void);
@property(nonatomic, copy) void (^onStartBlock)(void);
@property(nonatomic, assign) BOOL didCompositionReady;
@property(nonatomic, assign) BOOL didReady;
@property(nonatomic, assign) BOOL didStart;
@end

@implementation TestStartListener
- (void)onCompositionReady:(NSDictionary *)params {
  self.didCompositionReady = YES;
}

- (void)onReady:(NSDictionary *)params {
  if (self.didReady) {
    return;
  }
  self.didReady = YES;
  if (self.onReadyBlock) {
    self.onReadyBlock();
  }
}

- (void)onStart:(NSDictionary *)params {
  if (self.didStart) {
    return;
  }
  self.didStart = YES;
  if (self.onStartBlock) {
    self.onStartBlock();
  }
}
@end

static NSString *TestEasyLottieJson() {
  return @"{\"v\":\"5.6.9\",\"fr\":25,\"ip\":0,\"op\":200,\"w\":1000,\"h\":1000,\"nm\":\""
         @"Composition 1\",\"ddd\":0,\"assets\":[],\"layers\":[{\"ddd\":0,\"ind\":1,"
         @"\"ty\":1,\"nm\":\"Intermediate Blue Solid Color 1\",\"sr\":1,\"ks\":{\"o\":{"
         @"\"a\":0,\"k\":100,\"ix\":11},\"r\":{\"a\":0,\"k\":0,\"ix\":10},\"p\":{"
         @"\"a\":0,\"k\":[500,500,0],\"ix\":2},\"a\":{\"a\":0,\"k\":[500,500,0],"
         @"\"ix\":1},\"s\":{\"a\":0,\"k\":[100,100,100],\"ix\":6}},\"ao\":0,"
         @"\"sw\":1000,\"sh\":1000,\"sc\":\"#505fec\",\"ip\":0,\"op\":200,\"st\":0,"
         @"\"bm\":0}],\"markers\":[]}";
}

static NSString *TestAmountJson() {
  return @"{\"v\":\"5.7.4\",\"fr\":30,\"ip\":0,\"op\":60,\"w\":360,\"h\":160,\"assets\":[],"
         @"\"fonts\":{\"list\":[{\"fName\":\"Roboto-Regular\",\"fFamily\":\"sans-serif\","
         @"\"fStyle\":\"Regular\",\"ascent\":75}]},\"layers\":["
         @"{\"ind\":1,\"ty\":5,\"nm\":\"symbol\",\"ip\":0,\"op\":60,\"st\":0,\"sr\":1,"
         @"\"ks\":{\"p\":{\"a\":0,\"k\":[132,100,0]},\"o\":{\"a\":0,\"k\":100},"
         @"\"a\":{\"a\":0,\"k\":[0,0,0]},\"s\":{\"a\":0,\"k\":[100,100,100]},\"r\":{\"a\":0,\"k\":"
         @"0}},"
         @"\"t\":{\"d\":{\"k\":[{\"s\":{\"t\":\"¥\",\"f\":\"Roboto-Regular\",\"s\":24,\"j\":0,"
         @"\"tr\":0,\"lh\":32,\"ls\":0,\"fc\":[0,0,0]},\"t\":0}]},"
         @"\"m\":{\"g\":1,\"a\":{\"a\":0,\"k\":[0,0]}},\"a\":[]}},"
         @"{\"ind\":2,\"ty\":5,\"nm\":\"amount\",\"ip\":0,\"op\":60,\"st\":0,\"sr\":1,"
         @"\"ks\":{\"p\":{\"a\":0,\"k\":[158,100,0]},\"o\":{\"a\":0,\"k\":100},"
         @"\"a\":{\"a\":0,\"k\":[0,0,0]},\"s\":{\"a\":0,\"k\":[100,100,100]},\"r\":{\"a\":0,\"k\":"
         @"0}},"
         @"\"t\":{\"d\":{\"k\":[{\"s\":{\"t\":\"20\",\"f\":\"Roboto-Regular\",\"s\":40,\"j\":0,"
         @"\"tr\":0,\"lh\":48,\"ls\":0,\"fc\":[0,0,0]},\"t\":0}]},"
         @"\"m\":{\"g\":1,\"a\":{\"a\":0,\"k\":[0,0]}},\"a\":[]}}]}";
}

@interface TestPositionCallback : AnimaXValueCallback
@property(nonatomic, assign) CGFloat x;
@end

@implementation TestPositionCallback
- (AnimaXValueParam *)getValue:(AnimaXFrameInfo *)frameInfo {
  return [AnimaXValueParam paramWithCoordinateX:self.x y:100];
}
@end

@interface AnimaXViewTest : XCTestCase <AnimaXPropertyCallback>
@property(nonatomic, strong) XCTestExpectation *propertyUpdated;
@property(nonatomic, strong) UIView<AnimaXViewProtocol, AnimaXPlayerProtocol> *view;
@property(nonatomic, strong) id<AnimaXPlayerProtocol> player;
@end

@implementation AnimaXViewTest

#pragma mark Test: Set Up

- (void)tearDown {
  self.view = NULL;
  [super tearDown];
}

- (void)createViewIsImageView:(BOOL)useImageView {
  BaseAnimaXAbility *ability = [[BaseAnimaXAbility alloc] init];
  AnimaXContext *ctx = [[AnimaXContext alloc] initWithAbility:ability];
  if (useImageView) {
    self.view = [[AnimaXImageView alloc] initWithContext:ctx];
    XCTAssertTrue([self.view isKindOfClass:AnimaXImageView.class]);
  } else {
    TestLifecycleAnimaXView *view = [[TestLifecycleAnimaXView alloc] initWithContext:ctx];
    view.surfaceCreationAllowed = YES;
    self.view = view;
    XCTAssertTrue([self.view isKindOfClass:AnimaXView.class]);
  }
  XCTAssertNotNil(self.view, @"Failed to create the target view.");
  XCTAssertNotNil([self.view valueForKey:@"player"]);
  self.player = [[TestPlayer alloc] init];
  [self.view setValue:self.player forKey:@"player"];
  XCTAssertNil([self.view valueForKey:@"drawable"]);
}

- (void)testInit {
  [self createViewIsImageView:NO];
}

- (void)testInitImageView {
  [self createViewIsImageView:YES];
}

- (void)testPlayerInitWithScaleDoesNotMutateContextScale {
  BaseAnimaXAbility *ability = [[BaseAnimaXAbility alloc] init];
  AnimaXContext *context = [[AnimaXContext alloc] initWithAbility:ability];
  context.scale = 2;

  AnimaXPlayer *player = [[AnimaXPlayer alloc] initWithContext:context scale:3];

  XCTAssertEqual(player.scale, 3);
  XCTAssertEqual(context.scale, 2);
}

#pragma mark Test: Native Player

- (void)loadBeforePlayback:(NSString *)json {
  XCTestExpectation *ready = [self expectationWithDescription:@"Animation ready"];
  TestStartListener *listener = [[TestStartListener alloc] init];
  listener.onReadyBlock = ^{
    [ready fulfill];
  };
  [self.view addAnimationEventListener:listener];
  [self.view setAutoplay:NO];
  [self.view setDynamicResource:YES];
  [self.view setJson:json];
  [self waitForExpectationsWithTimeout:5 handler:nil];

  XCTestExpectation *loaded = [self expectationWithDescription:@"Assets loaded"];
  [self.view loadAssetsWithCallback:^{
    XCTAssertTrue(NSThread.isMainThread);
    [loaded fulfill];
  }];
  [self waitForExpectationsWithTimeout:5 handler:nil];
  XCTAssertFalse(listener.didStart);
  XCTAssertFalse([self.view isAnimating]);
  [self.view removeAnimationEventListener:listener];
}

- (CGRect)boundsForLayer:(NSString *)name space:(AnimaXLayerBoundsSpace)space found:(BOOL)found {
  XCTestExpectation *queried = [self expectationWithDescription:@"Layer bounds"];
  __block CGRect result = CGRectZero;
  [self.view getLayerBounds:name
                      space:space
                   callback:^(BOOL success, CGRect bounds) {
                     XCTAssertTrue(NSThread.isMainThread);
                     XCTAssertEqual(success, found);
                     result = bounds;
                     [queried fulfill];
                   }];
  [self waitForExpectationsWithTimeout:5 handler:nil];
  return result;
}

- (CGRect)parentBounds:(NSString *)name {
  CGRect bounds = [self boundsForLayer:name space:AnimaXLayerBoundsSpaceParent found:YES];
  XCTAssertFalse(CGRectIsEmpty(bounds));
  return bounds;
}

- (void)testLoadAssetsAndQueryBoundsWithoutPlayback {
  AnimaXContext *context = [AnimaXContext contextWithDefaultAbility];
  context.scale = 1;
  self.view = [[AnimaXImageView alloc] initWithContext:context];
  self.view.frame = CGRectMake(0, 0, 1000, 1000);
  [self loadBeforePlayback:TestEasyLottieJson()];

  NSString *name = @"Intermediate Blue Solid Color 1";
  XCTAssertTrue(CGRectEqualToRect([self parentBounds:name], CGRectMake(0, 0, 1000, 1000)));
  CGRect root = [self boundsForLayer:name space:AnimaXLayerBoundsSpaceRoot found:YES];
  XCTAssertFalse(CGRectIsEmpty(root));
  CGRect missing = [self boundsForLayer:@"missing" space:AnimaXLayerBoundsSpaceRoot found:NO];
  XCTAssertTrue(CGRectEqualToRect(missing, CGRectZero));
  CGRect empty = [self boundsForLayer:@"" space:AnimaXLayerBoundsSpaceParent found:NO];
  XCTAssertTrue(CGRectEqualToRect(empty, CGRectZero));
}

- (id<AnimaXPropertyCallback>)propertyCallback {
  self.propertyUpdated = [self expectationWithDescription:@"Property updated"];
  return self;
}

- (void)onSuccess {
  [self.propertyUpdated fulfill];
}

- (void)onError:(NSArray<NSString *> *)messages {
  XCTFail(@"Property update failed: %@", messages);
  [self.propertyUpdated fulfill];
}

- (void)moveLayer:(AnimaXKeyPath *)path toX:(CGFloat)x {
  TestPositionCallback *position = [[TestPositionCallback alloc] init];
  position.x = x;
  [self.view addLayerPropertyCallback:LayerPropertyTypeTransformPosition
                              keyPath:path
                        valueCallback:position
                             callback:[self propertyCallback]];
  [self waitForExpectationsWithTimeout:5 handler:nil];
}

- (void)layoutTextBeforePlayback {
  // Textra lays out text during drawing. Seek without starting playback and
  // synchronize with the player before querying the render thread.
  [self.view seekTo:0];
  XCTAssertFalse([self.view isAnimating]);
}

- (void)testRecenterAmountBeforePlayback {
  AnimaXContext *context = [AnimaXContext contextWithDefaultAbility];
  context.scale = 1;
  self.view = [[AnimaXView alloc] initWithContext:context];
  self.view.frame = CGRectMake(0, 0, 360, 160);
  [self loadBeforePlayback:TestAmountJson()];
  [self layoutTextBeforePlayback];

  AnimaXKeyPath *symbolPath = [[AnimaXKeyPath alloc] initWithKeys:@[ @"symbol" ]];
  AnimaXKeyPath *amountPath = [[AnimaXKeyPath alloc] initWithKeys:@[ @"amount" ]];
  CGRect symbol = [self parentBounds:@"symbol"];
  CGRect amount = [self parentBounds:@"amount"];
  CGFloat center = (CGRectGetMinX(symbol) + CGRectGetMaxX(amount)) / 2;
  CGFloat gap = CGRectGetMinX(amount) - CGRectGetMaxX(symbol);
  XCTAssertGreaterThan(gap, 0);

  [self.view updateLayerProperty:amountPath
                    propertyType:LayerPropertyTypeTextValue
                           value:[AnimaXValueParam paramWithString:@"100"]
                        callback:[self propertyCallback]];
  [self waitForExpectationsWithTimeout:5 handler:nil];
  [self layoutTextBeforePlayback];
  CGRect updated = [self parentBounds:@"amount"];
  XCTAssertGreaterThan(updated.size.width, amount.size.width);

  CGFloat left = center - (symbol.size.width + gap + updated.size.width) / 2;
  [self moveLayer:symbolPath toX:left];
  [self moveLayer:amountPath toX:left + symbol.size.width + gap];
  CGRect movedSymbol = [self parentBounds:@"symbol"];
  CGRect movedAmount = [self parentBounds:@"amount"];
  XCTAssertEqualWithAccuracy((CGRectGetMinX(movedSymbol) + CGRectGetMaxX(movedAmount)) / 2, center,
                             0.1);
  XCTAssertEqualWithAccuracy(CGRectGetMinX(movedAmount) - CGRectGetMaxX(movedSymbol), gap, 0.1);
  XCTAssertEqualWithAccuracy(movedSymbol.origin.y, symbol.origin.y, 0.1);
  XCTAssertEqualWithAccuracy(movedAmount.origin.y, amount.origin.y, 0.1);

  for (AnimaXKeyPath *path in @[ symbolPath, amountPath ]) {
    [self.view removeLayerPropertyCallback:LayerPropertyTypeTransformPosition
                                   keyPath:path
                                  callback:[self propertyCallback]];
    [self waitForExpectationsWithTimeout:5 handler:nil];
  }
  XCTAssertTrue(CGRectEqualToRect([self parentBounds:@"symbol"], symbol));
  XCTAssertTrue(CGRectEqualToRect([self parentBounds:@"amount"], updated));
  XCTAssertFalse([self.view isAnimating]);
}

#pragma mark Test: Frame Changed

- (void)generalTestFrameChanged {
  [self.view setFrame:CGRectMake(0, 0, 100, 60)];
  id drawable = [self.view valueForKey:@"drawable"];
  XCTAssertNotNil(drawable, @"Drawable should be created on valid frame.");
  XCTAssertEqual([(TestPlayer *)self.player adoptCount], 1,
                 @"Player should adopt drawable after creating.");
  XCTAssertEqualObjects([(TestPlayer *)self.player lastDrawable], drawable);
  CGFloat scale = UIScreen.mainScreen.scale;
  XCTAssertEqual(100 * scale, [(AnimaXSurfaceDrawable *)drawable size].width);
  XCTAssertEqual(60 * scale, [(AnimaXSurfaceDrawable *)drawable size].height);
  self.view.bounds = CGRectMake(0, 0, 110, 80);
  XCTAssertEqual([(TestPlayer *)self.player adoptCount], 2,
                 @"Player should adopt drawable after creating.");
  XCTAssertEqual([self.view valueForKey:@"drawable"], drawable);
  XCTAssertEqual(110 * scale, [(AnimaXSurfaceDrawable *)drawable size].width);
  XCTAssertEqual(80 * scale, [(AnimaXSurfaceDrawable *)drawable size].height);
}

- (void)generalTestInvalidFrameChanged {
  self.view.frame = CGRectMake(0, 0, 0, 0);
  id drawable = [self.view valueForKey:@"drawable"];
  XCTAssertNil(drawable);
  XCTAssertEqual([(TestPlayer *)self.player adoptCount], 0);
  self.view.ignoreAttachStatus = YES;
  [self.view onCompositionReady];
  drawable = [self.view valueForKey:@"drawable"];
  XCTAssertNotNil(drawable);
  XCTAssertEqual([(TestPlayer *)self.player adoptCount], 1);
}

- (void)testFrameChanged {
  [self createViewIsImageView:NO];
  [self generalTestFrameChanged];
  [self createViewIsImageView:NO];
  [self generalTestInvalidFrameChanged];
}

- (void)testFrameChangedDefersDrawableUntilApplicationBecomesActive {
  [self createViewIsImageView:NO];
  TestLifecycleAnimaXView *view = (TestLifecycleAnimaXView *)self.view;
  view.surfaceCreationAllowed = NO;

  self.view.frame = CGRectMake(0, 0, 100, 60);
  XCTAssertNil([self.view valueForKey:@"drawable"]);
  XCTAssertEqual([(TestPlayer *)self.player adoptCount], 0);

  view.surfaceCreationAllowed = YES;
  [view onAnimaXApplicationDidBecomeActive];

  XCTAssertNotNil([self.view valueForKey:@"drawable"]);
  XCTAssertEqual([(TestPlayer *)self.player adoptCount], 1);
}

- (void)testFrameChangedImage {
  [self createViewIsImageView:YES];
  [self generalTestFrameChanged];
  [self createViewIsImageView:YES];
  [self generalTestInvalidFrameChanged];
}

/// Binds a composition to a view without a size, as the preloading of a page does.
- (void)generalTestBindingWithoutSize:(UIView<AnimaXViewProtocol, AnimaXPlayerProtocol> *)view {
  using namespace lynx::animax;
  self.view = view;
  view.ignoreAttachStatus = YES;
  XCTestExpectation *started = [self expectationWithDescription:@"Animation started"];
  TestStartListener *listener = [[TestStartListener alloc] init];
  listener.onStartBlock = ^{
    [started fulfill];
  };
  [view addAnimationEventListener:listener];
  [view setAutoplay:YES];

  auto player = [(::AnimaXPlayer *)[view valueForKey:@"player"] getPlayerShared];
  XCTAssertTrue(player->SetCompositionMode(true));
  player->SetCompositionHost({}, [](std::function<void()> commit) {
    commit();
    return true;
  });
  const char *json = TestEasyLottieJson().UTF8String;
  std::shared_ptr<CompositionModel> model =
      CompositionParser::Parse(json, std::strlen(json), 1.f, false);
  XCTestExpectation *bound = [self expectationWithDescription:@"Composition bound"];
  auto request = player->BeginCompositionBinding(
      player->GetInstanceToken(), 1, [bound](bool success, std::string code, std::string) {
        XCTAssertTrue(success, @"%s", code.c_str());
        [bound fulfill];
      });
  XCTAssertNil([view valueForKey:@"drawable"]);
  player->SubmitComposition(request, [model] {
    return CompositionBindingCommitResult{model, {}, {}};
  });
  [self waitForExpectationsWithTimeout:5 handler:nil];
  XCTAssertNotNil([view valueForKey:@"drawable"]);
  XCTAssertTrue(CGSizeEqualToSize(view.bounds.size, CGSizeMake(1, 1)));
  // Bindings do not send this event, though the view is told.
  XCTAssertFalse(listener.didCompositionReady);
  [view stop];
  [view removeAnimationEventListener:listener];
}

- (void)testABoundCompositionStartsWithoutSize {
  TestLifecycleAnimaXView *view =
      [[TestLifecycleAnimaXView alloc] initWithContext:[AnimaXContext contextWithDefaultAbility]];
  view.surfaceCreationAllowed = YES;
  [self generalTestBindingWithoutSize:view];
}

- (void)testABoundCompositionStartsWithoutSizeImage {
  [self
      generalTestBindingWithoutSize:[[AnimaXImageView alloc]
                                        initWithContext:[AnimaXContext contextWithDefaultAbility]]];
}

#pragma mark Test: Visibility

- (void)generalTestVisibility {
  XCTAssertEqual([(TestPlayer *)self.player visibilityFlag], 0);
  [self.view didMoveToWindow];
  XCTAssertEqual([(TestPlayer *)self.player visibilityFlag], kAttach);
  UIWindow *win = [[UIWindow alloc] initWithFrame:CGRectMake(0, 0, 320, 480)];
  [win addSubview:self.view];
  XCTAssertEqual([(TestPlayer *)self.player visibilityFlag], 0);
  self.view.hidden = YES;
  XCTAssertEqual([(TestPlayer *)self.player visibilityFlag], kVisible);
  self.view.hidden = NO;
  XCTAssertEqual([(TestPlayer *)self.player visibilityFlag], 0);
  self.view.alpha = 0;
  XCTAssertEqual([(TestPlayer *)self.player visibilityFlag], kOpacity);
  self.view.alpha = 1;
  XCTAssertEqual([(TestPlayer *)self.player visibilityFlag], 0);
  self.view.layer.opacity = 0;
  XCTAssertEqual([(TestPlayer *)self.player visibilityFlag], kOpacity);
  self.view.layer.opacity = 1;
  XCTAssertEqual([(TestPlayer *)self.player visibilityFlag], 0);
  self.view.frame = CGRectMake(0, 0, 0, 0);
  XCTAssertEqual([(TestPlayer *)self.player visibilityFlag], kSize);
  self.view.frame = CGRectMake(0, 0, 50, 50);
  XCTAssertEqual([(TestPlayer *)self.player visibilityFlag], 0);
}

- (void)generalTestVisibilityMixed {
  [self.view didMoveToWindow];
  self.view.alpha = 0;
  XCTAssertEqual([(TestPlayer *)self.player visibilityFlag], kAttach | kOpacity);
}

- (void)testVisibility {
  [self createViewIsImageView:NO];
  [self generalTestVisibility];
  [self createViewIsImageView:NO];
  [self generalTestVisibilityMixed];
}

- (void)testVisibilityImage {
  [self createViewIsImageView:YES];
  [self generalTestVisibility];
  [self createViewIsImageView:YES];
  [self generalTestVisibilityMixed];
}

#pragma mark Test: Tap

- (UITouch *)makeFakeTouchAt:(CGPoint)pt inView:(UIView *)view {
  UITouch *touch = [[UITouch alloc] init];
  @try {
    [touch setValue:view forKey:@"view"];
    if (view.window) {
      [touch setValue:view.window forKey:@"window"];
    }
    [touch setValue:@(UITouchPhaseEnded) forKey:@"phase"];
    CGPoint winPt = view.window ? [view convertPoint:pt toView:view.window] : pt;
    NSValue *ptValue = [NSValue valueWithCGPoint:winPt];
    [touch setValue:ptValue forKey:@"_locationInWindow"];
  } @catch (NSException *exception) {
  }
  return touch;
}

- (void)emitTouchesEndedAt:(CGPoint)pt {
  UITouch *touch = [self makeFakeTouchAt:pt inView:self.view];
  NSSet<UITouch *> *touches = [NSSet setWithObject:touch];
  UIEvent *event = NULL;
  [self.view touchesEnded:touches withEvent:event];
}

- (void)generalTestTouch {
  TestPlayer *player = (TestPlayer *)self.player;
  self.view.frame = CGRectMake(0, 0, 100, 60);
  [self emitTouchesEndedAt:CGPointMake(10, 20)];
  XCTAssertEqual([(TestPlayer *)self.player hasHandleTap], NO);
  self.view.enableNativeTapLayerEvent = YES;
  self.view.userInteractionEnabled = YES;
  [self emitTouchesEndedAt:CGPointMake(10, 20)];
  XCTAssertEqual([(TestPlayer *)self.player hasHandleTap], YES);
}

- (void)testTouch {
  [self createViewIsImageView:NO];
  [self generalTestTouch];
}

- (void)testTouchImage {
  [self createViewIsImageView:YES];
  [self generalTestTouch];
}

#pragma mark Test: Player Delegate

- (NSArray<NSString *> *)selectorsFromProtocolStrict:(Protocol *)proto {
  unsigned int count = 0;
  struct objc_method_description *list =
      protocol_copyMethodDescriptionList(proto, YES, YES, &count);
  NSMutableArray<NSString *> *names = [NSMutableArray arrayWithCapacity:count];
  for (unsigned int i = 0; i < count; i++) {
    SEL sel = list[i].name;
    if (sel != NULL) {
      [names addObject:NSStringFromSelector(sel)];
    }
  }
  free(list);
  return names.copy;
}

- (void)generalTestPlayerDelegate {
  NSArray<NSString *> *sels = [self selectorsFromProtocolStrict:@protocol(AnimaXPlayerProtocol)];
  NSMutableArray<NSString *> *missing = [NSMutableArray array];
  for (NSString *name in sels) {
    if (![self.view respondsToSelector:NSSelectorFromString(name)]) {
      [missing addObject:name];
    }
  }
  XCTAssertTrue(missing.count == 0, @"Missing implementation: %@",
                [missing componentsJoinedByString:@", "]);
}

- (void)testPlayerDelegate {
  [self createViewIsImageView:NO];
  [self generalTestPlayerDelegate];
}

- (void)testPlayerDelegateImage {
  [self createViewIsImageView:YES];
  [self generalTestPlayerDelegate];
}

@end

@interface AnimaXTestSettingService : DefaultAnimaXSettingService
@end

// Use the real service methods with a separate instance so provider registration stays isolated.
static AnimaXTestSettingService *testSettingService;

@implementation AnimaXTestSettingService

+ (instancetype)sharedInstance {
  return testSettingService;
}

@end

@interface AnimaXSettingsTest : XCTestCase
@end

@implementation AnimaXSettingsTest

- (void)setUp {
  [super setUp];
  testSettingService = [[AnimaXTestSettingService alloc] init];
}

- (void)tearDown {
  testSettingService = nil;
  [super tearDown];
}

- (AnimaXContext *)contextWithSettings:(NSDictionary<NSString *, NSObject *> *)values {
  [AnimaXTestSettingService setMockValues:values];
  AnimaXContext *context = [AnimaXContext contextWithDefaultAbility];
  [context.ability registerService:@protocol(AnimaXSettingService) withImpl:testSettingService];
  return context;
}

- (void)testNativeContextFindsDefaultSettingsService {
  AnimaXContext *context = [AnimaXContext contextWithDefaultAbility];
  id service = [context.ability getService:@protocol(AnimaXSettingService)];
  XCTAssertTrue([service isKindOfClass:DefaultAnimaXSettingService.class]);
}

- (void)testMockWinsOverABAndHostSettings {
  __block NSUInteger abReads = 0;
  __block NSUInteger hostReads = 0;
  XCTAssertTrue([AnimaXTestSettingService setABExperimentProviderIfUnset:^id(NSString *key) {
    ++abReads;
    return @"ab";
  }]);
  [AnimaXTestSettingService setHostSettingProvider:^id(NSString *key) {
    ++hostReads;
    return @"host";
  }];
  [AnimaXTestSettingService setMockValues:@{@"playback" : @"mock"}];

  XCTAssertEqualObjects([testSettingService settingValueForKey:@"playback"], @"mock");
  XCTAssertEqual(abReads, 0u);
  XCTAssertEqual(hostReads, 0u);

  [AnimaXTestSettingService setMockValues:@{}];
  XCTAssertEqualObjects([testSettingService settingValueForKey:@"playback"], @"ab");
  XCTAssertEqual(abReads, 1u);
  XCTAssertEqual(hostReads, 0u);
}

- (void)testMissingABFallsBackToHostSettings {
  NSArray<NSString *> *models = @[ @"modelA", @"modelB" ];
  [AnimaXTestSettingService setHostSettingProvider:^id(NSString *key) {
    return [key isEqualToString:@"missing"] ? nil : models;
  }];
  XCTAssertTrue([AnimaXTestSettingService setABExperimentProviderIfUnset:^id(NSString *key) {
    return [key isEqualToString:@"nullAB"] ? NSNull.null : nil;
  }]);

  XCTAssertEqualObjects([testSettingService settingValueForKey:@"nilAB"], models);
  XCTAssertEqualObjects([testSettingService settingValueForKey:@"nullAB"], models);
  XCTAssertNil([testSettingService settingValueForKey:@"missing"]);
}

- (void)testABRegistrationKeepsFirstProvider {
  XCTAssertFalse([AnimaXTestSettingService setABExperimentProviderIfUnset:nil]);
  XCTAssertTrue([AnimaXTestSettingService setABExperimentProviderIfUnset:^id(NSString *key) {
    return @"first";
  }]);
  XCTAssertFalse([AnimaXTestSettingService setABExperimentProviderIfUnset:^id(NSString *key) {
    return @"second";
  }]);
  XCTAssertEqualObjects([testSettingService settingValueForKey:@"playback"], @"first");
}

- (void)testCloudValuesApplyToUnsetPlaybackOptions {
  AnimaXContext *context = [self contextWithSettings:@{
    @"ANIMAX_DISABLE_PLAYBACK_ON_ASSET_LOAD_FAILURE" : @"1",
    @"ANIMAX_ENABLE_DOWNSAMPLE_VIDEO" : @"TrUE",
    @"ANIMAX_ENABLE_RESOURCE_CACHE_REPORT" : @YES,
  }];

  [context applyPlaybackSettingsDefaults];

  XCTAssertTrue(context.disablePlaybackOnAssetLoadFailure);
  XCTAssertTrue(context.enableDownsampleVideo);
  XCTAssertTrue(context.enableResourceLoadReporting);
}

- (void)testExplicitPlaybackOptionsWinOverCloudValues {
  AnimaXContext *context = [self contextWithSettings:@{
    @"ANIMAX_DISABLE_PLAYBACK_ON_ASSET_LOAD_FAILURE" : @YES,
    @"ANIMAX_ENABLE_DOWNSAMPLE_VIDEO" : @NO,
    @"ANIMAX_ENABLE_RESOURCE_CACHE_REPORT" : @1,
  }];
  context.disablePlaybackOnAssetLoadFailure = NO;
  context.enableDownsampleVideo = YES;

  [context applyPlaybackSettingsDefaults];

  XCTAssertFalse(context.disablePlaybackOnAssetLoadFailure);
  XCTAssertTrue(context.enableDownsampleVideo);
  XCTAssertTrue(context.enableResourceLoadReporting);
}

- (void)testMissingAndInvalidPlaybackOptionsStayDisabled {
  AnimaXContext *context = [self contextWithSettings:@{
    @"ANIMAX_DISABLE_PLAYBACK_ON_ASSET_LOAD_FAILURE" : @2,
    @"ANIMAX_ENABLE_DOWNSAMPLE_VIDEO" : @"yes",
  }];

  [context applyPlaybackSettingsDefaults];

  XCTAssertFalse(context.disablePlaybackOnAssetLoadFailure);
  XCTAssertFalse(context.enableDownsampleVideo);
  XCTAssertFalse(context.enableResourceLoadReporting);
}

@end
