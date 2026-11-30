// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/render/vk/context_vk.h"

#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/render/gpu_context_test_utils.h"

namespace lynx {
namespace animax {
namespace {

std::shared_ptr<skity::GPUContext> MakeContext() {
  return std::make_shared<testing::StrictMock<MockGPUContext>>();
}

TEST(ContextVkTest, SharesContextAndRejectsStaleGeneration) {
  // Reuse the same address to exercise the generation check independently.
  auto context = MakeContext();
  ContextVk cache([context] { return context; });
  EXPECT_EQ(cache.GetGPUContext(), context);
  const auto old_generation = cache.Generation();
  EXPECT_EQ(cache.GetGPUContext(), context);
  cache.Invalidate(context.get(), old_generation);
  EXPECT_EQ(cache.GetGPUContext(), context);
  EXPECT_GT(cache.Generation(), old_generation);
  cache.Invalidate(context.get(), old_generation);
  EXPECT_EQ(cache.GetGPUContext(), context);
  EXPECT_EQ(cache.AddInvalidationCallback(context.get(), old_generation, [] {}),
            0u);
}

TEST(ContextVkTest, FailedCreationIsCachedUntilExplicitRetry) {
  int creations = 0;
  ContextVk cache([&]() -> std::shared_ptr<skity::GPUContext> {
    ++creations;
    if (creations == 1) {
      EXPECT_EQ(cache.GetGPUContext(true), nullptr);
    }
    return nullptr;
  });
  EXPECT_EQ(cache.GetGPUContext(), nullptr);
  EXPECT_EQ(cache.GetGPUContext(), nullptr);
  EXPECT_EQ(creations, 1);
  EXPECT_EQ(cache.GetGPUContext(true), nullptr);
  EXPECT_EQ(creations, 2);
}

TEST(ContextVkTest, LostReplacementLatchesFailure) {
  int creations = 0;
  ContextVk cache([&] {
    ++creations;
    return MakeContext();
  });
  auto first = cache.GetGPUContext();
  cache.Invalidate(first.get(), cache.Generation());
  auto replacement = cache.GetGPUContext();
  ASSERT_NE(replacement, nullptr);
  cache.Invalidate(replacement.get(), cache.Generation());
  EXPECT_EQ(cache.GetGPUContext(), nullptr);
  EXPECT_EQ(cache.GetGPUContext(), nullptr);
  EXPECT_EQ(creations, 2);
  EXPECT_NE(cache.GetGPUContext(true), nullptr);
  EXPECT_EQ(creations, 3);
}

TEST(ContextVkTest, SuccessfulPresentationEndsLossEpisode) {
  ContextVk cache(MakeContext);
  auto first = cache.GetGPUContext();
  cache.Invalidate(first.get(), cache.Generation());
  auto replacement = cache.GetGPUContext();
  cache.OnFramePresented(replacement.get(), cache.Generation());
  cache.Invalidate(replacement.get(), cache.Generation());
  EXPECT_NE(cache.GetGPUContext(), nullptr);
}

TEST(ContextVkTest, StalePresentationCannotEndLossEpisode) {
  ContextVk cache(MakeContext);
  auto first = cache.GetGPUContext();
  const auto generation = cache.Generation();
  cache.Invalidate(first.get(), generation);
  auto replacement = cache.GetGPUContext();
  cache.OnFramePresented(first.get(), generation);
  cache.Invalidate(replacement.get(), cache.Generation());
  EXPECT_EQ(cache.GetGPUContext(), nullptr);
}

TEST(ContextVkTest, FailedReplacementCreationIsCached) {
  int creations = 0;
  ContextVk cache([&]() -> std::shared_ptr<skity::GPUContext> {
    return ++creations == 2 ? nullptr : MakeContext();
  });
  auto first = cache.GetGPUContext();
  cache.Invalidate(first.get(), cache.Generation());
  EXPECT_EQ(cache.GetGPUContext(), nullptr);
  EXPECT_EQ(cache.GetGPUContext(), nullptr);
  EXPECT_EQ(creations, 2);
  auto attached = cache.GetGPUContext(/*retry_failed=*/true);
  EXPECT_NE(attached, nullptr);
  EXPECT_EQ(cache.GetGPUContext(), attached);
  EXPECT_EQ(creations, 3);
}

TEST(ContextVkTest, AllWindowsRetireBeforeDetachedOwnerResources) {
  int creations = 0;
  int windows_retired = 0;
  bool resources_retired = false;
  std::weak_ptr<skity::GPUContext> retired;
  ContextVk cache([&] {
    if (++creations > 1) {
      EXPECT_TRUE(retired.expired());
      EXPECT_TRUE(resources_retired);
    }
    return MakeContext();
  });
  auto first_window = cache.GetGPUContext();
  auto second_window = first_window;
  retired = first_window;
  auto* context = first_window.get();
  const auto generation = cache.Generation();
  static constexpr uint8_t pixel[] = {0, 0, 0, 255};
  auto image = std::make_shared<ImageAsset>(ImageAssetModel{.id = "retained"});
  image->SetBitmap(Bitmap::MakeRGBA(1, 1, pixel, nullptr, nullptr));
  ASSERT_NE(cache.Images().GetImage(image, nullptr), nullptr);
  cache.AddInvalidationCallback(context, generation, [&] {
    EXPECT_EQ(windows_retired, 2);
    EXPECT_TRUE(image->RequiresReload());
    EXPECT_FALSE(retired.expired());
    resources_retired = true;
  });
  for (auto* window : {&first_window, &second_window}) {
    cache.AddInvalidationCallback(
        context, generation,
        [&, window] {
          EXPECT_TRUE(image->HasRenderImage());
          window->reset();
          ++windows_retired;
          EXPECT_FALSE(retired.expired());
          EXPECT_EQ(cache.GetGPUContext(true), nullptr);
          EXPECT_EQ(cache.AddInvalidationCallback(context, generation, [] {}),
                    0u);
        },
        ContextVk::InvalidationPhase::kWindow);
  }
  cache.Invalidate(context, generation);
  EXPECT_TRUE(retired.expired());
  EXPECT_TRUE(resources_retired);
  EXPECT_EQ(creations, 1);
  EXPECT_NE(cache.GetGPUContext(), nullptr);
  EXPECT_EQ(creations, 2);
}

TEST(ContextVkTest, CallbackCanUnregisterAnotherOwner) {
  ContextVk cache(MakeContext);
  auto context = cache.GetGPUContext();
  const auto generation = cache.Generation();
  bool removed_called = false;
  bool remaining_called = false;
  auto id = cache.AddInvalidationCallback(context.get(), generation,
                                          [&] { removed_called = true; });
  cache.AddInvalidationCallback(context.get(), generation,
                                [&] { remaining_called = true; });
  uint64_t self = 0, other_window = 0;
  self = cache.AddInvalidationCallback(
      context.get(), generation,
      [&] {
        cache.RemoveInvalidationCallback(self);
        cache.RemoveInvalidationCallback(other_window);
        cache.RemoveInvalidationCallback(id);
      },
      ContextVk::InvalidationPhase::kWindow);
  other_window = cache.AddInvalidationCallback(
      context.get(), generation, [] { ADD_FAILURE() << "Window was removed"; },
      ContextVk::InvalidationPhase::kWindow);
  cache.Invalidate(context.get(), generation);
  EXPECT_FALSE(removed_called);
  EXPECT_TRUE(remaining_called);
}

}  // namespace
}  // namespace animax
}  // namespace lynx
