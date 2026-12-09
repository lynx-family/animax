// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <sys/sysctl.h>
#include <unistd.h>

#include "src/base/util/cache_times.h"
#include "src/base/util/expired_cache.h"

namespace lynx {
namespace animax {
namespace expired_cache {

timespec Modified(const struct stat& info) { return info.st_mtimespec; }
timespec Accessed(const struct stat& info) { return info.st_atimespec; }
timespec Changed(const struct stat& info) { return info.st_ctimespec; }

int64_t ProcessStartMillis() {
  int key[] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()};
  struct kinfo_proc info {};
  size_t bytes = sizeof(info);
  if (sysctl(key, 4, &info, &bytes, nullptr, 0) || bytes != sizeof(info))
    return 0;
  const auto start = info.kp_proc.p_starttime;
  return static_cast<int64_t>(start.tv_sec) * 1000 + start.tv_usec / 1000;
}

}  // namespace expired_cache
}  // namespace animax
}  // namespace lynx
