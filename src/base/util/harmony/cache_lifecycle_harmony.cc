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
  expired_cache::Layout layout = expired_cache::Layout::kHarmonyLynx;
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
  auto& cache = AppCache();
  std::lock_guard<std::mutex> guard(cache.mutex);
  // Only subscribed when the SDK setting is enabled.
  expired_cache::OnAppBackground(
      !cache.path.empty(),
      {[root = cache.path] { return root; },
       [](const std::function<void()>& detach, bool try_only) {
         if (!try_only) {
           WithPackageLock(detach);
           return;
         }
         std::unique_lock<std::mutex> guard(PackageMutex(), std::try_to_lock);
         if (guard.owns_lock()) detach();
       },
       cache.layout});
  return nullptr;
}
napi_value Foreground(napi_env, napi_callback_info) {
  expired_cache::OnAppForeground();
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
struct Subscription {
  std::atomic<bool> registered{false};
  napi_env env = nullptr;
  napi_ref application = nullptr;

  void ReleaseApplication() {
    if (application) napi_delete_reference(env, application);
    application = nullptr;
    env = nullptr;
  }
};

void ResetSubscription(void* data) {
  auto* subscription = static_cast<Subscription*>(data);
  subscription->ReleaseApplication();
  subscription->registered.store(false);
}

bool Subscribe(napi_env env, Subscription& subscription) {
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
  // Keep the JS ApplicationContext that owns the listener beyond this scope.
  if (napi_create_reference(env, app, 1, &subscription.application) != napi_ok)
    return false;
  subscription.env = env;
  if (napi_add_env_cleanup_hook(env, ResetSubscription, &subscription) ==
      napi_ok) {
    napi_value args[] = {event, listener};
    if (Call(env, app, "on", 2, args)) return true;
    ClearOptionalException(env);
    napi_remove_env_cleanup_hook(env, ResetSubscription, &subscription);
  }
  subscription.ReleaseApplication();
  return false;
}
}  // namespace
void WithPackageLock(const std::function<void()>& action) {
  std::lock_guard<std::mutex> guard(PackageMutex());
  action();
}
static void InitializeCacheDirectory(napi_env env,
                                     expired_cache::Layout layout) {
  {
    std::lock_guard<std::mutex> guard(AppCache().mutex);
    if (!AppCache().path.empty()) return;
  }
  auto root = ReadCacheDirectory(env, GetApplication(env));
  ClearOptionalException(env);
  if (!root.empty()) {
    std::lock_guard<std::mutex> guard(AppCache().mutex);
    AppCache().path = root + "/animax";
    AppCache().layout = layout;
  }
}
std::string GetSdkCacheDirectory() {
  std::lock_guard<std::mutex> guard(AppCache().mutex);
  if (AppCache().path.empty()) return {};
  return AppCache().path + "/" +
         expired_cache::OwnedDirectory(AppCache().layout);
}
static void InitializeCacheForLayout(napi_env env, bool migrate, bool cleanup,
                                     expired_cache::Layout layout) {
  if (!env || (!migrate && !cleanup)) return;
  expired_cache::CacheStartMillis();
  napi_handle_scope scope;
  if (napi_open_handle_scope(env, &scope) != napi_ok) return;
  InitializeCacheDirectory(env, layout);
  // Registered from the application's ArkUI environment, once per library.
  static Subscription subscription;
  if (cleanup && !subscription.registered.exchange(true) &&
      !Subscribe(env, subscription)) {
    ClearOptionalException(env);
    subscription.registered.store(false);
  }
  napi_close_handle_scope(env, scope);
}
void InitializeCache(napi_env env, bool migrate, bool cleanup) {
  InitializeCacheForLayout(env, migrate, cleanup,
                           expired_cache::Layout::kHarmonyLynx);
}
namespace {
napi_value ReadLocalSetting(napi_env env, const char* name) {
  napi_value global, storage, key;
  if (!env || napi_get_global(env, &global) != napi_ok) return nullptr;
  napi_value value = nullptr;
  if (napi_get_named_property(env, global, "AppStorage", &storage) == napi_ok &&
      napi_create_string_utf8(env, name, NAPI_AUTO_LENGTH, &key) == napi_ok) {
    value = Call(env, storage, "get", 1, &key);
  }
  ClearOptionalException(env);
  return value;
}
bool ReadLocalFlag(napi_env env, const char* name) {
  auto value = ReadLocalSetting(env, name);
  bool enabled = false;
  return value && napi_get_value_bool(env, value, &enabled) == napi_ok &&
         enabled;
}
}  // namespace

bool InitializeLocalCacheSettings(napi_env env) {
  if (!env) return false;
  // Match Lynx: all players use the first settings until the process restarts.
  // Directory lookup and subscription can still retry on a later registration.
  static const bool migrate = ReadLocalFlag(env, kMigrateZipDirectory);
  static const bool cleanup = [env] {
    if (!ReadLocalFlag(env, "ANIMAX_ENABLE_CACHE_CLEANUP")) return false;
    auto value = ReadLocalSetting(env, "ANIMAX_CACHE_EXPIRATION_DAYS");
    char days[16];
    size_t size = 0;
    if (value &&
        napi_get_value_string_utf8(env, value, days, sizeof(days), &size) ==
            napi_ok &&
        size < sizeof(days) - 1) {
      expired_cache::SetExpirationDays(std::string(days, size));
    }
    return true;
  }();
  InitializeCacheForLayout(env, migrate, cleanup,
                           expired_cache::Layout::kHarmonyNative);
  return migrate;
}
}  // namespace harmony
}  // namespace animax
}  // namespace lynx
