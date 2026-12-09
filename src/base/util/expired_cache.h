// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_BASE_UTIL_EXPIRED_CACHE_H_
#define ANIMAX_SRC_BASE_UTIL_EXPIRED_CACHE_H_

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>

#include "include/base/macros.h"

namespace lynx {
namespace animax {
namespace expired_cache {

// Called on the sweep worker, outside the package lock.
using SweepMetrics = std::array<std::pair<const char*, double>, 4>;
using Reporter = void (*)(const char* name, const SweepMetrics& metrics);
void SetReporter(Reporter reporter);

using Enabled = std::function<bool()>;
// The final directory rename must not wait on a loader after checking its
// files.
using Commit = std::function<void(const std::function<void()>&, bool try_only)>;

enum class Layout { kDefault, kIOS, kHarmonyLynx, kHarmonyNative };
inline constexpr char kIOSCacheDirectory[] = "com.bytedance.animax.caches";
inline constexpr char kIOSPackages[] = "animax_unzip_result_";

// Harmony libraries each link a copy of the core and have separate locks.
// Give them disjoint package roots under the application's animax directory.
inline constexpr const char* OwnedDirectory(Layout layout) {
  switch (layout) {
    case Layout::kIOS:
      return kIOSCacheDirectory;
    case Layout::kHarmonyLynx:
      return ".sdk-unzip-lynx-v1";
    case Layout::kHarmonyNative:
      return ".sdk-unzip-native-v1";
    case Layout::kDefault:
      return "animax";
  }
}

// Only the SDK-owned child of the supplied directory is eligible.
// Harmony passes cacheDir/animax, other platforms pass the app cache root.
// Returns true after a complete traversal. Busy or recent entries may be kept.
bool Sweep(const std::string& app_cache, int64_t start_ms, int64_t now_ms,
           const Enabled& enabled, const Commit& commit,
           Layout layout = Layout::kDefault);

// After a read failure, require a valid fallback or skip this sweep.
bool SetExpirationDays(const std::string& value, bool allow_default = true);

// Call during SDK cache initialization, before any preload or playback can
// touch the cache. Later calls return the same Unix timestamp in milliseconds.
int64_t CacheStartMillis();

// Resolve settings and the directory on the maintenance worker. An empty root
// disables the request. A foreground notification cancels earlier requests.
struct Request {
  std::function<std::string()> app_cache;
  Commit commit;
  Layout layout = Layout::kDefault;
};
// Platforms report application transitions and supply their local setting.
// Only automatic sweeps stop after the first completed pass in this process.
ANIMAX_EXPORT bool OnAppBackground(bool enabled, Request request);
ANIMAX_EXPORT void OnAppForeground();
ANIMAX_EXPORT bool ScheduleManual(Request request);

}  // namespace expired_cache
}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_BASE_UTIL_EXPIRED_CACHE_H_
