// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/resource/resource_loader/harmony/unzip_directory.h"

#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <fstream>

#include "gtest/gtest.h"
#include "src/base/util/expired_cache.h"

namespace lynx {
namespace animax {
namespace harmony {
namespace {
TEST(HarmonyUnzipDirectoryTest,
     UnusableSdkDirectoryKeepsHostPackageOutsideSweep) {
  char temp[] = "/tmp/animax-unzip-XXXXXX";
  ASSERT_NE(mkdtemp(temp), nullptr);
  const std::filesystem::path app(temp);
  struct Cleanup {
    std::filesystem::path path;
    ~Cleanup() {
      std::error_code ignored;
      std::filesystem::remove_all(path, ignored);
    }
  } cleanup{app};
  auto host = app / "host", cache = app / "animax", legacy = host / "package";
  ASSERT_TRUE(std::filesystem::create_directory(host));
  auto input = host / "original.zip";
  std::ofstream(input) << "host";
  std::ofstream(cache) << "occupied";
  EXPECT_FALSE(UseSdkUnzipDirectory(cache, legacy));
  ASSERT_TRUE(std::filesystem::remove(cache));
  ASSERT_EQ(symlink(host.c_str(), cache.c_str()), 0);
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
    expired_cache::Sweep(app.string(), future, future, [] { return true; }, {});
  };
  sweep();
  EXPECT_TRUE(std::filesystem::exists(input));
  EXPECT_TRUE(std::filesystem::exists(media));
  EXPECT_FALSE(std::filesystem::exists(host / ".sdk-trash-v1"));
  ASSERT_TRUE(std::filesystem::remove(cache));
  EXPECT_FALSE(UseSdkUnzipDirectory(cache, legacy));
  EXPECT_TRUE(UseSdkUnzipDirectory(cache, host / "new-version"));
  sweep();
  EXPECT_TRUE(std::filesystem::exists(input));
  EXPECT_TRUE(std::filesystem::exists(media));
}
}  // namespace
}  // namespace harmony
}  // namespace animax
}  // namespace lynx
