// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

// This file has been auto-generated from the Jinja2 template
// third_party/binding/idl-codegen/templates/napi_interface.cc.tmpl
// by the script code_generator_napi.py.
// DO NOT MODIFY!

// clang-format off
#include "jsbridge/bindings/animax/napi_composition_element.h"

#include <vector>
#include <utility>

#include "base/include/vector.h"

#include "src/base/log/log.h"
#include "src/jsbridge/bindings/animax/animax_player_delegate.h"
#include "src/jsbridge/bindings/animax/napi_composition.h"
#include "src/jsbridge/bindings/animax/napi_on_assets_prepared_callback.h"
#include "src/jsbridge/bindings/animax/napi_on_layer_bounds_callback.h"
#include "src/jsbridge/bindings/animax/napi_on_layer_property_callback.h"
#include "src/jsbridge/bindings/animax/napi_on_property_callback.h"
#include "src/jsbridge/bindings/animax/napi_value_param.h"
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
const uint64_t kCompositionElementClassID = reinterpret_cast<uint64_t>(&kCompositionElementClassID);
const uint64_t kCompositionElementConstructorID = reinterpret_cast<uint64_t>(&kCompositionElementConstructorID);

using Wrapped = binding::NapiBaseWrapped<NapiCompositionElement>;
typedef Value (NapiCompositionElement::*InstanceCallback)(const CallbackInfo& info);
typedef void (NapiCompositionElement::*InstanceSetterCallback)(const CallbackInfo& info, const Value& value);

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

NapiCompositionElement::NapiCompositionElement(const CallbackInfo& info, bool skip_init_as_base)
    : NapiBridge(info) {
  set_type_id((void*)&kCompositionElementClassID);

  // If this is a base class or created by native, skip initialization since
  // impl side needs to have control over the construction of the impl object.
  if (skip_init_as_base || (info.Length() == 1 && info[0].IsExternal())) {
    return;
  }
  Init(info);
}

void NapiCompositionElement::Init(const CallbackInfo& info) {
  if (info.Length() < 1) {
    ExceptionMessage::NotEnoughArguments(info.Env(), InterfaceName(), "Constructor", "1");
    return;
  }

  auto arg0_id = NativeValueTraits<IDLString>::NativeValue(info, 0);

  auto impl = AnimaXPlayerDelegate::Create(std::move(arg0_id));
  Init(std::move(impl));
}

AnimaXPlayerDelegate* NapiCompositionElement::ToImplUnsafe() {
  return impl_.get();
}

// static
Object NapiCompositionElement::Wrap(std::unique_ptr<AnimaXPlayerDelegate> impl, Napi::Env env) {
  DCHECK(impl);
  auto obj = Constructor(env).New({Napi::External::New(env, nullptr, nullptr, nullptr)});
  ObjectWrap<NapiCompositionElement>::Unwrap(obj)->Init(std::move(impl));
  return obj;
}

// static
bool NapiCompositionElement::IsInstance(Napi::ScriptWrappable* wrappable) {
  if (!wrappable) {
    return false;
  }
  if (static_cast<NapiCompositionElement*>(wrappable)->type_id() == &kCompositionElementClassID) {
    return true;
  }
  return false;
}

void NapiCompositionElement::Init(std::unique_ptr<AnimaXPlayerDelegate> impl) {
  DCHECK(impl);
  DCHECK(!impl_);

  impl_ = std::move(impl);

  // We only associate and call OnWrapped() once, when we init the root base.
  impl_->AssociateWithWrapper(this);
}

Value NapiCompositionElement::UpdateLayerPropertyMethod(const CallbackInfo& info) {
  DCHECK(impl_);

  if (info.Length() < 4) {
    ExceptionMessage::NotEnoughArguments(info.Env(), InterfaceName(), "UpdateLayerProperty", "4");
    return Value();
  }

  auto arg0_type = NativeValueTraits<IDLNumber>::NativeValue(info, 0);

  auto arg1_layerName = NativeValueTraits<IDLString>::NativeValue(info, 1);

  auto arg2_param = NativeValueTraits<IDLDictionary<ValueParam>>::NativeValue(info, 2);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  auto arg3_callback = NativeValueTraits<IDLFunction<NapiOnPropertyCallback>>::NativeValue(info, 3);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  impl_->UpdateLayerProperty(arg0_type, std::move(arg1_layerName), std::move(arg2_param), std::move(arg3_callback));
  return info.Env().Undefined();
}

Value NapiCompositionElement::SetResourcePropertyMethod(const CallbackInfo& info) {
  DCHECK(impl_);

  if (info.Length() < 4) {
    ExceptionMessage::NotEnoughArguments(info.Env(), InterfaceName(), "SetResourceProperty", "4");
    return Value();
  }

  auto arg0_type = NativeValueTraits<IDLNumber>::NativeValue(info, 0);

  auto arg1_resourceId = NativeValueTraits<IDLString>::NativeValue(info, 1);

  auto arg2_param = NativeValueTraits<IDLDictionary<ValueParam>>::NativeValue(info, 2);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  auto arg3_callback = NativeValueTraits<IDLFunction<NapiOnPropertyCallback>>::NativeValue(info, 3);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  impl_->SetResourceProperty(arg0_type, std::move(arg1_resourceId), std::move(arg2_param), std::move(arg3_callback));
  return info.Env().Undefined();
}

Value NapiCompositionElement::SubmitResourcePropertiesUpdateMethod(const CallbackInfo& info) {
  DCHECK(impl_);

  if (info.Length() < 1) {
    ExceptionMessage::NotEnoughArguments(info.Env(), InterfaceName(), "SubmitResourcePropertiesUpdate", "1");
    return Value();
  }

  auto arg0_callback = NativeValueTraits<IDLFunction<NapiOnPropertyCallback>>::NativeValue(info, 0);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  impl_->SubmitResourcePropertiesUpdate(std::move(arg0_callback));
  return info.Env().Undefined();
}

Value NapiCompositionElement::GetLayerBoundsMethod(const CallbackInfo& info) {
  DCHECK(impl_);

  if (info.Length() < 3) {
    ExceptionMessage::NotEnoughArguments(info.Env(), InterfaceName(), "GetLayerBounds", "3");
    return Value();
  }

  auto arg0_layerName = NativeValueTraits<IDLString>::NativeValue(info, 0);

  auto arg1_layerBoundsSpace = NativeValueTraits<IDLNumber>::NativeValue(info, 1);

  auto arg2_callback = NativeValueTraits<IDLFunction<NapiOnLayerBoundsCallback>>::NativeValue(info, 2);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  impl_->GetLayerBounds(std::move(arg0_layerName), arg1_layerBoundsSpace, std::move(arg2_callback));
  return info.Env().Undefined();
}

Value NapiCompositionElement::GetLayerPropertyMethod(const CallbackInfo& info) {
  DCHECK(impl_);

  if (info.Length() < 3) {
    ExceptionMessage::NotEnoughArguments(info.Env(), InterfaceName(), "GetLayerProperty", "3");
    return Value();
  }

  auto arg0_type = NativeValueTraits<IDLNumber>::NativeValue(info, 0);

  auto arg1_layerName = NativeValueTraits<IDLString>::NativeValue(info, 1);

  auto arg2_callback = NativeValueTraits<IDLFunction<NapiOnLayerPropertyCallback>>::NativeValue(info, 2);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  impl_->GetLayerProperty(arg0_type, std::move(arg1_layerName), std::move(arg2_callback));
  return info.Env().Undefined();
}

Value NapiCompositionElement::UpdateCompositionMethod(const CallbackInfo& info) {
  DCHECK(impl_);

  if (info.Length() < 3) {
    ExceptionMessage::NotEnoughArguments(info.Env(), InterfaceName(), "UpdateComposition", "3");
    return Value();
  }

  auto arg0_composition = NativeValueTraits<NapiComposition>::NativeValue(info, 0);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  auto arg1_requestId = NativeValueTraits<IDLDouble>::NativeValue(info, 1);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  auto arg2_callback = NativeValueTraits<IDLFunction<NapiOnAssetsPreparedCallback>>::NativeValue(info, 2);
  if (info.Env().IsExceptionPending()) {
    return info.Env().Undefined();
  }

  impl_->UpdateComposition(arg0_composition, arg1_requestId, std::move(arg2_callback));
  return info.Env().Undefined();
}

Value NapiCompositionElement::CancelCompositionBindingMethod(const CallbackInfo& info) {
  DCHECK(impl_);

  if (info.Length() < 1) {
    ExceptionMessage::NotEnoughArguments(info.Env(), InterfaceName(), "CancelCompositionBinding", "1");
    return Value();
  }

  auto arg0_requestId = info[0];

  impl_->CancelCompositionBinding(arg0_requestId);
  return info.Env().Undefined();
}

Value NapiCompositionElement::PlayMethod(const CallbackInfo& info) {
  DCHECK(impl_);

  impl_->Play();
  return info.Env().Undefined();
}

// static
Napi::Class* NapiCompositionElement::Class(Napi::Env env) {
  auto* clazz = env.GetInstanceData<Napi::Class>(kCompositionElementClassID);
  if (clazz) {
    return clazz;
  }

  base::InlineVector<Wrapped::PropertyDescriptor, 8> props;

  // Attributes

  // Methods
  AddInstanceMethod(props, "updateLayerProperty", &NapiCompositionElement::UpdateLayerPropertyMethod);
  AddInstanceMethod(props, "setResourceProperty", &NapiCompositionElement::SetResourcePropertyMethod);
  AddInstanceMethod(props, "submitResourcePropertiesUpdate", &NapiCompositionElement::SubmitResourcePropertiesUpdateMethod);
  AddInstanceMethod(props, "getLayerBounds", &NapiCompositionElement::GetLayerBoundsMethod);
  AddInstanceMethod(props, "getLayerProperty", &NapiCompositionElement::GetLayerPropertyMethod);
  AddInstanceMethod(props, "updateComposition", &NapiCompositionElement::UpdateCompositionMethod);
  AddInstanceMethod(props, "cancelCompositionBinding", &NapiCompositionElement::CancelCompositionBindingMethod);
  AddInstanceMethod(props, "play", &NapiCompositionElement::PlayMethod);

  // Cache the class
  clazz = new Napi::Class(Wrapped::DefineClass(env, "CompositionElement", props.size(), props.data<const napi_property_descriptor>()));
  env.SetInstanceData<Napi::Class>(kCompositionElementClassID, clazz);
  return clazz;
}

// static
Function NapiCompositionElement::Constructor(Napi::Env env) {
  FunctionReference* ref = env.GetInstanceData<FunctionReference>(kCompositionElementConstructorID);
  if (ref) {
    return ref->Value();
  }

  // Cache the constructor for future use
  ref = new FunctionReference();
  ref->Reset(Class(env)->Get(env), 1);
  env.SetInstanceData<FunctionReference>(kCompositionElementConstructorID, ref);
  return ref->Value();
}

// static
void NapiCompositionElement::Install(Napi::Env env, Object& target) {
  if (target.Has("CompositionElement").FromMaybe(false)) {
    return;
  }
  target.Set("CompositionElement", Constructor(env));
}

}  // namespace animax
}  // namespace lynx
