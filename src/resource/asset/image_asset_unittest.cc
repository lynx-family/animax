// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#include "src/resource/asset/image_asset.h"

#include <GL/osmesa.h>

#include "gtest/gtest.h"
#include "include/resource/bitmap.h"
#include "src/resource/asset/image_asset_model.h"

using namespace lynx::animax;

namespace {

const auto kImageAssetModel = ImageAssetModel{.width = 132,
                                              .height = 745,
                                              .id = "image_0",
                                              .dir_name = "images/",
                                              .file_name = "img_0.png"};

const auto kImageAssetModelPolyfill = ImageAssetModel{
    .width = 132,
    .height = 745,
    .id = "image_0",
    .dir_name = "images/",
    .file_name = "%s"  // Using src-polyfill
};

bool ExpectImageAssetModelEqual(const ImageAssetModel& lhs,
                                const ImageAssetModel& rhs) {
  return lhs.width == rhs.width && lhs.height == rhs.height &&
         lhs.id == rhs.id && lhs.dir_name == rhs.dir_name &&
         lhs.file_name == rhs.file_name;
}

}  // namespace

TEST(ImageAssetTest, DefaultConstructor) {
  ImageAsset image_asset{kImageAssetModel};
  EXPECT_FALSE(image_asset.IsLoaded());
  EXPECT_FALSE(image_asset.IsBase64());
  EXPECT_TRUE(
      ExpectImageAssetModelEqual(kImageAssetModel, image_asset.Model()));
}

TEST(ImageAssetTest, ConstructedFromAssetModel) {
  ImageAsset image_asset{kImageAssetModel};
  EXPECT_FALSE(image_asset.IsLoaded());
  auto bitmap = Bitmap::MakeRGBA(
      0, 0, nullptr, [](auto) {}, nullptr);
  image_asset.SetBitmap(std::move(bitmap));
  image_asset.SetReloadRequest(
      {.type = ResourceRequestType::kLoadBitmap,
       .uri_info = {.scheme = UriInfo::Scheme::kHttp,
                    .content_type = UriInfo::ContentType::kImage,
                    .uri = "https://example.com/img_0.png"}});
  EXPECT_TRUE(image_asset.IsLoaded());
  auto* image = image_asset.GetImage(nullptr);
  EXPECT_NE(nullptr, image);
  EXPECT_TRUE(image_asset.Model().file_name.empty());
  EXPECT_FALSE(image_asset.ReloadRequest().uri_info.Valid());
}

TEST(ImageAssetTest, PolyfillHandling) {
  ImageAsset image_asset{kImageAssetModelPolyfill};
  EXPECT_TRUE(image_asset.IsPolyfill());
  EXPECT_EQ("%s", image_asset.Model().file_name);
}

TEST(ImageAssetTest, ResetModel) {
  ImageAsset image_asset{kImageAssetModel};
  auto bitmap = Bitmap::MakeRGBA(
      0, 0, nullptr, [](auto) {}, nullptr);
  image_asset.SetBitmap(std::move(bitmap));
  EXPECT_TRUE(image_asset.IsLoaded());
  image_asset.ResetModel(kImageAssetModelPolyfill);
  EXPECT_FALSE(image_asset.IsLoaded());
  EXPECT_TRUE(image_asset.IsPolyfill());
}

TEST(ImageAssetTest, ReplacingBitmapClearsPreviousRecoverySource) {
  ImageAsset asset{kImageAssetModel};
  auto make_bitmap = [] {
    static constexpr uint32_t pixel = 0;
    return Bitmap::MakeRGBA(1, 1, &pixel, nullptr, nullptr);
  };
  asset.SetBitmap(make_bitmap());
  asset.SetReloadRequest(
      {.type = ResourceRequestType::kLoadBitmap,
       .uri_info = {.scheme = UriInfo::Scheme::kHttp,
                    .content_type = UriInfo::ContentType::kImage,
                    .uri = "https://example.com/original.png"},
       .width = 1,
       .height = 1,
       .image_size_mode = ImageSizeMode::kExact});
  ASSERT_TRUE(asset.ReloadRequest().uri_info.Valid());

  asset.SetBitmap(make_bitmap());

  EXPECT_TRUE(asset.HasBitmap());
  EXPECT_FALSE(asset.ReloadRequest().uri_info.Valid());
}
