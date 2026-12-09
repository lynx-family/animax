// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/base/util/android/metrics_callback_android.h"

#include "base/include/platform/android/jni_utils.h"
#include "platform/android/animax_android/src/main/jni/gen/AnimaXMetricsCallback_jni.h"
#include "platform/android/animax_android/src/main/jni/gen/AnimaXMetricsCallback_register_jni.h"
#include "src/base/util/android/java_only_map.h"
#include "src/base/util/expired_cache.h"

namespace animax {
namespace jni {

bool RegisterJNIForAnimaXMetricsCallback(JNIEnv* env) {
  if (!RegisterNativesImpl(env)) return false;
  lynx::animax::expired_cache::SetReporter([](const char* name,
                                              const auto& metrics) {
    auto* worker = lynx::base::android::AttachCurrentThread();
    if (!worker) return;
    lynx::animax::android::JavaOnlyMap props;
    for (const auto& [key, value] : metrics) props.PushDouble(key, value);
    auto event = lynx::base::android::JNIConvertHelper::ConvertToJNIStringUTF(
        worker, name);
    Java_AnimaXMetricsCallback_reportGlobalEvent(worker, event.Get(),
                                                 props.jni_object());
  });
  return true;
}

}  // namespace jni
}  // namespace animax

namespace lynx {
namespace animax {

void MetricsCallbackAndroid::OnMetricsReady(jobject metrics) {
  JNIEnv* env = lynx::base::android::AttachCurrentThread();
  Java_AnimaXMetricsCallback_onMetricsReady(env, java_callback_.Get(), metrics,
                                            java_events_map_.Get());
}

}  // namespace animax
}  // namespace lynx
