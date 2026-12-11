// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_BASE_UTIL_IOS_CACHE_PACKAGE_GUARD_H_
#define ANIMAX_SRC_BASE_UTIL_IOS_CACHE_PACKAGE_GUARD_H_

#include <mutex>
#include <shared_mutex>

namespace lynx {
namespace animax {
bool IOSCacheCleanupEnabled();

inline std::shared_timed_mutex& IOSPackageMutex() {
  static std::shared_timed_mutex mutex;
  return mutex;
}
}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_BASE_UTIL_IOS_CACHE_PACKAGE_GUARD_H_
