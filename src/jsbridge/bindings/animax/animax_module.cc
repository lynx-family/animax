// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include <limits>

#include "include/player/animax_player.h"
#include "include/property/animax_player_global.h"
#include "src/jsbridge/bindings/animax/animax_player_delegate.h"
#include "src/jsbridge/bindings/animax/napi_composition_element.h"
#include "src/jsbridge/bindings/animax/preload_host.h"
#include "src/jsbridge/bindings/animax/preload_loader.h"
#include "src/jsbridge/bindings/animax/preloaded_resource.h"

#ifdef USE_PRIMJS_NAPI
#include "third_party/napi/include/primjs_napi_defines.h"
#endif

namespace lynx {
namespace animax {

Napi::Object Load(Napi::Env env, Napi::Object animax) {
  NapiCompositionElement::Install(env, animax);
  InstallPreloadBindings(env, animax);
  InstallPreloadLoaders(env, animax);
  // Preserve the public legacy constructor. New bindings resolve both the
  // registry ID and native instance token in the caller's actual page Env.
  animax.Set(
      "getCompositionElement",
      Napi::Function::New(
          env, [](const Napi::CallbackInfo& info) -> Napi::Value {
            auto env = info.Env();
            auto fail = [env](const std::string& code,
                              const std::string& message) {
              auto error = Napi::Error::New(env, message.c_str());
              error.Set("code", Napi::String::New(env, code));
              error.ThrowAsJavaScriptException();
              return env.Undefined();
            };
            if (info.Length() != 2 || !info[0].IsString() ||
                !info[1].IsString())
              return fail("InvalidArgument",
                          "Expected elementID and instanceToken strings");
            const auto token_text = info[1].As<Napi::String>().Utf8Value();
            uint64_t token = 0;
            for (char value : token_text) {
              if (value < '0' || value > '9' ||
                  token >
                      (std::numeric_limits<uint64_t>::max() - (value - '0')) /
                          10)
                return fail("InvalidArgument", "Invalid instanceToken");
              token = token * 10 + value - '0';
            }
            if (!token) return fail("InvalidArgument", "Invalid instanceToken");
            auto host = PreloadHost::FromEnv(env);
            if (!host)
              return fail("UnsupportedCapability",
                          "Preload host is not installed");
            if (!host->IsValid())
              return fail("EnvironmentUnavailable",
                          "Preload host is unavailable");
            auto player =
                AnimaXPlayerGlobal::Find(info[0].As<Napi::String>().Utf8Value())
                    .lock();
            if (!player)
              return fail("InstanceMismatch", "Player instance is unavailable");
            auto error = player->ValidatePlayerReceiver(token, host);
            if (!error.IsSuccess()) return fail(error.code, error.message);
            return NapiCompositionElement::Wrap(
                std::make_unique<AnimaXPlayerDelegate>(player, token), env);
          }));
  return animax;
}

NODE_API_MODULE(animax, Load)

}  // namespace animax
}  // namespace lynx
