// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_BASE_UTIL_EXPIRED_CACHE_H_
#define ANIMAX_SRC_BASE_UTIL_EXPIRED_CACHE_H_

#include <cstdint>
#include <functional>
#include <string>

#include "include/base/macros.h"

namespace lynx {
namespace animax {
namespace expired_cache {

using Enabled = std::function<bool()>;
// The final directory rename must not wait on a loader after checking its
// files.
using Commit = std::function<void(const std::function<void()>&, bool try_only)>;

enum class Layout { kDefault, kIOS };
inline constexpr char kIOSCacheDirectory[] = "com.bytedance.animax.caches";
inline constexpr char kIOSPackages[] = "animax_unzip_result_";

// Only the SDK-owned child of the supplied app cache directory is eligible.
void Sweep(const std::string& app_cache, int64_t start_ms, int64_t now_ms,
           const Enabled& enabled, const Commit& commit,
           Layout layout = Layout::kDefault);

int64_t ProcessStartMillis();

// Resolve settings and the directory on the maintenance worker. An empty root
// disables the request. A foreground notification cancels earlier requests.
struct Request {
  std::function<std::string()> app_cache;
  Commit commit;
  Layout layout = Layout::kDefault;
};
ANIMAX_EXPORT bool Schedule(Request request, bool manual = false);
ANIMAX_EXPORT void Cancel();

}  // namespace expired_cache
}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_BASE_UTIL_EXPIRED_CACHE_H_
