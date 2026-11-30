// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_RENDER_GPU_CONTEXT_TEST_UTILS_H_
#define ANIMAX_SRC_RENDER_GPU_CONTEXT_TEST_UTILS_H_

#include "gmock/gmock.h"
#include "skity/gpu/gpu_context.hpp"

namespace lynx {
namespace animax {

class MockGPUContext : public skity::GPUContext {
 public:
  MOCK_METHOD(skity::GPUBackendType, GetBackendType, (), (const, override));
  MOCK_METHOD(std::unique_ptr<skity::GPUSurface>, CreateSurface,
              (skity::GPUSurfaceDescriptor*), (override));
  MOCK_METHOD(std::unique_ptr<skity::GPUPresenter>, CreatePresenter,
              (skity::GPUPresenterDescriptor*), (override));
  MOCK_METHOD(std::shared_ptr<skity::Texture>, CreateTexture,
              (skity::TextureFormat, uint32_t, uint32_t, skity::AlphaType),
              (override));
  MOCK_METHOD(std::shared_ptr<skity::Texture>, CreateTextureWithDesc,
              (const skity::TextureDescriptor*), (override));
  MOCK_METHOD(std::shared_ptr<skity::Texture>, WrapTexture,
              (skity::GPUBackendTextureInfo*, skity::ReleaseCallback,
               skity::ReleaseUserData),
              (override));
  MOCK_METHOD(std::unique_ptr<skity::GPURenderTarget>, CreateRenderTarget,
              (const skity::GPURenderTargetDescriptor&), (override));
  MOCK_METHOD(std::shared_ptr<skity::Image>, MakeSnapshot,
              (std::unique_ptr<skity::GPURenderTarget>), (override));
  MOCK_METHOD(void, SetResourceCacheLimit, (size_t), (override));
  MOCK_METHOD(std::shared_ptr<skity::GPUSemaphore>, CreateSemaphore, (),
              (override));
  MOCK_METHOD(void, ImportSemaphore,
              (skity::GPUSemaphore*, const skity::GPUSemaphoreImportInfo&),
              (override));
};

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_RENDER_GPU_CONTEXT_TEST_UTILS_H_
