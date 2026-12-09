// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_BASE_UTIL_CACHE_TIMES_H_
#define ANIMAX_SRC_BASE_UTIL_CACHE_TIMES_H_

#include <sys/stat.h>

namespace lynx {
namespace animax {
namespace expired_cache {
void ConfigureCacheThread();
timespec Modified(const struct stat& info);
timespec Accessed(const struct stat& info);
timespec Changed(const struct stat& info);
}  // namespace expired_cache
}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_BASE_UTIL_CACHE_TIMES_H_
