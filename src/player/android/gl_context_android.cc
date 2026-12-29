// Copyright 2023 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/player/android/gl_context_android.h"

#include <optional>

#include "base/include/no_destructor.h"
#include "src/base/gl/android/egl_util.h"
#include "src/base/gl/gl_util.h"
#include "src/base/log/log.h"

namespace lynx {
namespace animax {

namespace {
// Keep thread exit independent of EGL teardown. Only Instance creates GL
// resources, and the owning worker explicitly resets them after Skity.
std::optional<AnimaXEGLContext> &ThreadEGLContext() {
  static thread_local base::NoDestructor<std::optional<AnimaXEGLContext>> slot;
  return *slot;
}
}  // namespace

AnimaXEGLContext &AnimaXEGLContext::Instance() {
  auto &context = ThreadEGLContext();
  if (!context) {
    context.emplace(IsNoConfigContextSupported(),
                    IsSurfacelessContextSupported());
  }
  return *context;
}

bool IsEGLContextCurrent() {
  auto &context = ThreadEGLContext();
  return context && context->Valid() && context->IsCurrent();
}

bool MakeExistingEGLContextCurrent() {
  auto &context = ThreadEGLContext();
  return context && context->Valid() && context->MakeCurrent();
}

void ResetEGLContext() { ThreadEGLContext().reset(); }

AnimaXEGLContext::AnimaXEGLContext(bool is_no_config_context_supported,
                                   bool is_surfaceless_context_supported)
    : is_no_config_context_supported_(is_no_config_context_supported),
      is_surfaceless_context_supported_(is_surfaceless_context_supported) {
  ANIMAX_LOGI("AnimaXEGLContext construct, is_no_config_context_supported: "
              << is_no_config_context_supported
              << ", is_surfaceless_context_supported: "
              << is_surfaceless_context_supported);
  EnsureContext();
}

AnimaXEGLContext::~AnimaXEGLContext() {
  if (context_ != EGL_NO_CONTEXT) {
    if (IsCurrent()) {
      ReleaseCurrent();
    }
    eglDestroyContext(display_, context_);
  }
  if (fake_surface_ != EGL_NO_SURFACE) {
    eglDestroySurface(display_, fake_surface_);
  }
  ANIMAX_LOGI("AnimaXEGLContext destruct");
}

void AnimaXEGLContext::EnsureContext() {
  if (is_valid_) {
    // Now the context is already created, do nothing.
    return;
  }
  if (is_no_config_context_supported_) {
    // This device support "EGL_KHR_no_config_context" extension.
    // initialize EGLContext with "EGL_NO_CONFIG_KHR" as config.
    config_ = EGL_NO_CONFIG_KHR;
  } else {
    // This device doesn't support "EGL_KHR_no_config_context" extension.
    // initialize EGLContext with predefined config.
    config_ = GetEGLConfigRGBA8(GetEGLDisplay());
    ANIMAX_LOGI(
        "This device doesn't support \"EGL_KHR_no_config_context\" extension");
  }

  EGLint attrib_list[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  context_ =
      eglCreateContext(GetEGLDisplay(), config_, EGL_NO_CONTEXT, attrib_list);
  if (context_ == EGL_NO_CONTEXT) {
    ANIMAX_LOGE("eglCreateContext failed, context_: " << context_);
    return;
  } else {
    ANIMAX_LOGI("eglCreateContext success, context_: " << context_);
  }

  if (!is_surfaceless_context_supported_) {
    // This device does not support "EGL_KHR_surfaceless_context" extension.
    // The EGLContext could not be made current with draw and read surface as
    // EGL_NO_SURFACE. We have to create a fake surface to make the context
    // current
    const EGLint attrib_list_surface[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1,
                                          EGL_NONE};
    // It could be possible that the device support "EGL_KHR_no_config_context"
    // but it does not support "EGL_KHR_surfaceless_context", we have to set the
    // predefined config_
    fake_surface_ = eglCreatePbufferSurface(GetEGLDisplay(),
                                            GetEGLConfigRGBA8(GetEGLDisplay()),
                                            attrib_list_surface);
    if (fake_surface_ == EGL_NO_SURFACE) {
      ANIMAX_LOGE("Failed to create a fake surface for EGLContext");
      // MakeCurrent may retry EnsureContext on this same instance.
      eglDestroyContext(display_, context_);
      context_ = EGL_NO_CONTEXT;
      return;
    }
  }

  is_valid_ = true;
}

bool AnimaXEGLContext::MakeCurrent(EGLSurface draw_surface,
                                   EGLSurface read_surface) {
  if (!is_valid_) {
    ANIMAX_LOGE(
        "Try to MakeCurrent with an invalid EGLContext, so try to ensure "
        "first.");
    EnsureContext();
  }

  if (!is_valid_) {
    ANIMAX_LOGE("Try to MakeCurrent with an invalid EGLContext.");
    return false;
  }

  // TODO(linyiyi): cache current context and surface in thread_local variables
  // to reduce eglMakeCurrent calls
  bool success = false;
  if (draw_surface == EGL_NO_SURFACE || read_surface == EGL_NO_SURFACE) {
    // Make eglContext current without draw and read surface.
    if (fake_surface_ == EGL_NO_SURFACE) {
      // This device support "EGL_KHR_surfaceless_context" extension.
      success = eglMakeCurrent(GetEGLDisplay(), EGL_NO_SURFACE, EGL_NO_SURFACE,
                               context_);
      if (!success) {
        ANIMAX_LOGE("eglMakeCurrent Failed, error: "
                    << eglGetError() << ", draw_surface: " << EGL_NO_SURFACE
                    << ", read_surface: " << EGL_NO_SURFACE
                    << ", context: " << context_);
      }
    } else {
      // This device doesn't support "EGL_KHR_surfaceless_context" extension.
      // The EGLContext could be made current with draw and read surface as
      // fake_surface_.
      success = eglMakeCurrent(GetEGLDisplay(), fake_surface_, fake_surface_,
                               context_);
      if (!success) {
        ANIMAX_LOGE("eglMakeCurrent Failed, error: "
                    << eglGetError() << ", draw_surface: " << fake_surface_
                    << ", read_surface: " << fake_surface_
                    << ", context: " << context_);
      }
    }
  } else {
    success =
        eglMakeCurrent(GetEGLDisplay(), draw_surface, read_surface, context_);
    if (!success) {
      ANIMAX_LOGE("eglMakeCurrent Failed, error: "
                  << eglGetError() << ", draw_surface: " << draw_surface
                  << ", read_surface: " << read_surface
                  << ", context: " << context_);
    }
  }

  return success;
}

bool AnimaXEGLContext::IsCurrent() const {
  EGLContext current_context = eglGetCurrentContext();
  return current_context == context_;
}

void AnimaXEGLContext::ReleaseCurrent() {
  if (!is_valid_) {
    return;
  }
  EGLDisplay display = GetEGLDisplay();
  if (display == EGL_NO_DISPLAY) {
    return;
  }
  if (!eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE,
                      EGL_NO_CONTEXT)) {
    ANIMAX_LOGE("Failed to ReleaseCurrent, error: " << eglGetError());
  }
}

bool AnimaXEGLContext::Valid() const { return is_valid_; }

EGLConfig AnimaXEGLContext::Config() const { return config_; }

EGLDisplay AnimaXEGLContext::GetEGLDisplay() {
  if (display_ == EGL_NO_DISPLAY) {
    display_ = GetEGLDefaultDisplay();
    ANIMAX_LOGE("GetEGLDisplay, display: " << display_);
  }

  return display_;
}

ScopedEGLContext::ScopedEGLContext(bool ensure) : ensure_(ensure) {
  if (!ensure_) {
    return;
  }
  ready_ = AnimaXEGLContext::Instance().MakeCurrent();
  if (!ready_) {
    ANIMAX_LOGE(
        "ScopedEGLContext: MakeCurrent failed, GL work will be skipped");
  }
}

ScopedEGLContext::~ScopedEGLContext() {
  // Only release what we successfully made current; releasing without a prior
  // MakeCurrent would disturb a context owned by another scope/caller.
  if (ensure_ && ready_) {
    AnimaXEGLContext::Instance().ReleaseCurrent();
  }
}

}  // namespace animax
}  // namespace lynx
