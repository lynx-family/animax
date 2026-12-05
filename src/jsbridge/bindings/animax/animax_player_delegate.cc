// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/jsbridge/bindings/animax/animax_player_delegate.h"

#include <cmath>

#include "base/include/closure.h"
#include "include/base/util/color_util.h"
#include "include/player/animax_player.h"
#include "include/property/animax_player_global.h"
#include "include/property/animax_value_param.h"
#include "include/property/property_update_request.h"
#include "include/property/property_update_response.h"
#include "src/jsbridge/bindings/animax/napi_on_assets_prepared_callback.h"
#include "src/jsbridge/bindings/animax/napi_on_layer_bounds_callback.h"
#include "src/jsbridge/bindings/animax/napi_on_layer_property_callback.h"
#include "src/jsbridge/bindings/animax/napi_on_property_callback.h"
#include "src/jsbridge/bindings/animax/napi_task_runner.h"
#include "src/jsbridge/bindings/animax/napi_value_param.h"
#include "src/jsbridge/bindings/animax/preload_host.h"
#include "src/jsbridge/bindings/animax/preloaded_resource.h"
#include "src/player/layer_query.h"

namespace lynx {
namespace animax {

namespace {

std::unique_ptr<AnimaXValueParam> ToAnimaXValueParam(const ValueParam& value) {
  if (value.hasStringValue()) {
    return std::make_unique<AnimaXValueParam>(value.stringValue(),
                                              value.frameIndex());
  } else if (value.hasBoolValue()) {
    return std::make_unique<AnimaXValueParam>(value.boolValue(),
                                              value.frameIndex());
  } else if (value.hasPointX() && value.hasPointY()) {
    return std::make_unique<AnimaXValueParam>(value.pointX(), value.pointY(),
                                              value.frameIndex());
  } else if (value.hasDoubleValue()) {
    return std::make_unique<AnimaXValueParam>(value.doubleValue(),
                                              value.frameIndex());
  }
  return std::make_unique<AnimaXValueParam>();
}

std::unique_ptr<AnimaXValueParam> ToAnimaXValueParamForLayer(
    const ValueParam& value, LayerPropertyType layer_type) {
  switch (layer_type) {
    case LayerPropertyType::kTextColor:
    case LayerPropertyType::kColor:
    case LayerPropertyType::kStrokeColor:
    case LayerPropertyType::kDropShadowColor:
      if (value.hasDoubleValue()) {
        return std::make_unique<AnimaXValueParam>(
            static_cast<int32_t>(value.doubleValue()), value.frameIndex());
      } else if (value.hasStringValue()) {
        int32_t color_value = ColorUtil::ParseHexColor(value.stringValue());
        return std::make_unique<AnimaXValueParam>(color_value,
                                                  value.frameIndex());
      }
      break;
    default:
      break;
  }
  return ToAnimaXValueParam(value);
}

template <typename RequestCreator, typename UpdateMethod>
void UpdateProperty(std::weak_ptr<AnimaXPlayer> player,
                    std::unique_ptr<AnimaXValueParam> animax_value,
                    std::unique_ptr<NapiOnPropertyCallback> callback,
                    RequestCreator&& request_creator,
                    UpdateMethod&& update_method) {
  auto shared_player = player.lock();
  if (!shared_player || !animax_value || !callback) {
    return;
  }

  auto task_runner = NapiTaskRunner{callback->Env(nullptr)};

  auto request = request_creator(
      std::move(animax_value),
      [callback = std::move(callback), task_runner = std::move(task_runner)](
          const PropertyUpdateResponse& response) mutable {
        task_runner.PostTask([response, callback = std::move(callback)]() {
          callback->Invoke(response.IsSuccess(),
                           static_cast<int16_t>(response.GetErrorType()));
        });
      });

  update_method(shared_player, std::move(request));
}

// Reads a requestId from the raw JS value without converting other types, so
// updateComposition and cancelCompositionBinding accept exactly the same input.
bool ReadRequestId(const Napi::Value& value, uint64_t& request_id) {
  if (!value.IsNumber()) {
    return false;
  }
  const double number = value.As<Napi::Number>().DoubleValue();
  if (!std::isfinite(number) || number < 1 || number > 9007199254740991.0 ||
      std::floor(number) != number) {
    return false;
  }
  request_id = static_cast<uint64_t>(number);
  return true;
}

}  // namespace

std::unique_ptr<AnimaXPlayerDelegate> AnimaXPlayerDelegate::Create(
    const std::string& id) {
  auto weak_player = AnimaXPlayerGlobal::Find(id);
  // If the id was not found, the player will be nullptr, the later napi call
  // will fail
  return std::unique_ptr<AnimaXPlayerDelegate>(
      new AnimaXPlayerDelegate(std::move(weak_player)));
}

AnimaXPlayerDelegate::AnimaXPlayerDelegate(
    std::weak_ptr<AnimaXPlayer> weak_player, uint64_t instance_token)
    : weak_player_(std::move(weak_player)), instance_token_(instance_token) {}

AnimaXPlayerDelegate::~AnimaXPlayerDelegate() = default;

void AnimaXPlayerDelegate::UpdateLayerProperty(
    const Napi::Number& type, const Napi::String& layer_name,
    std::unique_ptr<ValueParam> value,
    std::unique_ptr<NapiOnPropertyCallback> callback) {
  if (value == nullptr) {
    return;
  }

  auto layer_type = static_cast<LayerPropertyType>(type.Int32Value());
  std::vector<std::string> keys = {AnimaXKeyPath::kGlobstarKey};
  auto layer_name_utf8 = layer_name.Utf8Value();
  if (layer_name_utf8 != AnimaXKeyPath::kGlobstarKey) {
    keys.emplace_back(layer_name_utf8);
  }
  auto key_path = std::make_unique<AnimaXKeyPath>(keys);
  auto animax_value = ToAnimaXValueParamForLayer(*value, layer_type);

  UpdateProperty(
      weak_player_, std::move(animax_value), std::move(callback),
      [layer_type, key_path = std::move(key_path)](
          std::unique_ptr<AnimaXValueParam> value,
          AnimaXPropertyCallback callback) mutable {
        return LayerStaticRequest::Make(layer_type, std::move(key_path),
                                        std::move(value), std::move(callback));
      },
      [](auto& updater, auto request) {
        updater->UpdateLayerProperty(std::move(request));
      });
}

void AnimaXPlayerDelegate::SetResourceProperty(
    const Napi::Number& type, const Napi::String& id,
    std::unique_ptr<ValueParam> value,
    std::unique_ptr<NapiOnPropertyCallback> callback) {
  if (value == nullptr) {
    return;
  }

  auto resource_type = static_cast<ResourcePropertyType>(type.Int32Value());
  auto resource_id = id.Utf8Value();

  auto animax_value = ToAnimaXValueParam(*value);
  UpdateProperty(
      weak_player_, std::move(animax_value), std::move(callback),
      [resource_type, resource_id = std::move(resource_id)](
          std::unique_ptr<AnimaXValueParam> value,
          AnimaXPropertyCallback callback) mutable {
        return ResourceUpdateRequest::Make(
            resource_type, std::move(resource_id), std::move(value),
            std::move(callback));
      },
      [](auto& updater, auto request) {
        updater->SetResourceProperty(std::move(request));
      });
}

void AnimaXPlayerDelegate::SubmitResourcePropertiesUpdate(
    std::unique_ptr<NapiOnPropertyCallback> callback) {
  auto player = weak_player_.lock();
  if (!player || !callback) {
    return;
  }
  if (player->IsCompositionMode()) {
    auto env = callback->Env(nullptr);
    auto runner = NapiTaskRunner{env};
    auto host = PreloadHost::FromEnv(env);
    runner.PostTask([callback = std::move(callback), had_host = host != nullptr,
                     host = std::weak_ptr<PreloadHost>(host)] {
      bool valid = false;
      auto env = callback->Env(&valid);
      if (!valid) return;
      Napi::ContextScope context_scope(env);
      Napi::HandleScope handle_scope(env);
      auto owner = host.lock();
      if (had_host &&
          (!owner || !owner->IsValid() || PreloadHost::FromEnv(env) != owner)) {
        auto* storage = env.GetInstanceData<binding::HolderStorage>(
            kNapiOnPropertyCallbackClassID);
        storage->PopHolder(reinterpret_cast<uintptr_t>(callback.get()));
        return;
      }
      callback->Invoke(
          false, static_cast<int16_t>(PropertyUpdateResult::kSourceConflict));
    });
    return;
  }

  // Create the runner on the JS thread while the environment is still alive.
  auto task_runner = NapiTaskRunner{callback->Env(nullptr)};
  player->LoadAssetsWithCallback(
      [callback = std::move(callback),
       task_runner = std::move(task_runner)]() mutable {
        task_runner.PostTask(
            [callback = std::move(callback)]() { callback->Invoke(true, 0); });
      });
}

void AnimaXPlayerDelegate::UpdateComposition(
    Composition* composition, const Napi::Value& request_id_value,
    std::unique_ptr<NapiOnAssetsPreparedCallback> callback) {
  // The callback was constructed by this invocation's IDL entry. A shared JS
  // context can expose a receiver from another Env; reject before using its
  // runner, acquiring Composition references, or registering a Player request.
  auto env = callback->Env(nullptr);
  auto player = weak_player_.lock();
  uint64_t request_id = 0;
  CompositionBindingError error;
  if (NapiEnv() != env || composition->NapiEnv() != env) {
    error = {"HostMismatch",
             "Receiver and Composition must belong to the calling environment"};
  } else if (!instance_token_) {
    error = {"UnsupportedCapability",
             "Use the checked CompositionElement factory"};
  } else if (!ReadRequestId(request_id_value, request_id)) {
    error = {"InvalidArgument", "requestId must be a positive safe integer"};
  } else if (!player) {
    error = {"Destroyed", "The player is unavailable"};
  } else {
    error = player->ValidateCompositionReceiver(instance_token_,
                                                PreloadHost::FromEnv(env));
  }
  if (!error.IsSuccess()) {
    auto runner = NapiTaskRunner{env};
    auto host = PreloadHost::FromEnv(env);
    runner.PostTask([callback = std::move(callback), error = std::move(error),
                     had_host = host != nullptr,
                     host = std::weak_ptr<PreloadHost>(host)] {
      bool valid = false;
      auto env = callback->Env(&valid);
      if (!valid) return;
      Napi::ContextScope context_scope(env);
      Napi::HandleScope handle_scope(env);
      auto owner = host.lock();
      if (had_host &&
          (!owner || !owner->IsValid() || PreloadHost::FromEnv(env) != owner)) {
        auto* storage = env.GetInstanceData<binding::HolderStorage>(
            kNapiOnAssetsPreparedCallbackClassID);
        storage->PopHolder(reinterpret_cast<uintptr_t>(callback.get()));
        return;
      }
      callback->Invoke(false, env.Null(), error.code, error.message);
    });
    return;
  }
  composition->Bind(std::move(player), instance_token_, request_id,
                    std::move(callback));
}

void AnimaXPlayerDelegate::CancelCompositionBinding(
    const Napi::Value& request_id_value) {
  // Keep the raw IDL argument so validation and errors use the caller's Env,
  // even when its JS context can reach a receiver from another Env.
  auto env = request_id_value.Env();
  auto fail = [env](const std::string& code, const std::string& message) {
    auto error = Napi::Error::New(env, message.c_str());
    error.Set("code", Napi::String::New(env, code));
    error.ThrowAsJavaScriptException();
  };
  if (NapiEnv() != env) {
    return fail("HostMismatch",
                "Receiver must belong to the calling environment");
  }
  if (!instance_token_) {
    return fail("UnsupportedCapability",
                "Use the checked CompositionElement factory");
  }
  uint64_t request_id = 0;
  if (!ReadRequestId(request_id_value, request_id)) {
    return fail("InvalidArgument", "requestId must be a positive safe integer");
  }
  auto player = weak_player_.lock();
  if (!player) {
    return fail("Destroyed", "The player is unavailable");
  }
  auto error = player->ValidateCompositionReceiver(instance_token_,
                                                   PreloadHost::FromEnv(env));
  if (!error.IsSuccess()) {
    return fail(error.code, error.message);
  }
  player->CancelCompositionBinding(request_id);
}

void AnimaXPlayerDelegate::Play() {
  auto player = weak_player_.lock();
  if (player) {
    player->Play();
  }
}

void AnimaXPlayerDelegate::GetLayerBounds(
    const Napi::String& layer_name, const Napi::Number& layer_bounds_space,
    std::unique_ptr<NapiOnLayerBoundsCallback> callback) {
  auto shared_player = weak_player_.lock();
  if (!shared_player || !callback) {
    return;
  }
  auto task_runner = NapiTaskRunner{callback->Env(nullptr)};
  shared_player->GetLayerBounds(
      layer_name.Utf8Value(),
      static_cast<LayerBoundsSpace>(layer_bounds_space.Int32Value()),
      [callback = std::move(callback), task_runner = std::move(task_runner)](
          bool success, float x, float y, float width, float height) mutable {
        task_runner.PostTask(
            [success, x, y, width, height, callback = std::move(callback)]() {
              callback->Invoke(success, x, y, width, height);
            });
      });
}

void AnimaXPlayerDelegate::GetLayerProperty(
    const Napi::Number& type, const Napi::String& layer_name,
    std::unique_ptr<NapiOnLayerPropertyCallback> callback) {
  auto player = weak_player_.lock();
  if (!player || !callback) {
    return;
  }
  auto query = LayerQueryType::kUnsupported;
  if (type.DoubleValue() ==
      static_cast<double>(LayerPropertyType::kTransformPosition)) {
    query = LayerQueryType::kPosition;
  }
  auto task_runner = NapiTaskRunner{callback->Env(nullptr)};
  player->QueryLayer(
      layer_name.Utf8Value(), query, LayerBoundsSpace::kParent,
      [callback = std::move(callback), task_runner = std::move(task_runner)](
          const LayerQueryResult& result) mutable {
        task_runner.PostTask([result, callback = std::move(callback)] {
          bool valid;
          auto env = callback->Env(&valid);
          if (!valid) {
            return;
          }
          Napi::ContextScope context_scope(env);
          Napi::HandleScope handle_scope(env);
          if (result.success) {
            const auto& position = result.position;
            auto value = Napi::Object::New(env);
            value.Set("x", position.x);
            value.Set("y", position.y);
            value.Set("z", position.z);
            callback->Invoke(true, value);
            return;
          }
          callback->Invoke(false, env.Undefined());
        });
      });
}

}  // namespace animax
}  // namespace lynx
