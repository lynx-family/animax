// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

// This file has been auto-generated from the Jinja2 template
// third_party/binding/idl-codegen/templates/napi_interface.h.tmpl
// by the script code_generator_napi.py.
// DO NOT MODIFY!

// clang-format off
#ifndef ANIMAX_ANIMAX_SRC_JSBRIDGE_BINDINGS_ANIMAX_NAPI_COMPOSITION_H_
#define ANIMAX_ANIMAX_SRC_JSBRIDGE_BINDINGS_ANIMAX_NAPI_COMPOSITION_H_

#include <memory>

#include "third_party/binding/napi/napi_bridge.h"
#include "third_party/binding/napi/native_value_traits.h"

namespace lynx {
namespace animax {

using binding::NapiBridge;
using binding::ImplBase;

class Composition;

class NapiComposition : public NapiBridge {
 public:
  NapiComposition(const Napi::CallbackInfo&, bool skip_init_as_base = false);

  Composition* ToImplUnsafe();

  static Napi::Object Wrap(std::unique_ptr<Composition>, Napi::Env);
  static bool IsInstance(Napi::ScriptWrappable*);

  void Init(std::unique_ptr<Composition>);

  // Attributes

  // Methods
  Napi::Value PreloadAssetsMethod(const Napi::CallbackInfo&);
  Napi::Value UpdateImageMethod(const Napi::CallbackInfo&);
  Napi::Value UpdateAudioMethod(const Napi::CallbackInfo&);
  Napi::Value UpdateVideoMethod(const Napi::CallbackInfo&);
  Napi::Value UpdateTextMethod(const Napi::CallbackInfo&);
  Napi::Value UpdateFontMethod(const Napi::CallbackInfo&);
  Napi::Value DisposeMethod(const Napi::CallbackInfo&);

  // Overload Hubs

  // Overloads

  // Injection hook
  static void Install(Napi::Env, Napi::Object&);

  static Napi::Function Constructor(Napi::Env);
  static Napi::Class* Class(Napi::Env);

  // Interface name
  static constexpr const char* InterfaceName() {
    return "Composition";
  }

 private:
  std::unique_ptr<Composition> impl_;
};

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_ANIMAX_SRC_JSBRIDGE_BINDINGS_ANIMAX_NAPI_COMPOSITION_H_
