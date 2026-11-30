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
  image_asset.SetReloadUri(UriInfo{.scheme = UriInfo::Scheme::kHttp,
                                   .content_type = UriInfo::ContentType::kImage,
                                   .uri = "https://example.com/img_0.png"});
  auto bitmap = Bitmap::MakeRGBA(
      0, 0, nullptr, [](auto) {}, nullptr);
  image_asset.SetBitmap(std::move(bitmap));
  EXPECT_TRUE(image_asset.IsLoaded());
  auto* image = image_asset.GetImage(nullptr);
  EXPECT_NE(nullptr, image);
  EXPECT_TRUE(image_asset.Model().file_name.empty());
  EXPECT_FALSE(image_asset.ReloadUri().Valid());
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

TEST(ImageAssetTest, DeviceLossReleasesImageAndRetainsEncodedSource) {
  auto model = kImageAssetModel;
  model.file_name = "data:image/png;base64,AAAA";
  auto asset = std::make_shared<ImageAsset>(model);
  UploadedImages uploads;
  asset->SetBitmap(Bitmap::MakeRGBA(
      0, 0, nullptr, [](auto) {}, nullptr));
  ASSERT_NE(uploads.GetImage(asset, nullptr), nullptr);
  ASSERT_TRUE(asset->HasRenderImage());
  EXPECT_TRUE(asset->IsBase64());

  uploads.Invalidate();

  EXPECT_FALSE(asset->HasRenderImage());
  EXPECT_FALSE(asset->IsLoaded());
  EXPECT_TRUE(asset->RequiresReload());
  asset->ResetRenderEnvironment();
  EXPECT_TRUE(asset->RequiresReload());
  EXPECT_EQ(asset->Model().file_name, model.file_name);
  ImageAsset replacement{asset->Model()};
  EXPECT_FALSE(replacement.IsLoaded());
  EXPECT_FALSE(replacement.RequiresReload());
  EXPECT_TRUE(replacement.IsBase64());
}

TEST(ImageAssetTest, EnvironmentResetPreservesBitmapPendingUpload) {
  ImageAsset asset{kImageAssetModel};
  asset.SetBitmap(Bitmap::MakeRGBA(
      0, 0, nullptr, [](auto) {}, nullptr));
  asset.ResetRenderEnvironment();
  EXPECT_TRUE(asset.IsLoaded());
  EXPECT_FALSE(asset.HasRenderImage());
  EXPECT_FALSE(asset.RequiresReload());
}

TEST(ImageAssetTest, LossDoesNotReleaseNewSourceUploadedOnAnotherDevice) {
  UploadedImages first, second;
  auto asset = std::make_shared<ImageAsset>(kImageAssetModel);
  auto upload = [&](UploadedImages& images) {
    static constexpr uint8_t pixel[] = {0, 0, 0, 255};
    asset->SetBitmap(Bitmap::MakeRGBA(1, 1, pixel, nullptr, nullptr));
    return images.GetImage(asset, nullptr);
  };
  ASSERT_NE(upload(first), nullptr);
  asset->ResetModel(kImageAssetModelPolyfill);
  auto* replacement = upload(second);
  ASSERT_NE(replacement, nullptr);
  first.Invalidate();
  EXPECT_EQ(asset->GetImage(nullptr), replacement);
  EXPECT_FALSE(asset->RequiresReload());
  second.Invalidate();
  EXPECT_TRUE(asset->RequiresReload());
}

TEST(ImageAssetTest, RetiringManyImagesDoesNotKeepUnusedAssetsAlive) {
  UploadedImages device;
  auto upload = [&] {
    static constexpr uint8_t pixel[] = {255, 0, 0, 255};
    auto asset = std::make_shared<ImageAsset>(kImageAssetModel);
    asset->SetBitmap(Bitmap::MakeRGBA(1, 1, pixel, nullptr, nullptr));
    EXPECT_NE(device.GetImage(asset, nullptr), nullptr);
    return asset;
  };
  auto retained = upload();
  for (int i = 0; i < 128; ++i) {
    std::weak_ptr<ImageAsset> retired = upload();
    EXPECT_TRUE(retired.expired());
  }
  device.Invalidate();
  EXPECT_TRUE(retained->RequiresReload());
}

TEST(ImageAssetTest, ModelUpdateInvalidatesResolvedRecoverySource) {
  ImageAsset asset{kImageAssetModel};
  asset.SetReloadUri(UriInfo{.scheme = UriInfo::Scheme::kHttp,
                             .content_type = UriInfo::ContentType::kImage,
                             .uri = "https://example.com/original.png"});
  const auto revision = asset.ModelRevision();
  asset.ResetModel(kImageAssetModelPolyfill);
  EXPECT_GT(asset.ModelRevision(), revision);
  EXPECT_FALSE(asset.ReloadUri().Valid());
  EXPECT_FALSE(asset.RequiresReload());
  EXPECT_EQ(asset.Model().file_name, "%s");
}

TEST(ImageAssetTest, ReloadTransfersBitmapWithoutReplacingAssetOrSource) {
  auto original = std::make_shared<ImageAsset>(kImageAssetModel);
  UploadedImages uploads;
  original->SetBitmap(Bitmap::MakeRGBA(
      0, 0, nullptr, [](auto) {}, nullptr));
  ASSERT_NE(uploads.GetImage(original, nullptr), nullptr);
  uploads.Invalidate();
  ASSERT_TRUE(original->RequiresReload());
  ImageAsset staging{kImageAssetModel};
  staging.SetBitmap(Bitmap::MakeRGBA(
      0, 0, nullptr, [](auto) {}, nullptr));
  original->AcceptReloadedBitmap(staging);
  EXPECT_TRUE(original->HasBitmap());
  EXPECT_FALSE(staging.HasBitmap());
  EXPECT_FALSE(original->RequiresReload());
  EXPECT_TRUE(ExpectImageAssetModelEqual(kImageAssetModel, original->Model()));
  EXPECT_NE(uploads.GetImage(original, nullptr), nullptr);
  uploads.Invalidate();
  EXPECT_TRUE(original->RequiresReload());
}
