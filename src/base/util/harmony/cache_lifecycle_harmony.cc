// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/base/util/harmony/cache_lifecycle_harmony.h"

#include <atomic>
#include <climits>
#include <mutex>
#include <string>

#include "src/base/util/expired_cache.h"

namespace lynx {
namespace animax {
namespace harmony {
namespace {
struct CacheDirectory {
  std::mutex mutex;
  std::string path;
};
CacheDirectory& AppCache() {
  static CacheDirectory cache;
  return cache;
}

napi_value Call(napi_env env, napi_value obj, const char* name, size_t argc = 0,
                napi_value* args = nullptr) {
  napi_value function, result;
  napi_valuetype type;
  if (!obj || napi_get_named_property(env, obj, name, &function) != napi_ok ||
      napi_typeof(env, function, &type) != napi_ok || type != napi_function ||
      napi_call_function(env, obj, function, argc, args, &result) != napi_ok)
    return nullptr;
  return result;
}
// Optional lifecycle/config APIs must never fail AnimaX initialization.
void ClearOptionalException(napi_env env) {
  bool pending = false;
  if (napi_is_exception_pending(env, &pending) == napi_ok && pending) {
    napi_value ignored;
    napi_get_and_clear_last_exception(env, &ignored);
  }
}
std::mutex& PackageMutex() {
  static std::mutex mutex;
  return mutex;
}
napi_value Background(napi_env, napi_callback_info) {
  expired_cache::Schedule(
      {[] {
         std::lock_guard<std::mutex> guard(AppCache().mutex);
         return AppCache().path;
       },
       [](const std::function<void()>& detach, bool try_only) {
         if (!try_only) {
           WithPackageLock(detach);
           return;
         }
         std::unique_lock<std::mutex> guard(PackageMutex(), std::try_to_lock);
         if (guard.owns_lock()) detach();
       }});
  return nullptr;
}
napi_value Foreground(napi_env, napi_callback_info) {
  expired_cache::Cancel();
  return nullptr;
}
napi_value GetApplication(napi_env env) {
  napi_value global;
  if (!env || napi_get_global(env, &global) != napi_ok) return nullptr;
  // Prefer the application API (14+). Older ArkUI versions supply getContext.
  napi_value module;
  napi_value app = nullptr;
  if (napi_load_module(env, "@ohos.app.ability.application", &module) ==
      napi_ok) {
    app = Call(env, module, "getApplicationContext");
  }
  if (!app) {
    ClearOptionalException(env);
    app = Call(env, Call(env, global, "getContext"), "getApplicationContext");
  }
  return app;
}
std::string ReadCacheDirectory(napi_env env, napi_value app) {
  napi_value dir;
  char path[PATH_MAX];
  size_t length = 0;
  if (!app || napi_get_named_property(env, app, "cacheDir", &dir) != napi_ok ||
      napi_get_value_string_utf8(env, dir, path, sizeof(path), &length) !=
          napi_ok ||
      !length || length >= sizeof(path) - 1 || path[0] != '/')
    return {};
  return std::string(path, length);
}
bool Subscribe(napi_env env) {
  auto app = GetApplication(env);
  if (!app) return false;
  napi_value event, listener, bg, fg;
  if (napi_create_string_utf8(env, "applicationStateChange", NAPI_AUTO_LENGTH,
                              &event) != napi_ok ||
      napi_create_object(env, &listener) != napi_ok ||
      napi_create_function(env, nullptr, 0, Background, nullptr, &bg) !=
          napi_ok)
    return false;
  if (napi_create_function(env, nullptr, 0, Foreground, nullptr, &fg) !=
          napi_ok ||
      napi_set_named_property(env, listener, "onApplicationBackground", bg) !=
          napi_ok ||
      napi_set_named_property(env, listener, "onApplicationForeground", fg) !=
          napi_ok)
    return false;
  napi_value args[] = {event, listener};
  return Call(env, app, "on", 2, args) != nullptr;
}
}  // namespace
void WithPackageLock(const std::function<void()>& action) {
  std::lock_guard<std::mutex> guard(PackageMutex());
  action();
}
static void InitializeCacheDirectory(napi_env env) {
  {
    std::lock_guard<std::mutex> guard(AppCache().mutex);
    if (!AppCache().path.empty()) return;
  }
  auto root = ReadCacheDirectory(env, GetApplication(env));
  ClearOptionalException(env);
  if (!root.empty()) {
    std::lock_guard<std::mutex> guard(AppCache().mutex);
    AppCache().path = std::move(root);
  }
}
std::string GetSdkCacheDirectory() {
  std::lock_guard<std::mutex> guard(AppCache().mutex);
  return AppCache().path.empty() ? std::string{} : AppCache().path + "/animax";
}
void InitializeCache(napi_env env, bool migrate, bool cleanup) {
  if (!env || (!migrate && !cleanup)) return;
  InitializeCacheDirectory(env);
  // Registered from the application's ArkUI environment, once per process.
  static std::atomic<bool> registered{false};
  if (cleanup && !registered.exchange(true) && !Subscribe(env)) {
    ClearOptionalException(env);
    registered.store(false);
  }
}
namespace {
bool ReadLocalFlag(napi_env env, const char* name) {
  napi_value global, storage, key;
  if (!env || napi_get_global(env, &global) != napi_ok) return false;
  bool enabled = false;
  if (napi_get_named_property(env, global, "AppStorage", &storage) == napi_ok &&
      napi_create_string_utf8(env, name, NAPI_AUTO_LENGTH, &key) == napi_ok) {
    auto value = Call(env, storage, "get", 1, &key);
    if (value) napi_get_value_bool(env, value, &enabled);
  }
  ClearOptionalException(env);
  return enabled;
}
}  // namespace

bool InitializeLocalCacheSettings(napi_env env) {
  const bool migrate = ReadLocalFlag(env, kMigrateZipDirectory);
  const bool cleanup = ReadLocalFlag(env, "ANIMAX_ENABLE_CACHE_CLEANUP");
  InitializeCache(env, migrate, cleanup);
  return migrate;
}
}  // namespace harmony
}  // namespace animax
}  // namespace lynx
