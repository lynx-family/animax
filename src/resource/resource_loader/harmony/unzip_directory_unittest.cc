// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/resource/resource_loader/harmony/unzip_directory.h"

#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <string>

#include "gtest/gtest.h"
#include "src/base/util/expired_cache.h"
#include "src/resource/resource_loader/unzip_util.h"
#include "src/resource/uri/uri_util.h"

namespace lynx {
namespace animax {
namespace harmony {
namespace {
class HarmonyUnzipDirectoryTest : public ::testing::Test {
 protected:
  void SetUp() override {
    char temp[] = "/tmp/animax-unzip-XXXXXX";
    ASSERT_NE(mkdtemp(temp), nullptr);
    app = temp;
  }
  void TearDown() override {
    std::error_code ignored;
    if (!app.empty()) std::filesystem::remove_all(app, ignored);
  }
  std::filesystem::path app;
};

TEST_F(HarmonyUnzipDirectoryTest, MigratedAssetOpensWithoutIntermediateFolder) {
  auto package = app / "package";
  ASSERT_TRUE(std::filesystem::create_directory(package));
  std::ofstream(package / "poster.png") << "image";
  std::ofstream(app / "video.mp4") << "video";
  auto read = [&](const std::string& relative) {
    std::ifstream input(
        ResolveZipAssetPath(package.string(), relative, app.string()));
    std::string contents;
    input >> contents;
    return contents;
  };
  EXPECT_EQ("image", read("images/../poster.png"));
  EXPECT_EQ("video", read("images/../../video.mp4"));
}

TEST_F(HarmonyUnzipDirectoryTest, DistinguishesLongOutputFromRejectedEntry) {
  // A stored, empty file named x. The local header is 30 bytes.
  std::string header(30, '\0');
  header.replace(0, 4, "PK\x03\x04");
  header[26] = 1;
  auto zip = (app / "input.zip").string();
  std::ofstream(zip, std::ios::binary) << header << "x";
  auto target = app.string();
  const auto length = (app / "x").string().size();
  EXPECT_EQ(UnzipResult::kOutputPathTooLong,
            UnzipUtil::Unzip(zip, target, nullptr, length));
  EXPECT_FALSE(std::filesystem::exists(app / "x"));
  EXPECT_EQ(UnzipResult::kFailed,
            UnzipUtil::Unzip(
                zip, target, [](std::string&) { return false; }, length));
  EXPECT_EQ(UnzipResult::kSuccess,
            UnzipUtil::Unzip(zip, target, nullptr, length + 1));
  EXPECT_TRUE(std::filesystem::exists(app / "x"));
}

TEST_F(HarmonyUnzipDirectoryTest,
       UnusableSdkDirectoryKeepsHostPackageOutsideSweep) {
  using expired_cache::Layout;
  auto host = app / "host", root = app / "animax", legacy = host / "package";
  auto cache = root / expired_cache::OwnedDirectory(Layout::kHarmonyLynx);
  auto native = root / expired_cache::OwnedDirectory(Layout::kHarmonyNative);
  ASSERT_TRUE(std::filesystem::create_directory(host));
  auto input = host / "original.zip";
  std::ofstream(input) << "host";
  std::ofstream(root) << "occupied";
  EXPECT_FALSE(UseSdkUnzipDirectory(cache, legacy));
  ASSERT_TRUE(std::filesystem::remove(root));
  ASSERT_EQ(symlink(host.c_str(), root.c_str()), 0);
  EXPECT_FALSE(UseSdkUnzipDirectory(cache, legacy));
  ASSERT_TRUE(std::filesystem::create_directory(legacy));
  auto media = legacy / "video.mp4";
  std::ofstream(media) << "video";
  // A future cutoff makes every test entry eligible by age.
  auto start = std::chrono::system_clock::now().time_since_epoch();
  int64_t future =
      std::chrono::duration_cast<std::chrono::milliseconds>(start).count() +
      8LL * 24 * 60 * 60 * 1000;
  auto sweep = [&] {
    expired_cache::Sweep(
        root.string(), future, future, [] { return true; }, {},
        Layout::kHarmonyLynx);
  };
  sweep();
  EXPECT_TRUE(std::filesystem::exists(input));
  EXPECT_TRUE(std::filesystem::exists(media));
  EXPECT_FALSE(std::filesystem::exists(host / ".sdk-trash-v1"));
  ASSERT_TRUE(std::filesystem::remove(root));
  EXPECT_FALSE(UseSdkUnzipDirectory(cache, legacy));
  ASSERT_TRUE(std::filesystem::create_directory(root));
  ASSERT_EQ(symlink(host.c_str(), cache.c_str()), 0);
  EXPECT_FALSE(UseSdkUnzipDirectory(cache, host / "new-version"));
  sweep();
  EXPECT_TRUE(std::filesystem::exists(media));
  ASSERT_TRUE(std::filesystem::remove(cache));
  ASSERT_TRUE(UseSdkUnzipDirectory(cache, host / "new-version"));
  ASSERT_TRUE(UseSdkUnzipDirectory(native, host / "other-version"));
  std::ofstream(root / "host.mp4") << "host";
  ASSERT_TRUE(std::filesystem::create_directory(cache / "animax_unzip_a"));
  ASSERT_TRUE(std::filesystem::create_directory(native / "animax_unzip_a"));
  sweep();
  EXPECT_FALSE(std::filesystem::exists(cache / "animax_unzip_a"));
  EXPECT_TRUE(std::filesystem::exists(native / "animax_unzip_a"));
  EXPECT_TRUE(std::filesystem::exists(root / "host.mp4"));
  EXPECT_TRUE(std::filesystem::exists(input));
  EXPECT_TRUE(std::filesystem::exists(media));
}
}  // namespace
}  // namespace harmony
}  // namespace animax
}  // namespace lynx
