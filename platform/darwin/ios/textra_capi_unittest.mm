// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import <XCTest/XCTest.h>
#include "gtest/gtest.h"

@interface AnimaXTextraCapiUnitTest : XCTestCase
@end

@implementation AnimaXTextraCapiUnitTest

- (void)testTextraCapi {
  int argc = 1;
  char program[] = "AnimaXTextraCapiTests";
  char *argv[] = {program, nullptr};
  testing::InitGoogleTest(&argc, argv);
  const int result = RUN_ALL_TESTS();
  XCTAssertGreaterThan(testing::UnitTest::GetInstance()->test_to_run_count(), 0);
  XCTAssertEqual(result, 0);
}

@end
