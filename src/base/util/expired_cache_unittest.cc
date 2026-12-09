// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/base/util/expired_cache.h"

// cspell:ignore utimensat
#include <fcntl.h>
#include <ftw.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <future>
#include <memory>
#include <string>

#include "gtest/gtest.h"
#include "include/base/animax_metrics.h"

namespace lynx {
namespace animax {
namespace expired_cache {
namespace {
constexpr int64_t kDay = 86400;
constexpr int64_t kNow = 1700000000;
constexpr int64_t kOld = kNow - 8 * kDay;
class ExpiredCacheTest : public ::testing::Test {
 protected:
  void SetUp() override {
    char path[] = "/tmp/animax-expire-XXXXXX";
    ASSERT_NE(mkdtemp(path), nullptr);
    app = path;
    root = app + "/animax";
    Dir(root);
  }
  void TearDown() override {
    if (!app.empty())
      nftw(
          app.c_str(),
          [](const char* path, const struct stat*, int, struct FTW*) {
            return remove(path);
          },
          16, FTW_PHYS | FTW_DEPTH);
  }
  void Dir(const std::string& path) { ASSERT_EQ(mkdir(path.c_str(), 0700), 0); }
  void Touch(const std::string& path, time_t modified = kOld,
             time_t accessed = kOld) {
    struct timespec times[] = {{accessed, 0}, {modified, 0}};
    ASSERT_EQ(utimensat(AT_FDCWD, path.c_str(), times, 0), 0);
  }
  void File(const std::string& path, off_t bytes = 0) {
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
    ASSERT_GE(fd, 0);
    if (bytes) EXPECT_EQ(ftruncate(fd, bytes), 0);
    close(fd);
    Touch(path);
  }
  bool Exists(const std::string& path) {
    return access(path.c_str(), F_OK) == 0;
  }
  void Run(const Commit& commit = {}) {
    Sweep(
        app, kNow * 1000, kNow * 1000, [] { return true; }, commit);
  }
  std::string app, root;
};
TEST_F(ExpiredCacheTest, ConfiguredDaysApplyToLooseFilesAndWholePackages) {
  auto pkg = root + "/pkg", file = root + "/loose";
  Dir(pkg);
  File(pkg + "/video");
  File(file);
  Touch(pkg);
  Touch(pkg + "/video", kOld, kNow - 5 * kDay);
  Touch(file, kNow - 4 * kDay - 1, kOld);
  SetExpirationDays("5");
  EXPECT_FALSE(SetExpirationDays("", false));
  EXPECT_FALSE(SetExpirationDays("5d", false));
  Run();
  EXPECT_TRUE(Exists(pkg + "/video"));
  EXPECT_TRUE(Exists(file));
  EXPECT_TRUE(SetExpirationDays("4", false));
  Run();
  EXPECT_FALSE(Exists(pkg));
  EXPECT_FALSE(Exists(file));
  for (auto invalid : {"", "0", "-1", "4.5", "5d", "999999999999999"}) {
    SetExpirationDays(invalid);
    File(file);
    Touch(file, kNow - 3 * kDay, kOld);
    Run();
    EXPECT_TRUE(Exists(file));
    Touch(file, kNow - 3 * kDay - 1, kOld);
    Run();
    EXPECT_FALSE(Exists(file));
  }
}
TEST_F(ExpiredCacheTest, RequiresBothTimesStrictlyBeforeBothCutoffs) {
  for (auto start : {kNow, kNow - 4 * kDay}) {
    auto cutoff = std::min(start, kNow - 3 * kDay);
    auto old = root + "/old",
         modified = root + "/mtime" + std::to_string(start),
         read = root + "/atime" + std::to_string(start);
    File(old);
    File(modified);
    File(read);
    Touch(old, cutoff - 1, cutoff - 1);
    Touch(modified, cutoff, kOld);
    Touch(read, kOld, cutoff);
    EXPECT_FALSE(
        Sweep(app, start * 1000, kNow * 1000, [] { return false; }, {}));
    EXPECT_TRUE(Exists(old));
    EXPECT_TRUE(Sweep(app, start * 1000, kNow * 1000, [] { return true; }, {}));
    EXPECT_FALSE(Exists(old));
    EXPECT_TRUE(Exists(read));
    EXPECT_TRUE(Exists(modified));
  }
}
TEST_F(ExpiredCacheTest,
       KeepsPackageIfAnyAssetIsRecentAndSweepsScratchIndividually) {
  auto dir = root + "/package", media = dir + "/media",
       video = media + "/video", json = dir + "/json";
  Dir(dir);
  Dir(media);
  File(video);
  File(json);
  auto scratch = root + "/.sdk-temporary-v1", stage = scratch + "/zip.dir";
  Dir(scratch);
  Dir(stage);
  File(stage + "/json");
  Touch(stage, kOld, kNow);
  File(scratch + "/new");
  Touch(scratch + "/new", kNow, kOld);
  Touch(media, kOld, kNow);
  Touch(dir, kOld, kNow);
  Touch(video, kOld, kNow);
  Run();
  EXPECT_TRUE(Exists(json));
  EXPECT_TRUE(Exists(video));
  EXPECT_FALSE(Exists(stage));
  EXPECT_TRUE(Exists(scratch + "/new"));
  Touch(video, kNow, kOld);
  Run();
  EXPECT_TRUE(Exists(json));
  Touch(video);
  Run();
  EXPECT_FALSE(Exists(dir));
}
TEST_F(ExpiredCacheTest, IOSExpiresEachPackageAndLooseFileIndependently) {
  auto sdk = app + "/com.bytedance.animax.caches";
  auto packages = sdk + "/animax_unzip_result_";
  auto fresh = packages + "/123";
  auto expired = packages + "/456";
  for (const auto& path : {sdk, packages, fresh, expired}) Dir(path);
  for (const auto& package : {fresh, expired}) {
    File(package + "/anim.json");
    File(package + "/video.mp4");
    Touch(package);
  }
  Touch(fresh + "/video.mp4", kOld, kNow);
  File(root + "/host.zip");
  File(sdk + "/old.zip");
  File(sdk + "/old.mp4");
  File(sdk + "/new.mp4");
  Touch(sdk + "/new.mp4", kNow, kOld);
  Sweep(
      app, kNow * 1000, kNow * 1000, [] { return true; }, {}, Layout::kIOS);
  EXPECT_TRUE(Exists(fresh + "/anim.json"));
  EXPECT_TRUE(Exists(fresh + "/video.mp4"));
  EXPECT_FALSE(Exists(expired));
  EXPECT_FALSE(Exists(sdk + "/old.zip"));
  EXPECT_FALSE(Exists(sdk + "/old.mp4"));
  EXPECT_TRUE(Exists(sdk + "/new.mp4"));
  EXPECT_TRUE(Exists(root + "/host.zip"));
  EXPECT_FALSE(Exists(root + "/.sdk-trash-v1"));
}

TEST_F(ExpiredCacheTest, KeepsHostFilesAndNeverFollowsLinks) {
  auto host = app + "/host", input = host + "/original.zip",
       package = root + "/zip";
  Dir(host);
  File(input);
  Dir(package);
  ASSERT_EQ(symlink(host.c_str(), (package + "/assets").c_str()), 0);
  ASSERT_EQ(symlink(host.c_str(), (root + "/.sdk-temporary-v1").c_str()), 0);
  Touch(package);
  Touch(host);
  Run();
  EXPECT_TRUE(Exists(input));
  EXPECT_TRUE(Exists(package));
  ASSERT_EQ(rename(root.c_str(), (app + "/previous").c_str()), 0);
  ASSERT_EQ(symlink(host.c_str(), root.c_str()), 0);
  Run();
  EXPECT_TRUE(Exists(input));
  EXPECT_FALSE(Exists(host + "/.sdk-trash-v1"));
}
TEST_F(ExpiredCacheTest, RechecksLocationAndFreshnessBeforeRemoving) {
  auto pkg = root + "/zip";
  Dir(pkg);
  File(pkg + "/json");
  Touch(pkg);
  Run([&](const auto& detach, bool) {
    Touch(pkg, kNow, kOld);
    detach();
  });
  EXPECT_TRUE(Exists(pkg + "/json"));
  Touch(pkg);
  Run([&](const auto& detach, bool) {
    ASSERT_EQ(rename(root.c_str(), (app + "/moved").c_str()), 0);
    Dir(root);
    detach();
  });
  EXPECT_TRUE(Exists(app + "/moved/zip/json"));
}
TEST_F(ExpiredCacheTest, KeepsWholePackageWhenNestedFileChangesDuringSweep) {
  auto pkg = root + "/package", nested = pkg + "/assets";
  auto video = nested + "/video.mp4", json = pkg + "/data.json";
  Dir(pkg);
  Dir(nested);
  File(video);
  File(json);
  Touch(nested);
  Touch(pkg);
  for (bool read : {true, false}) {
    Touch(video);
    bool accessed = false;
    Run([&](const auto& action, bool) {
      if (!accessed) {
        Touch(video, read ? kOld : kNow, read ? kNow : kOld);
        accessed = true;
      }
      action();
    });
    EXPECT_TRUE(accessed);
    EXPECT_TRUE(Exists(video));
    EXPECT_TRUE(Exists(json));
    EXPECT_EQ(rmdir((root + "/.sdk-trash-v1").c_str()), 0);
  }
  Touch(video);
  Run();
  EXPECT_FALSE(Exists(pkg));
}
TEST_F(ExpiredCacheTest, BusyFinalGuardKeepsPackageAndReleasesReservation) {
  auto pkg = root + "/package";
  Dir(pkg);
  File(pkg + "/data.json");
  Touch(pkg);
  bool tried = false;
  Run([&](const auto& action, bool try_only) {
    if (try_only) {
      tried = true;
    } else {
      action();
    }
  });
  EXPECT_TRUE(tried);
  EXPECT_TRUE(Exists(pkg + "/data.json"));
  EXPECT_EQ(rmdir((root + "/.sdk-trash-v1").c_str()), 0);
  Run();
  EXPECT_FALSE(Exists(pkg));
}
TEST_F(ExpiredCacheTest, DoesNotCleanReservationAfterTrashIsMoved) {
  auto pkg = root + "/package", trash = root + "/.sdk-trash-v1";
  auto outside = app + "/moved-trash";
  Dir(pkg);
  File(pkg + "/data.json");
  Touch(pkg);
  Run([&](const auto& action, bool try_only) {
    action();
    if (!try_only) ASSERT_EQ(rename(trash.c_str(), outside.c_str()), 0);
  });
  EXPECT_TRUE(Exists(pkg + "/data.json"));
  // The reservation is now outside the SDK directory and must be left alone.
  EXPECT_EQ(rmdir(outside.c_str()), -1);
  EXPECT_EQ(errno, ENOTEMPTY);
}
TEST_F(ExpiredCacheTest, CancelsAfterDetachAndRetriesTrashOnNextSweep) {
  auto pkg = root + "/zip", trash = root + "/.sdk-trash-v1";
  Dir(pkg);
  File(pkg + "/json", 123);
  Touch(pkg);
  File(trash);
  EXPECT_FALSE(Sweep(app, kNow * 1000, kNow * 1000, [] { return true; }, {}));
  EXPECT_TRUE(Exists(pkg + "/json"));
  ASSERT_EQ(unlink(trash.c_str()), 0);
  static MetricsMap reported;
  SetReporter([](const char* name, const SweepMetrics& metrics) {
    EXPECT_STREQ(name, "animax_cache_cleanup");
    reported = MetricsMap(metrics.begin(), metrics.end());
  });
  bool active = true;
  EXPECT_FALSE(Sweep(
      app, kNow * 1000, kNow * 1000, [&] { return active; },
      [&](const auto& detach, bool) {
        detach();
        if (!Exists(pkg)) active = false;
      }));
  EXPECT_FALSE(Exists(pkg));
  // Detaching a package alone frees no file data.
  EXPECT_EQ(reported["interrupted"], 1);
  EXPECT_EQ(reported["deleted_count"], 0);
  EXPECT_EQ(reported["deleted_bytes"], 0);
  auto unknown = trash + "/unrelated";
  File(unknown);
  File(root + "/loose.mp4", 456);
  Run();
  SetReporter(nullptr);
  EXPECT_EQ(reported["interrupted"], 0);
  EXPECT_EQ(reported["deleted_count"], 2);
  EXPECT_EQ(reported["deleted_bytes"], 579);
  EXPECT_EQ(reported.count("duration_ms"), 1u);
  EXPECT_GE(reported["duration_ms"], 0);
  EXPECT_TRUE(Exists(unknown));
  ASSERT_EQ(unlink(unknown.c_str()), 0);
  EXPECT_EQ(rmdir(trash.c_str()), 0);
}
TEST_F(ExpiredCacheTest, ReclaimsBoundaryLeafAndKeepsDeeperPackage) {
  for (int leaf_depth : {47, 48, 49}) {
    auto package = root + "/depth" + std::to_string(leaf_depth);
    auto leaf_parent = package;
    Dir(package);
    for (int i = 1; i < leaf_depth; ++i) {
      Dir(leaf_parent + "/d");
      Touch(leaf_parent);
      leaf_parent += "/d";
    }
    File(leaf_parent + "/leaf");
    Touch(leaf_parent);
    Run();
    EXPECT_EQ(Exists(leaf_parent + "/leaf"), leaf_depth > 48);
    EXPECT_EQ(Exists(package), leaf_depth > 48);
    // An empty trash directory confirms the detached package was fully removed.
    EXPECT_EQ(rmdir((root + "/.sdk-trash-v1").c_str()), 0);
  }
}

TEST_F(ExpiredCacheTest, InvalidCacheStartOrClockRollbackKeepsAllFiles) {
  File(root + "/zip");
  for (auto start : {0LL, (kNow + 1) * 1000LL}) {
    Sweep(app, start, kNow * 1000, [] { return true; }, {});
    EXPECT_TRUE(Exists(root + "/zip"));
  }
}

TEST_F(ExpiredCacheTest, LongRunningSdkKeepsFilesUsedSinceCacheInitialization) {
  const auto start = CacheStartMillis();
  const auto now = std::chrono::system_clock::now().time_since_epoch();
  ASSERT_GT(start, 0);
  ASSERT_LE(start,
            std::chrono::duration_cast<std::chrono::milliseconds>(now).count());
  const auto before = start / 1000 - 1;
  const auto after = start / 1000 + 1;
  File(root + "/old");
  File(root + "/written");
  File(root + "/read");
  Touch(root + "/old", before, before);
  Touch(root + "/written", after, before);
  Touch(root + "/read", before, after);
  // All three files are older than three days at this simulated sweep.
  Sweep(app, CacheStartMillis(), start + 5 * kDay * 1000, [] { return true; },
        {});
  EXPECT_EQ(CacheStartMillis(), start);
  EXPECT_FALSE(Exists(root + "/old"));
  EXPECT_TRUE(Exists(root + "/written"));
  EXPECT_TRUE(Exists(root + "/read"));
}
TEST_F(ExpiredCacheTest, ForegroundCancelsPendingScanAndAllowsNextBackground) {
  File(root + "/zip");
  EXPECT_FALSE(OnAppBackground(false, {[] {
                                         ADD_FAILURE()
                                             << "Disabled background lookup";
                                         return std::string{};
                                       },
                                       {}}));
  auto entered = std::make_shared<std::promise<void>>();
  auto release = std::make_shared<std::promise<void>>();
  auto wait = release->get_future().share();
  ASSERT_TRUE(OnAppBackground(true, {[app = app, entered, wait] {
                                       entered->set_value();
                                       wait.wait();
                                       return app;
                                     },
                                     {}}));
  auto started = entered->get_future().wait_for(std::chrono::seconds(5));
  if (started != std::future_status::ready) {
    release->set_value();
    FAIL() << "Worker did not start";
  }
  EXPECT_FALSE(OnAppBackground(true, {[] { return std::string{}; }, {}}));
  OnAppForeground();
  release->set_value();
  // The retry completes before the manual request on the same serial worker.
  ASSERT_TRUE(OnAppBackground(true, {[app = app, zip = root + "/zip"] {
                                       EXPECT_EQ(access(zip.c_str(), F_OK), 0);
                                       return app;
                                     },
                                     {}}));
  auto next = std::make_shared<std::promise<void>>();
  ASSERT_TRUE(ScheduleManual({[next] {
                                next->set_value();
                                return std::string{};
                              },
                              {}}));
  ASSERT_EQ(next->get_future().wait_for(std::chrono::seconds(5)),
            std::future_status::ready);
  EXPECT_FALSE(Exists(root + "/zip"));
  OnAppForeground();
  EXPECT_FALSE(OnAppBackground(true, {[] { return std::string{}; }, {}}));
}
}  // namespace
}  // namespace expired_cache
}  // namespace animax
}  // namespace lynx
