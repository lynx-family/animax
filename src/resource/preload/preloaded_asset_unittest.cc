// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/resource/preload/preloaded_asset.h"

#include "gtest/gtest.h"
#include "include/resource/bitmap.h"
#include "include/resource/raw_data.h"
#include "src/base/thread/task_runner.h"
#include "src/resource/asset/audio_asset.h"
#include "src/resource/asset/video_asset.h"
#include "src/resource/loader/lambda_loader.h"
#include "src/testing/font_test_data.h"
#include "testing/gtest_expectation.h"

namespace lynx {
namespace animax {

// Builds preloaded assets from prepared data without a resource loader, and
// reads what they hold.
class PreloadTest : public ::testing::Test {
 protected:
  static std::shared_ptr<PreloadedAsset> MakeImage(
      std::unique_ptr<Bitmap> bitmap, ResourceRequest request, int64_t bytes) {
    auto asset = MakeAsset(ResourceType::kImage, bytes);
    asset->bitmap_ = std::move(bitmap);
    asset->image_request_ = std::move(request);
    return asset;
  }

  static bool HoldsData(const PreloadedAsset& asset) {
    return asset.bitmap_ || asset.font_data_ || asset.audio_ || asset.video_;
  }
  static const ResourceRequest& ImageRequestOf(const PreloadedAsset& asset) {
    return asset.image_request_;
  }
  static const std::string& FontUriOf(const PreloadedAsset& asset) {
    return asset.font_uri_;
  }

 private:
  static std::shared_ptr<PreloadedAsset> MakeAsset(ResourceType type,
                                                   int64_t bytes) {
    return std::shared_ptr<PreloadedAsset>(new PreloadedAsset(type, bytes));
  }
};

namespace {

constexpr uint32_t kPixel = 0;

struct LoadResult {
  std::shared_ptr<PreloadedAsset> asset;
  PreloadError error;
};

LoadResult LoadWith(ResourceType type, std::string uri, uint32_t width,
                    uint32_t height, ResourceLoaderPtr loader) {
  auto done = GTestExpectation::Make();
  auto result = std::make_shared<LoadResult>();
  PreloadedAsset::Load(
      type, std::move(uri), width, height, std::move(loader),
      [result, done](std::shared_ptr<PreloadedAsset> asset,
                     PreloadError error) {
        EXPECT_TRUE(GetAnimaXResourceThread()->RunsTasksOnCurrentThread());
        *result = {std::move(asset), std::move(error)};
        done->Fulfill();
      });
  if (done->Wait()) {
    ADD_FAILURE() << "Loading did not complete";
    return {};
  }
  return std::move(*result);
}

ResourceLoaderPtr Serve(ResourcePayload payload,
                        ResourceRequest* seen = nullptr) {
  return MakeLambdaLoader<ResourceRequest, ResourceResponse>(
      [payload = std::make_shared<ResourcePayload>(std::move(payload)), seen](
          ResourceRequest request, auto callback) {
        if (seen) *seen = request;
        callback({.payload = std::move(*payload)}, {});
      });
}

ResourcePayload OnePixel() {
  return MakeBitmapResourcePayload(
      Bitmap::MakeRGBA(1, 1, &kPixel, nullptr, nullptr));
}

}  // namespace

TEST_F(PreloadTest, LoadedImageKeepsItsRequestAndMemory) {
  ResourceRequest seen;
  auto exact = LoadWith(ResourceType::kImage, "https://example.com/a.png", 1, 1,
                        Serve(OnePixel(), &seen));
  ASSERT_TRUE(exact.error.IsSuccess()) << exact.error.message;
  ASSERT_NE(nullptr, exact.asset);
  EXPECT_EQ(ResourceRequestType::kLoadBitmap, seen.type);
  EXPECT_EQ(UriInfo::Scheme::kHttp, seen.uri_info.scheme);
  EXPECT_EQ(UriInfo::ContentType::kImage, seen.uri_info.content_type);
  EXPECT_EQ(ImageSizeMode::kExact, seen.image_size_mode);
  EXPECT_EQ(ResourceType::kImage, exact.asset->Type());
  EXPECT_EQ(PreloadState::kAvailable, exact.asset->State());
  EXPECT_EQ(static_cast<int64_t>(sizeof(Bitmap) + sizeof(kPixel)),
            exact.asset->MemoryUsage());
  EXPECT_EQ("https://example.com/a.png",
            ImageRequestOf(*exact.asset).uri_info.uri);
  EXPECT_TRUE(HoldsData(*exact.asset));

  auto original = LoadWith(ResourceType::kImage, "https://example.com/a.png", 0,
                           0, Serve(OnePixel(), &seen));
  ASSERT_TRUE(original.error.IsSuccess()) << original.error.message;
  EXPECT_EQ(ImageSizeMode::kOriginal, seen.image_size_mode);
}

TEST_F(PreloadTest, LoadedFontKeepsItsUri) {
  auto data = MakeTestFontData();
  const auto length = data->Length();
  ResourceRequest seen;
  auto font =
      LoadWith(ResourceType::kFont, "https://example.com/a.ttf", 0, 0,
               Serve(MakeRawDataResourcePayload(std::move(data)), &seen));
  ASSERT_TRUE(font.error.IsSuccess()) << font.error.message;
  EXPECT_EQ(ResourceRequestType::kLoadRawData, seen.type);
  EXPECT_EQ(UriInfo::ContentType::kFont, seen.uri_info.content_type);
  EXPECT_EQ("https://example.com/a.ttf", FontUriOf(*font.asset));
  EXPECT_EQ(static_cast<int64_t>(sizeof(RawData) + length),
            font.asset->MemoryUsage());
}

TEST_F(PreloadTest, LoadFailuresMapToTheCodesJSSees) {
  auto failing = MakeLambdaLoader<ResourceRequest, ResourceResponse>(
      [](ResourceRequest, auto callback) {
        callback({}, {.code = kUserDefined, .message = "offline"});
      });
  auto load = LoadWith(ResourceType::kImage, "https://example.com/a.png", 0, 0,
                       failing);
  EXPECT_EQ(nullptr, load.asset);
  EXPECT_EQ("LoadFailed", load.error.code);
  EXPECT_EQ("offline", load.error.message);

  static constexpr uint8_t kInvalid[] = {1, 2, 3};
  auto prepare =
      LoadWith(ResourceType::kFont, "https://example.com/a.ttf", 0, 0,
               Serve(MakeRawDataResourcePayload(RawData::MakeRawData(
                   kInvalid, sizeof(kInvalid), nullptr, nullptr))));
  EXPECT_EQ(nullptr, prepare.asset);
  EXPECT_EQ("PreparationFailed", prepare.error.code);

  auto unsupported = MakeLambdaLoader<ResourceRequest, ResourceResponse>(
      [](ResourceRequest, auto callback) {
        callback({}, {.code = kNoSuchLoader, .message = "no loader"});
      });
  auto missing = LoadWith(ResourceType::kAudio, "https://example.com/a.mp3", 0,
                          0, unsupported);
  EXPECT_EQ(nullptr, missing.asset);
  EXPECT_EQ("UnsupportedCapability", missing.error.code);
}

TEST_F(PreloadTest, DisposeReleasesTheData) {
  auto asset =
      MakeImage(Bitmap::MakeRGBA(1, 1, &kPixel, nullptr, nullptr), {}, 8);
  asset->Dispose();
  EXPECT_EQ(PreloadState::kDisposed, asset->State());
  EXPECT_EQ(0, asset->MemoryUsage());
  EXPECT_FALSE(HoldsData(*asset));
  asset->Dispose();
  EXPECT_EQ(PreloadState::kDisposed, asset->State());
}

TEST_F(PreloadTest, AbandonedIsNeitherSuccessNorAFailureCode) {
  auto abandoned = PreloadError::Abandoned();
  EXPECT_TRUE(abandoned.IsAbandoned());
  EXPECT_FALSE(abandoned.IsSuccess());
  EXPECT_FALSE(PreloadError{}.IsAbandoned());
  EXPECT_FALSE((PreloadError{"Destroyed", "gone"}).IsAbandoned());
}

}  // namespace animax
}  // namespace lynx
