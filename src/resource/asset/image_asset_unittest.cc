// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
#include "src/resource/asset/image_asset.h"

#include <GL/osmesa.h>

#include <optional>
#include <vector>

#include "gtest/gtest.h"
#include "include/resource/bitmap.h"
#include "src/render/canvas.h"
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
  auto image = image_asset.GetImage(nullptr);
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

TEST(ImageAssetTest, DeviceLossReleasesImageAndRetainsEncodedSource) {
  auto model = kImageAssetModel;
  model.file_name = "data:image/png;base64,AAAA";
  auto asset = std::make_shared<ImageAsset>(model);
  UploadedImages uploads;
  asset->SetBitmap(Bitmap::MakeRGBA(
      0, 0, nullptr, [](auto) {}, nullptr));
  ASSERT_NE(uploads.GetImage(asset, nullptr), nullptr);
  ASSERT_TRUE(uploads.HasRenderImage(asset));
  EXPECT_TRUE(asset->IsLoaded());
  EXPECT_TRUE(asset->IsBase64());

  uploads.Invalidate();

  EXPECT_FALSE(uploads.HasRenderImage(asset));
  EXPECT_FALSE(asset->IsLoaded());
  EXPECT_TRUE(uploads.RequiresReload(asset));
  // Releasing twice keeps asking for the reload.
  uploads.Invalidate();
  EXPECT_TRUE(uploads.RequiresReload(asset));
  EXPECT_EQ(asset->Model().file_name, model.file_name);
  auto replacement = std::make_shared<ImageAsset>(asset->Model());
  EXPECT_FALSE(replacement->IsLoaded());
  EXPECT_FALSE(uploads.RequiresReload(replacement));
  EXPECT_TRUE(replacement->IsBase64());
}

TEST(ImageAssetTest, RetirementKeepsBitmapPendingUpload) {
  UploadedImages uploads;
  auto asset = std::make_shared<ImageAsset>(kImageAssetModel);
  asset->SetBitmap(Bitmap::MakeRGBA(
      0, 0, nullptr, [](auto) {}, nullptr));
  uploads.Invalidate();
  EXPECT_TRUE(asset->IsLoaded());
  EXPECT_TRUE(asset->HasBitmap());
  EXPECT_FALSE(uploads.HasRenderImage(asset));
  EXPECT_FALSE(uploads.RequiresReload(asset));
}

TEST(ImageAssetTest, FreshListRequestsReloadAfterLastUploadIsInvalidated) {
  UploadedImages first, second;
  auto asset = std::make_shared<ImageAsset>(kImageAssetModel);
  static constexpr uint8_t pixel[] = {0, 0, 0, 255};
  asset->SetBitmap(Bitmap::MakeRGBA(1, 1, pixel, nullptr, nullptr));
  asset->SetReloadRequest(
      {.type = ResourceRequestType::kLoadBitmap,
       .uri_info = {.scheme = UriInfo::Scheme::kHttp,
                    .content_type = UriInfo::ContentType::kImage,
                    .uri = "https://example.com/replacement.png"},
       .width = 1,
       .height = 1,
       .image_size_mode = ImageSizeMode::kExact});
  ASSERT_NE(first.GetImage(asset, nullptr), nullptr);
  first.Invalidate();

  EXPECT_FALSE(asset->IsLoaded());
  EXPECT_TRUE(second.RequiresReload(asset));
  EXPECT_EQ(second.GetImage(asset, nullptr), nullptr);
  EXPECT_EQ(second.Size(), 0u);

  ImageAsset staging{asset->Model()};
  staging.SetBitmap(Bitmap::MakeRGBA(1, 1, pixel, nullptr, nullptr));
  ASSERT_TRUE(asset->AcceptReloadedBitmap(asset->ModelRevision(), staging));
  EXPECT_FALSE(staging.HasBitmap());
  EXPECT_FALSE(second.RequiresReload(asset));
  ASSERT_NE(second.GetImage(asset, nullptr), nullptr);
  EXPECT_TRUE(second.HasRenderImage(asset));
  second.Invalidate();
  EXPECT_TRUE(second.RequiresReload(asset));
  EXPECT_EQ(asset->ReloadRequest().uri_info.uri,
            "https://example.com/replacement.png");
  EXPECT_EQ(asset->ReloadRequest().image_size_mode, ImageSizeMode::kExact);
}

TEST(ImageAssetTest, RecreatedListDoesNotReusePreviousListImage) {
  std::optional<UploadedImages> uploads(std::in_place);
  auto asset = std::make_shared<ImageAsset>(kImageAssetModel);
  static constexpr uint8_t pixel[] = {0, 0, 0, 255};
  asset->SetBitmap(Bitmap::MakeRGBA(1, 1, pixel, nullptr, nullptr));
  std::weak_ptr<Image> old_image = uploads->GetImage(asset, nullptr);
  ASSERT_FALSE(old_image.expired());

  uploads.reset();
  EXPECT_TRUE(old_image.expired());
  EXPECT_FALSE(asset->IsLoaded());

  uploads.emplace();
  EXPECT_EQ(uploads->GetImage(asset, nullptr), nullptr);
  EXPECT_TRUE(uploads->RequiresReload(asset));
  EXPECT_EQ(uploads->Size(), 0u);
}

TEST(ImageAssetTest, ModelUpdateLeavesCurrentDrawAlive) {
  UploadedImages uploads;
  auto asset = std::make_shared<ImageAsset>(kImageAssetModel);
  static constexpr uint8_t pixel[] = {0, 0, 0, 255};
  asset->SetBitmap(Bitmap::MakeRGBA(1, 1, pixel, nullptr, nullptr));
  auto drawing = uploads.GetImage(asset, nullptr);
  ASSERT_NE(drawing, nullptr);
  std::weak_ptr<Image> old_image = drawing;
  const auto revision = asset->ModelRevision();

  asset->ResetModel(kImageAssetModelPolyfill);
  EXPECT_EQ(uploads.Size(), 1u);
  EXPECT_FALSE(uploads.HasRenderImage(asset));
  EXPECT_FALSE(uploads.RequiresReload(asset));
  EXPECT_FALSE(asset->IsLoaded());

  ImageAsset late_result{kImageAssetModel};
  late_result.SetBitmap(Bitmap::MakeRGBA(1, 1, pixel, nullptr, nullptr));
  EXPECT_FALSE(asset->AcceptReloadedBitmap(revision, late_result));
  EXPECT_TRUE(late_result.HasBitmap());
  EXPECT_FALSE(asset->HasBitmap());
  EXPECT_EQ(uploads.GetImage(asset, nullptr), nullptr);
  EXPECT_EQ(uploads.Size(), 0u);
  EXPECT_FALSE(old_image.expired());
  drawing.reset();
  EXPECT_TRUE(old_image.expired());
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
  auto replacement = upload(second);
  ASSERT_NE(replacement, nullptr);
  first.Invalidate();
  EXPECT_EQ(second.GetImage(asset, nullptr), replacement);
  EXPECT_FALSE(second.RequiresReload(asset));
  second.Invalidate();
  EXPECT_TRUE(second.RequiresReload(asset));
}

TEST(ImageAssetTest, SharedAssetHoldsATexturePerUploadList) {
  // Players on different GPU threads share the assets of a composition.
  UploadedImages first, second;
  auto asset = std::make_shared<ImageAsset>(kImageAssetModel);
  static constexpr uint8_t pixel[] = {0, 0, 0, 255};
  asset->SetBitmap(Bitmap::MakeRGBA(1, 1, pixel, nullptr, nullptr));
  auto first_image = first.GetImage(asset, nullptr);
  ASSERT_NE(first_image, nullptr);

  // The first upload consumed the bitmap. The other list waits for a reload
  // and never draws or releases the texture of the first one.
  EXPECT_EQ(second.GetImage(asset, nullptr), nullptr);
  EXPECT_TRUE(second.RequiresReload(asset));
  EXPECT_FALSE(first.RequiresReload(asset));
  // The pixels are loaded, just not for this list.
  EXPECT_TRUE(asset->IsLoaded());
  EXPECT_EQ(first.GetImage(asset, nullptr), first_image);

  asset->SetBitmap(Bitmap::MakeRGBA(1, 1, pixel, nullptr, nullptr));
  auto second_image = second.GetImage(asset, nullptr);
  ASSERT_NE(second_image, nullptr);
  EXPECT_NE(second_image, first_image);
  EXPECT_FALSE(second.RequiresReload(asset));

  // Drawing through either list keeps returning its own texture.
  EXPECT_EQ(first.GetImage(asset, nullptr), first_image);
  EXPECT_EQ(second.GetImage(asset, nullptr), second_image);
}

TEST(ImageAssetTest, AssetStillLoadingDoesNotRequestReload) {
  UploadedImages uploads;
  auto asset = std::make_shared<ImageAsset>(kImageAssetModel);

  // No list holds an image yet: the first load is still in flight.
  EXPECT_EQ(uploads.GetImage(asset, nullptr), nullptr);
  EXPECT_FALSE(uploads.RequiresReload(asset));
}

TEST(ImageAssetTest, InvalidatingOneListKeepsTheTextureOfOtherLists) {
  UploadedImages first, second;
  auto asset = std::make_shared<ImageAsset>(kImageAssetModel);
  static constexpr uint8_t pixel[] = {0, 0, 0, 255};
  asset->SetBitmap(Bitmap::MakeRGBA(1, 1, pixel, nullptr, nullptr));
  ASSERT_NE(first.GetImage(asset, nullptr), nullptr);
  asset->SetBitmap(Bitmap::MakeRGBA(1, 1, pixel, nullptr, nullptr));
  auto second_image = second.GetImage(asset, nullptr);
  ASSERT_NE(second_image, nullptr);

  first.Invalidate();

  EXPECT_FALSE(first.HasRenderImage(asset));
  EXPECT_TRUE(first.RequiresReload(asset));
  EXPECT_EQ(second.GetImage(asset, nullptr), second_image);
  EXPECT_FALSE(second.RequiresReload(asset));
}

TEST(ImageAssetTest, TrackedCanvasDoesNotDrawImageOfUntrackedCanvas) {
  UploadedImages uploads;
  auto asset = std::make_shared<ImageAsset>(kImageAssetModel);
  static constexpr uint8_t pixel[] = {0, 0, 0, 255};
  asset->SetBitmap(Bitmap::MakeRGBA(1, 1, pixel, nullptr, nullptr));
  auto untracked_image = asset->GetImage(nullptr);
  ASSERT_NE(untracked_image, nullptr);
  ASSERT_FALSE(asset->HasBitmap());

  // Nothing would retire that texture for this device, so it is not drawn.
  EXPECT_EQ(uploads.GetImage(asset, nullptr), nullptr);
  EXPECT_TRUE(uploads.RequiresReload(asset));
  EXPECT_EQ(asset->GetImage(nullptr), untracked_image);
}

TEST(ImageAssetTest, TrackedCanvasUploadsUntrackedImageAfterReload) {
  UploadedImages uploads;
  auto asset = std::make_shared<ImageAsset>(kImageAssetModel);
  static constexpr uint8_t pixel[] = {0, 0, 0, 255};
  asset->SetBitmap(Bitmap::MakeRGBA(1, 1, pixel, nullptr, nullptr));
  ASSERT_NE(asset->GetImage(nullptr), nullptr);

  // A reload supplies new pixels for the tracked canvas.
  asset->SetBitmap(Bitmap::MakeRGBA(1, 1, pixel, nullptr, nullptr));
  ASSERT_NE(uploads.GetImage(asset, nullptr), nullptr);

  uploads.Invalidate();
  EXPECT_FALSE(uploads.HasRenderImage(asset));
  EXPECT_TRUE(uploads.RequiresReload(asset));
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
  EXPECT_TRUE(device.RequiresReload(retained));
}

TEST(ImageAssetTest, SweepDropsStaleRevisions) {
  UploadedImages device;
  // Keep every asset alive so the sweep can only remove stale revisions.
  std::vector<std::shared_ptr<ImageAsset>> assets;
  auto upload = [&] {
    static constexpr uint8_t pixel[] = {255, 0, 0, 255};
    auto asset = std::make_shared<ImageAsset>(kImageAssetModel);
    asset->SetBitmap(Bitmap::MakeRGBA(1, 1, pixel, nullptr, nullptr));
    EXPECT_NE(device.GetImage(asset, nullptr), nullptr);
    assets.push_back(asset);
    return asset;
  };
  // Its model is replaced: the entry stays, but there is no texture to retire.
  auto replaced = upload();
  replaced->ResetModel(kImageAssetModelPolyfill);
  for (int i = 0; i < 128; ++i) {
    upload();
  }

  // The next sweep removes the stale entry.
  EXPECT_EQ(device.Size(), 128u);
}

TEST(ImageAssetTest, ModelUpdateInvalidatesResolvedRecoverySource) {
  ImageAsset asset{kImageAssetModel};
  asset.SetReloadRequest(
      {.type = ResourceRequestType::kLoadBitmap,
       .uri_info = {.scheme = UriInfo::Scheme::kHttp,
                    .content_type = UriInfo::ContentType::kImage,
                    .uri = "https://example.com/original.png"}});
  asset.ResetModel(kImageAssetModelPolyfill);
  EXPECT_FALSE(asset.ReloadRequest().uri_info.Valid());
  EXPECT_EQ(asset.Model().file_name, "%s");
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

TEST(ImageAssetTest, RepeatedUploadsOfSameAssetDoNotGrowTheList) {
  UploadedImages uploads;
  auto asset = std::make_shared<ImageAsset>(kImageAssetModel);
  static constexpr uint8_t pixel[] = {0, 0, 0, 255};
  for (int i = 0; i < 100; ++i) {
    // Without Invalidate(): the model is replaced, then the same asset
    // uploads again.
    asset->ResetModel(kImageAssetModel);
    asset->SetBitmap(Bitmap::MakeRGBA(1, 1, pixel, nullptr, nullptr));
    ASSERT_NE(uploads.GetImage(asset, nullptr), nullptr);
  }

  // The entry of the earlier upload is replaced instead of accumulating.
  EXPECT_LT(uploads.Size(), 32u);
  uploads.Invalidate();
  EXPECT_FALSE(uploads.HasRenderImage(asset));
  EXPECT_TRUE(uploads.RequiresReload(asset));
}

TEST(ImageAssetTest, CanvasExposesItsUploadList) {
  UploadedImages uploads;
  Canvas tracked(nullptr, 100, 100, nullptr, nullptr, &uploads);
  EXPECT_EQ(tracked.GetUploadedImages(), &uploads);

  Canvas untracked(nullptr, 100, 100, nullptr);
  EXPECT_EQ(untracked.GetUploadedImages(), nullptr);
}
