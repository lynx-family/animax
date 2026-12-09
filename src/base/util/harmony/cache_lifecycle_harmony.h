// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_BASE_UTIL_HARMONY_CACHE_LIFECYCLE_HARMONY_H_
#define ANIMAX_SRC_BASE_UTIL_HARMONY_CACHE_LIFECYCLE_HARMONY_H_

#include <napi/native_api.h>

#include <functional>
#include <string>

#include "include/base/macros.h"

namespace lynx {
namespace animax {
namespace harmony {
// Apply the independent migration and cleanup settings on the ArkUI thread.
ANIMAX_EXPORT void InitializeCache(napi_env env, bool migrate, bool cleanup);
std::string GetSdkCacheDirectory();
// Serialize package renewal with the final eviction decision in this process.
void WithPackageLock(const std::function<void()>& action);
inline constexpr char kMigrateZipDirectory[] =
    "ANIMAX_ENABLE_ZIP_DIRECTORY_MIGRATION";
// Also returns the independent migration setting for this native player.
ANIMAX_EXPORT bool InitializeLocalCacheSettings(napi_env env);
}  // namespace harmony
}  // namespace animax
}  // namespace lynx
#endif  // ANIMAX_SRC_BASE_UTIL_HARMONY_CACHE_LIFECYCLE_HARMONY_H_
