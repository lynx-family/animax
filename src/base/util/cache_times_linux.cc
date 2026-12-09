// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <time.h>
#include <unistd.h>

#include <fstream>
#include <limits>
#include <sstream>

#include "src/base/util/cache_times.h"
#include "src/base/util/expired_cache.h"

namespace lynx {
namespace animax {
namespace expired_cache {

// cspell:ignore atim ctim
timespec Modified(const struct stat& info) { return info.st_mtim; }
timespec Accessed(const struct stat& info) { return info.st_atim; }
timespec Changed(const struct stat& info) { return info.st_ctim; }

int64_t ProcessStartMillis() {
  // Field 22 is measured in clock ticks since boot, including suspend time.
  // The command in parentheses may itself contain spaces or parentheses.
  std::ifstream stat("/proc/self/stat");
  std::string line;
  if (!std::getline(stat, line)) return 0;
  auto end = line.rfind(')');
  if (end == std::string::npos) return 0;
  std::istringstream fields(line.substr(end + 1));
  std::string field;
  for (int i = 3; i < 22; ++i) {
    if (!(fields >> field)) return 0;
  }
  int64_t ticks;
  long hz = sysconf(_SC_CLK_TCK);
  if (hz <= 0 || !(fields >> ticks) || ticks <= 0 ||
      ticks > std::numeric_limits<int64_t>::max() / 1000)
    return 0;
  struct timespec wall {
  }, boot{};
  if (clock_gettime(CLOCK_REALTIME, &wall) ||
      clock_gettime(CLOCK_BOOTTIME, &boot))
    return 0;
  int64_t since_boot = ticks * 1000 / hz;
  int64_t uptime =
      static_cast<int64_t>(boot.tv_sec) * 1000 + boot.tv_nsec / 1000000;
  if (since_boot > uptime) return 0;
  return static_cast<int64_t>(wall.tv_sec) * 1000 + wall.tv_nsec / 1000000 -
         uptime + since_boot;
}

}  // namespace expired_cache
}  // namespace animax
}  // namespace lynx
