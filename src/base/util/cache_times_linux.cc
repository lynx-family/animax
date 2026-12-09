// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <pthread.h>
#include <sys/resource.h>

#include "src/base/util/cache_times.h"

namespace lynx {
namespace animax {
namespace expired_cache {

void ConfigureCacheThread() {
  pthread_setname_np(pthread_self(), "AnimaX_Cache");
  setpriority(PRIO_PROCESS, 0, 10);
}

// cspell:ignore atim ctim
timespec Modified(const struct stat& info) { return info.st_mtim; }
timespec Accessed(const struct stat& info) { return info.st_atim; }
timespec Changed(const struct stat& info) { return info.st_ctim; }

}  // namespace expired_cache
}  // namespace animax
}  // namespace lynx
