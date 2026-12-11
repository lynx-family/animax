// Copyright 2025 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#include "src/layer/textra/font_asset_manager_textra.h"

#include "gtest/gtest.h"
#include "skity/text/font.hpp"
#include "skity/text/typeface.hpp"
#include "src/base/thread/thread_assert.h"
#include "src/layer/textra/textra_include.h"
#include "src/render/font.h"
#include "src/testing/font_test_data.h"
#include "src/testing/textra_capi_test_utils.h"

namespace lynx {
namespace animax {

namespace {
const auto kFontAssetModel = FontAssetModel{.family = "Heiti SC",
                                            .name = "STHeitiSC-Light",
                                            .style = "Light",
                                            .ascent = 73.5989987850189};
}  // namespace

TEST(FontAssetManagerTest, Default) {
  ThreadAssert::Init(ThreadAssert::Type::kGPU);

  FontAssetManager font_asset_manager;
  EXPECT_EQ(nullptr, font_asset_manager.GetTextLayout());

  FontAssetMap& font_asset_map = font_asset_manager.GetFontAssetMap();
  EXPECT_EQ(0, font_asset_map.size());

  auto font_asset = std::make_shared<FontAsset>(kFontAssetModel);
  font_asset_map.insert(std::make_pair(kFontAssetModel.name, font_asset));
  EXPECT_EQ(1, font_asset_map.size());

  auto font_asset_result = font_asset_map[kFontAssetModel.name];
  EXPECT_NE(nullptr, font_asset_result);
  EXPECT_EQ(font_asset_result.get(), font_asset.get());

  auto redirected_font_name =
      font_asset_manager.RedirectNameWithSuffix(kFontAssetModel.name);
  EXPECT_EQ(redirected_font_name, kFontAssetModel.name);

  std::string name_not_exit = "abc_def";
  auto redirected_not_exist =
      font_asset_manager.RedirectNameWithSuffix(name_not_exit);
  EXPECT_EQ(redirected_not_exist, name_not_exit);
}

namespace {

std::shared_ptr<skity::Typeface> ShapeFont(
    FontAssetManagerTextra& manager, const std::vector<std::string>& families,
    textra_font_style_t font_style = {400, 5, TEXTRA_FONT_SLANT_UPRIGHT}) {
  lynx::animax::textra_capi::FontDescriptor descriptor;
  EXPECT_EQ(lynx::animax::textra_capi::CreateHandle(
                descriptor, textra_font_descriptor_create),
            TEXTRA_STATUS_OK);
  if (!descriptor) return nullptr;
  for (const auto& family : families) {
    EXPECT_EQ(textra_font_descriptor_add_family(descriptor.get(), family.data(),
                                                family.size(), true),
              TEXTRA_STATUS_OK);
  }
  EXPECT_EQ(
      textra_font_descriptor_set_font_style(descriptor.get(), &font_style),
      TEXTRA_STATUS_OK);
  lynx::animax::textra_capi::Style style;
  EXPECT_EQ(lynx::animax::textra_capi::CreateHandle(style, textra_style_create),
            TEXTRA_STATUS_OK);
  if (!style) return nullptr;
  EXPECT_EQ(textra_style_set_font_descriptor(style.get(), descriptor.get()),
            TEXTRA_STATUS_OK);
  EXPECT_EQ(textra_style_set_text_size(style.get(), 24), TEXTRA_STATUS_OK);
  auto runs = testing::ShapeAndCapture(
      static_cast<textra_text_layout_t*>(manager.GetTextLayout()), style.get());
  EXPECT_FALSE(runs.empty());
  return runs.empty() ? nullptr : runs.front().face;
}

}  // namespace

TEST(FontAssetManagerTest, Textra) {
  ThreadAssert::Init(ThreadAssert::Type::kGPU);
  FontAssetManagerTextra manager;
  auto* engine = manager.GetTextLayout();
  ASSERT_NE(engine, nullptr);
  EXPECT_EQ(engine, manager.GetTextLayout());
  EXPECT_TRUE(manager.GetFontAssetMap().empty());
  auto asset = std::make_shared<FontAsset>(kFontAssetModel);
  asset->SetRawData(MakeTestFontData());
  manager.GetFontAssetMap().emplace(kFontAssetModel.name, asset);
  auto name = manager.RedirectNameWithSuffix(kFontAssetModel.name);
  EXPECT_NE(name, kFontAssetModel.name);
  EXPECT_EQ(manager.RedirectNameWithSuffix("missing"), "missing");
  auto normal = ShapeFont(manager, {name});
  auto italic = ShapeFont(manager, {name}, {400, 6, TEXTRA_FONT_SLANT_ITALIC});
  auto oblique =
      ShapeFont(manager, {name}, {300, 4, TEXTRA_FONT_SLANT_OBLIQUE});
  ASSERT_NE(normal, nullptr);
  ASSERT_NE(italic, nullptr);
  ASSERT_NE(oblique, nullptr);
  EXPECT_TRUE(asset->IsLoaded());
  EXPECT_EQ(normal->TypefaceId(),
            asset->GetFont()->GetFont().GetTypeface()->TypefaceId());
  EXPECT_EQ(italic->TypefaceId(), normal->TypefaceId());
  EXPECT_EQ(oblique->TypefaceId(), normal->TypefaceId());
}

TEST(FontAssetManagerTest, LateRemoteFontDoesNotReuseFallbackDescriptor) {
  ThreadAssert::Init(ThreadAssert::Type::kGPU);
  auto model = kFontAssetModel;
  model.path_origin = FontPathOrigin::kScriptUrl;
  model.path = "https://example.com/font.ttf";
  auto asset = std::make_shared<FontAsset>(model);
  FontAssetManagerTextra manager;
  manager.GetFontAssetMap().emplace(model.name, asset);
  auto fallback_model = kFontAssetModel;
  fallback_model.name = "TestFallbackFont";
  auto fallback_asset = std::make_shared<FontAsset>(fallback_model);
  fallback_asset->SetRawData(MakeTestFontData(TestFontVariant::kWide));
  manager.GetFontAssetMap().emplace(fallback_model.name, fallback_asset);
  auto previous_name = manager.RedirectNameWithSuffix(model.name);
  auto fallback_name = manager.RedirectNameWithSuffix(fallback_model.name);
  auto fallback = ShapeFont(manager, {previous_name, fallback_name});
  ASSERT_NE(fallback, nullptr);
  EXPECT_FALSE(asset->IsLoaded());
  EXPECT_EQ(fallback->TypefaceId(),
            fallback_asset->GetFont()->GetFont().GetTypeface()->TypefaceId());

  asset->SetRawData(MakeTestFontData());
  auto updated_name = manager.RedirectNameWithSuffix(model.name);
  EXPECT_NE(updated_name, previous_name);
  auto loaded = ShapeFont(manager, {updated_name, fallback_name});
  ASSERT_NE(loaded, nullptr);
  EXPECT_EQ(loaded->TypefaceId(),
            asset->GetFont()->GetFont().GetTypeface()->TypefaceId());
  EXPECT_NE(fallback->TypefaceId(), loaded->TypefaceId());

  // Captured native font references remain valid after replacing asset data.
  asset->ResetModel(model);
  auto glyph = loaded->UnicharToGlyph('A');
  EXPECT_NE(glyph, 0);
  float advance = 0;
  skity::Font font(loaded, 24);
  font.GetWidths(&glyph, 1, &advance);
  EXPECT_GT(advance, 0);
}

#if defined(OS_WIN)
TEST(FontAssetManagerTest, TextraFallsBackWhenLottieFontIsUnavailable) {
  ThreadAssert::Init(ThreadAssert::Type::kGPU);
  FontAssetManagerTextra manager;
  EXPECT_NE(ShapeFont(manager, {"__missing_animax_font__"}), nullptr);
}
#endif

}  // namespace animax
}  // namespace lynx
