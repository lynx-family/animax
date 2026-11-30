// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#import "AnimaXUtils.h"

__attribute__((noinline)) BOOL AnimaXObjToBool(id _Nullable value) {
  if ([value isKindOfClass:[NSNumber class]]) {
    return [(NSNumber *)value isEqualToNumber:@YES];
  }
  if ([value isKindOfClass:[NSString class]]) {
    NSString *text = (NSString *)value;
    return [text isEqualToString:@"1"] || [text.lowercaseString isEqualToString:@"true"];
  }
  return NO;
}
