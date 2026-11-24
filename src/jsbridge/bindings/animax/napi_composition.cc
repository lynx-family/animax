// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

// This file has been auto-generated from the Jinja2 template
// third_party/binding/idl-codegen/templates/napi_interface.cc.tmpl
// by the script code_generator_napi.py.
// DO NOT MODIFY!

// clang-format off
#include "jsbridge/bindings/animax/napi_composition.h"

#include <vector>
#include <utility>

#include "base/include/vector.h"

#include "src/base/log/log.h"
#include "src/jsbridge/bindings/animax/napi_alpha_video.h"
#include "src/jsbridge/bindings/animax/napi_font.h"
#include "src/jsbridge/bindings/animax/napi_image.h"
#include "src/jsbridge/bindings/animax/napi_on_assets_prepared_callback.h"
#include "src/jsbridge/bindings/animax/napi_on_resource_update_callback.h"
#include "src/jsbridge/bindings/animax/napi_preloaded_audio.h"
#include "src/jsbridge/bindings/animax/preloaded_resource.h"
#include "third_party/binding/napi/exception_message.h"
#include "third_party/binding/napi/napi_base_wrap.h"

#ifdef USE_PRIMJS_NAPI
#include "third_party/napi/include/primjs_napi_defines.h"
#endif

using Napi::Array;
using Napi::CallbackInfo;
using Napi::Error;
using Napi::Function;
using Napi::FunctionReference;
using Napi::Number;
using Napi::Object;
using Napi::ObjectWrap;
using Napi::String;
using Napi::TypeError;
using Napi::Value;

using Napi::ArrayBuffer;
using Napi::Int8Array;
using Napi::Uint8Array;
using Napi::Int16Array;
using Napi::Uint16Array;
using Napi::Int32Array;
using Napi::Uint32Array;
using Napi::Float32Array;
using Napi::Float64Array;
using Napi::DataView;

using lynx::binding::IDLBoolean;
using lynx::binding::IDLDouble;
using lynx::binding::IDLFloat;
using lynx::binding::IDLFunction;
using lynx::binding::IDLNumber;
using lynx::binding::IDLString;
using lynx::binding::IDLUnrestrictedFloat;
using lynx::binding::IDLUnrestrictedDouble;
using lynx::binding::IDLNullable;
using lynx::binding::IDLObject;
using lynx::binding::IDLInt8Array;
using lynx::binding::IDLInt16Array;
using lynx::binding::IDLInt32Array;
using lynx::binding::IDLUint8ClampedArray;
using lynx::binding::IDLUint8Array;
using lynx::binding::IDLUint16Array;
using lynx::binding::IDLUint32Array;
using lynx::binding::IDLFloat32Array;
using lynx::binding::IDLFloat64Array;
using lynx::binding::IDLArrayBuffer;
using lynx::binding::IDLArrayBufferView;
using lynx::binding::IDLDictionary;
using lynx::binding::IDLSequence;
using lynx::binding::NativeValueTraits;

using lynx::binding::ExceptionMessage;

namespace lynx {
namespace animax {

namespace {
const uint64_t kCompositionClassID = reinterpret_cast<uint64_t>(&kCompositionClassID);
const uint64_t kCompositionConstructorID = reinterpret_cast<uint64_t>(&kCompositionConstructorID);

using Wrapped = binding::NapiBaseWrapped<NapiComposition>;
typedef Value (NapiComposition::*InstanceCallback)(const CallbackInfo& info);
typedef void (NapiComposition::*InstanceSetterCallback)(const CallbackInfo& info, const Value& value);

__attribute__((unused))
void AddAttribute(base::Vector<Wrapped::PropertyDescriptor>& props,
                  const char* name,
                  InstanceCallback getter,
                  InstanceSetterCallback setter) {
  props.push_back(
      Wrapped::InstanceAccessor(name, getter, setter, napi_default_jsproperty));
}

__attribute__((unused))
void AddInstanceMethod(base::Vector<Wrapped::PropertyDescriptor>& props,
                       const char* name,
                       InstanceCallback method) {
  props.push_back(
      Wrapped::InstanceMethod(name, method, napi_default_jsproperty));
}
}  // namespace

NapiComposition::NapiComposition(const CallbackInfo& info, bool skip_init_as_base)
    : NapiBridge(info) {
  set_type_id((void*)&kCompositionClassID);

  // If this is a base class or created by native, skip initialization since
  // impl side needs to have control over the construction of the impl object.
  if (skip_init_as_base || (info.Length() == 1 && info[0].IsExternal())) {
    return;
  }
  ExceptionMessage::IllegalConstructor(info.Env(), InterfaceName());
  return;
}

Composition* NapiComposition::ToImplUnsafe() {
  return impl_.get();
}

// static
Object NapiComposition::Wrap(std::unique_ptr<Composition> impl, Napi::Env env) {
  DCHECK(impl);
  auto obj = Constructor(env).New({Napi::External::New(env, nullptr, nullptr, nullptr)});
  ObjectWrap<NapiComposition>::Unwrap(obj)->Init(std::move(impl));
  return obj;
}

// static
bool NapiComposition::IsInstance(Napi::ScriptWrappable* wrappable) {
  if (!wrappable) {
    return false;
  }
  if (static_cast<NapiComposition*>(wrappable)->type_id() == &kCompositionClassID) {
    return true;
  }
  return false;
}

void NapiComposition::Init(std::unique_ptr<Composition> impl) {
  DCHECK(impl);
  DCHECK(!impl_);

  impl_ = std::move(impl);

  // We only associate and call OnWrapped() once, when we init the root base.
  impl_->AssociateWithWrapper(this);
}

Value NapiComposition::PreloadAssetsMethod(const CallbackInfo& info) {
  DCHECK(impl_);

  if (info.Length() < 2) {
    ExceptionMessage::NotEnoughArguments(info.Env(), InterfaceName(), "PreloadAssets", "2");
    return Value();
  }

  auto arg0_retryFailed = NativeValueTraits<IDLBoolean>::NativeValue(info, 0);

  auto arg1_callback = NativeValueTraits<IDLFunction<NapiOnAssetsPreparedCallback>>::NativeValue(info, 1);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  impl_->PreloadAssets(arg0_retryFailed, std::move(arg1_callback));
  return info.Env().Undefined();
}

Value NapiComposition::UpdateImageMethod(const CallbackInfo& info) {
  DCHECK(impl_);

  if (info.Length() < 3) {
    ExceptionMessage::NotEnoughArguments(info.Env(), InterfaceName(), "UpdateImage", "3");
    return Value();
  }

  auto arg0_resourceId = NativeValueTraits<IDLString>::NativeValue(info, 0);

  auto arg1_image = NativeValueTraits<NapiImage>::NativeValue(info, 1);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  auto arg2_callback = NativeValueTraits<IDLFunction<NapiOnResourceUpdateCallback>>::NativeValue(info, 2);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  impl_->UpdateImage(std::move(arg0_resourceId), arg1_image, std::move(arg2_callback));
  return info.Env().Undefined();
}

Value NapiComposition::UpdateAudioMethod(const CallbackInfo& info) {
  DCHECK(impl_);

  if (info.Length() < 3) {
    ExceptionMessage::NotEnoughArguments(info.Env(), InterfaceName(), "UpdateAudio", "3");
    return Value();
  }

  auto arg0_resourceId = NativeValueTraits<IDLString>::NativeValue(info, 0);

  auto arg1_audio = NativeValueTraits<NapiPreloadedAudio>::NativeValue(info, 1);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  auto arg2_callback = NativeValueTraits<IDLFunction<NapiOnResourceUpdateCallback>>::NativeValue(info, 2);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  impl_->UpdateAudio(std::move(arg0_resourceId), arg1_audio, std::move(arg2_callback));
  return info.Env().Undefined();
}

Value NapiComposition::UpdateVideoMethod(const CallbackInfo& info) {
  DCHECK(impl_);

  if (info.Length() < 3) {
    ExceptionMessage::NotEnoughArguments(info.Env(), InterfaceName(), "UpdateVideo", "3");
    return Value();
  }

  auto arg0_resourceId = NativeValueTraits<IDLString>::NativeValue(info, 0);

  auto arg1_alphaVideo = NativeValueTraits<NapiAlphaVideo>::NativeValue(info, 1);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  auto arg2_callback = NativeValueTraits<IDLFunction<NapiOnResourceUpdateCallback>>::NativeValue(info, 2);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  impl_->UpdateVideo(std::move(arg0_resourceId), arg1_alphaVideo, std::move(arg2_callback));
  return info.Env().Undefined();
}

Value NapiComposition::UpdateTextMethod(const CallbackInfo& info) {
  DCHECK(impl_);

  if (info.Length() < 3) {
    ExceptionMessage::NotEnoughArguments(info.Env(), InterfaceName(), "UpdateText", "3");
    return Value();
  }

  auto arg0_layerName = NativeValueTraits<IDLString>::NativeValue(info, 0);

  auto arg1_text = NativeValueTraits<IDLString>::NativeValue(info, 1);

  auto arg2_callback = NativeValueTraits<IDLFunction<NapiOnResourceUpdateCallback>>::NativeValue(info, 2);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  impl_->UpdateText(std::move(arg0_layerName), std::move(arg1_text), std::move(arg2_callback));
  return info.Env().Undefined();
}

Value NapiComposition::UpdateFontMethod(const CallbackInfo& info) {
  DCHECK(impl_);

  if (info.Length() < 3) {
    ExceptionMessage::NotEnoughArguments(info.Env(), InterfaceName(), "UpdateFont", "3");
    return Value();
  }

  auto arg0_fontName = NativeValueTraits<IDLString>::NativeValue(info, 0);

  auto arg1_font = NativeValueTraits<NapiFont>::NativeValue(info, 1);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  auto arg2_callback = NativeValueTraits<IDLFunction<NapiOnResourceUpdateCallback>>::NativeValue(info, 2);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  impl_->UpdateFont(std::move(arg0_fontName), arg1_font, std::move(arg2_callback));
  return info.Env().Undefined();
}

Value NapiComposition::DisposeMethod(const CallbackInfo& info) {
  DCHECK(impl_);

  impl_->Dispose();
  return info.Env().Undefined();
}

// static
Napi::Class* NapiComposition::Class(Napi::Env env) {
  auto* clazz = env.GetInstanceData<Napi::Class>(kCompositionClassID);
  if (clazz) {
    return clazz;
  }

  base::InlineVector<Wrapped::PropertyDescriptor, 7> props;

  // Attributes

  // Methods
  AddInstanceMethod(props, "preloadAssets", &NapiComposition::PreloadAssetsMethod);
  AddInstanceMethod(props, "updateImage", &NapiComposition::UpdateImageMethod);
  AddInstanceMethod(props, "updateAudio", &NapiComposition::UpdateAudioMethod);
  AddInstanceMethod(props, "updateVideo", &NapiComposition::UpdateVideoMethod);
  AddInstanceMethod(props, "updateText", &NapiComposition::UpdateTextMethod);
  AddInstanceMethod(props, "updateFont", &NapiComposition::UpdateFontMethod);
  AddInstanceMethod(props, "dispose", &NapiComposition::DisposeMethod);

  // Cache the class
  clazz = new Napi::Class(Wrapped::DefineClass(env, "Composition", props.size(), props.data<const napi_property_descriptor>()));
  env.SetInstanceData<Napi::Class>(kCompositionClassID, clazz);
  return clazz;
}

// static
Function NapiComposition::Constructor(Napi::Env env) {
  FunctionReference* ref = env.GetInstanceData<FunctionReference>(kCompositionConstructorID);
  if (ref) {
    return ref->Value();
  }

  // Cache the constructor for future use
  ref = new FunctionReference();
  ref->Reset(Class(env)->Get(env), 1);
  env.SetInstanceData<FunctionReference>(kCompositionConstructorID, ref);
  return ref->Value();
}

// static
void NapiComposition::Install(Napi::Env env, Object& target) {
  if (target.Has("Composition").FromMaybe(false)) {
    return;
  }
  target.Set("Composition", Constructor(env));
}

}  // namespace animax
}  // namespace lynx
