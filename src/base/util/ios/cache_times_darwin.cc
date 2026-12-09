// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <pthread.h>

#include "src/base/util/cache_times.h"

namespace lynx {
namespace animax {
namespace expired_cache {

void ConfigureCacheThread() {
  pthread_setname_np("AnimaX_Cache");
  pthread_set_qos_class_self_np(QOS_CLASS_BACKGROUND, 0);
}

timespec Modified(const struct stat& info) { return info.st_mtimespec; }
timespec Accessed(const struct stat& info) { return info.st_atimespec; }
timespec Changed(const struct stat& info) { return info.st_ctimespec; }

}  // namespace expired_cache
}  // namespace animax
}  // namespace lynx
