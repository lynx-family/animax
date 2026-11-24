// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

// This file has been auto-generated from the Jinja2 template
// third_party/binding/idl-codegen/templates/napi_callback_function.h.tmpl
// by the script code_generator_napi.py.
// DO NOT MODIFY!

// clang-format off
#ifndef ANIMAX_ANIMAX_SRC_JSBRIDGE_BINDINGS_ANIMAX_NAPI_ON_ASSETS_PREPARED_CALLBACK_H_
#define ANIMAX_ANIMAX_SRC_JSBRIDGE_BINDINGS_ANIMAX_NAPI_ON_ASSETS_PREPARED_CALLBACK_H_

#include <utility>
#include <memory>

#include "third_party/binding/napi/callback_helper.h"
#include "third_party/binding/napi/napi_bridge.h"
#include "third_party/binding/napi/native_value_traits.h"

#include "src/base/log/log.h"

namespace lynx {
namespace animax {
extern const uint64_t kNapiOnAssetsPreparedCallbackClassID;

class NapiOnAssetsPreparedCallback {
 public:
  NapiOnAssetsPreparedCallback(Napi::Function callback);

  NapiOnAssetsPreparedCallback(const NapiOnAssetsPreparedCallback& cb) = delete;

  void Invoke(bool arg0, Napi::Value arg1, std::string arg2, std::string arg3) {
    bool valid;
    Napi::Env env = Env(&valid);
    if (!valid) {
      return;
    }

    Napi::ContextScope cs(env);
    Napi::HandleScope hs(env);

    binding::HolderStorage *storage = reinterpret_cast<binding::HolderStorage*>(env.GetInstanceData(kNapiOnAssetsPreparedCallbackClassID));
    DCHECK(storage);

    auto cb = storage->PopHolder(reinterpret_cast<uintptr_t>(this));

    Napi::Value arg0_success;
    arg0_success = Napi::Boolean::New(env, arg0);

    Napi::Value arg1_result;
    arg1_result = arg1;

    Napi::Value arg2_errorCode;
    arg2_errorCode = Napi::String::New(env, arg2);

    Napi::Value arg3_errorMessage;
    arg3_errorMessage = Napi::String::New(env, arg3);

    // The JS callback object is stolen after the call.
    binding::CallbackHelper::Invoke(std::move(cb), result_, exception_handler_, { arg0_success, arg1_result, arg2_errorCode, arg3_errorMessage });
  }

  Napi::Value GetResult() { return result_; }
  Napi::Env Env(bool *valid);

  void SetExceptionHandler(std::function<void(Napi::Env)> handler) {
    exception_handler_ = std::move(handler);
  }

 private:
  std::weak_ptr<binding::InstanceGuard> storage_guard_;
  Napi::Value result_;
  std::function<void(Napi::Env)> exception_handler_;
};

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_ANIMAX_SRC_JSBRIDGE_BINDINGS_ANIMAX_NAPI_ON_ASSETS_PREPARED_CALLBACK_H_
