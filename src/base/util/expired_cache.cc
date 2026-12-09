// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/base/util/expired_cache.h"

#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <utility>

#include "src/base/util/cache_times.h"

namespace lynx {
namespace animax {
namespace expired_cache {
namespace {
std::atomic<Reporter> g_reporter{nullptr};
constexpr unsigned kMaxDirectoryDepth = 48;
constexpr int kDefaultDays = 3;
constexpr int64_t kMillisPerDay = 24LL * 60 * 60 * 1000;
std::atomic<int> g_expiration_days{kDefaultDays};
constexpr char kTrash[] = ".sdk-trash-v1";
constexpr char kScratch[] = ".sdk-temporary-v1";

int64_t WallTimeMillis() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

struct CloseDirectory {
  void operator()(DIR* dir) const { closedir(dir); }
};
using Directory = std::unique_ptr<DIR, CloseDirectory>;
Directory OpenDir(int parent, const char* name) {
  int fd =
      openat(parent, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  Directory result(fd < 0 ? nullptr : fdopendir(fd));
  if (fd >= 0 && !result) close(fd);
  return result;
}

template <class Visit>
bool Each(DIR* dir, const Enabled& enabled, Visit visit) {
  while (enabled()) {
    errno = 0;
    const auto* child = readdir(dir);
    if (!child) return errno == 0;
    const char* name = child->d_name;
    if (strcmp(name, ".") && strcmp(name, "..") && !visit(name)) return false;
  }
  return false;
}

bool Stat(int parent, const char* name, struct stat& info) {
  return fstatat(parent, name, &info, AT_SYMLINK_NOFOLLOW) == 0;
}

bool Before(const struct timespec& t, int64_t cutoff) {
  return t.tv_sec < cutoff / 1000 ||
         (t.tv_sec == cutoff / 1000 && t.tv_nsec / 1000000 < cutoff % 1000);
}
bool Old(const struct stat& s, int64_t cutoff) {
  return Before(Modified(s), cutoff) &&
         (S_ISDIR(s.st_mode) ||
          (S_ISREG(s.st_mode) && Before(Accessed(s), cutoff)));
}
bool StillAt(int parent, const char* name, int fd) {
  struct stat visible {
  }, opened{};
  return !fstat(fd, &opened) && Stat(parent, name, visible) &&
         S_ISDIR(visible.st_mode) && opened.st_dev == visible.st_dev &&
         opened.st_ino == visible.st_ino;
}
bool Same(const struct stat& a, const struct stat& b) {
  return a.st_dev == b.st_dev && a.st_ino == b.st_ino &&
         a.st_mode == b.st_mode && Changed(a).tv_sec == Changed(b).tv_sec &&
         Changed(a).tv_nsec == Changed(b).tv_nsec;
}

// Bound open descriptors and stack depth. A package that cannot be inspected
// in full stays intact.
bool Expired(int parent, const char* name, const struct stat& s, int64_t cutoff,
             const Enabled& enabled, unsigned depth) {
  if (!enabled() || !Old(s, cutoff)) return false;
  if (!S_ISDIR(s.st_mode)) return true;
  if (depth >= kMaxDirectoryDepth) return false;
  auto dir = OpenDir(parent, name);
  struct stat opened {};
  if (!dir || fstat(dirfd(dir.get()), &opened) || !Same(s, opened))
    return false;
  int fd = dirfd(dir.get());
  return Each(dir.get(), enabled, [&](const char* child) {
    struct stat next {};
    return Stat(fd, child, next) &&
           Expired(fd, child, next, cutoff, enabled, depth + 1);
  });
}

struct SweepStats {
  int64_t bytes = 0;
  int64_t count = 0;

  bool Unlink(int parent, const char* name, const struct stat& info) {
    if (unlinkat(parent, name, 0) != 0) return false;
    if (S_ISREG(info.st_mode)) {
      bytes += info.st_size;
      ++count;
    }
    return true;
  }
};

bool RemoveDetached(int parent, const char* name, const Enabled& enabled,
                    unsigned depth, SweepStats& stats) {
  if (!enabled()) return false;
  struct stat s {};
  if (!Stat(parent, name, s)) return errno == ENOENT;
  if (!S_ISDIR(s.st_mode)) return stats.Unlink(parent, name, s);
  if (depth >= kMaxDirectoryDepth) return false;
  auto dir = OpenDir(parent, name);
  if (!dir) return false;
  const int fd = dirfd(dir.get());
  auto inside = [&] { return enabled() && StillAt(parent, name, fd); };
  if (!Each(dir.get(), inside, [&](const char* child) {
        return RemoveDetached(fd, child, inside, depth + 1, stats);
      }))
    return false;
  return inside() && unlinkat(parent, name, AT_REMOVEDIR) == 0;
}

bool TrashEntry(const char* name) {
  if (strlen(name) != 42 || strncmp(name, "sweep_", 6)) return false;
  for (size_t i = 0; i < 36; ++i) {
    char c = name[6 + i];
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (c != '-') return false;
    } else if (!(c >= 'a' && c <= 'f') && !(c >= '0' && c <= '9')) {
      return false;
    }
  }
  return true;
}

std::string NewTrashName() {
  unsigned char bytes[16];
  int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
  if (fd < 0) return {};
  ssize_t count = read(fd, bytes, sizeof(bytes));
  close(fd);
  if (count != sizeof(bytes)) return {};
  std::string name = "sweep_";
  constexpr char digits[] = "0123456789abcdef";
  for (size_t i = 0; i < sizeof(bytes); ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10) name += '-';
    name += digits[bytes[i] >> 4];
    name += digits[bytes[i] & 15];
  }
  return name;
}

struct Job {
  Request request;
  uint64_t epoch;
  bool manual;
};
struct Worker {
  std::mutex mutex;
  std::atomic<uint64_t> epoch{0};
  std::deque<Job> queue;
  bool running = false;
  bool automatic_done = false;
  bool outstanding[2] = {};
};
Worker& State() {
  static auto* worker = new Worker;
  return *worker;
}
void* Drain(void*) {
  // Set the name before attaching to the JVM. The worker exits when idle.
  ConfigureCacheThread();
  auto& state = State();
  for (;;) {
    Job job;
    {
      std::lock_guard<std::mutex> lock(state.mutex);
      if (state.queue.empty()) {
        state.running = false;
        return nullptr;
      }
      job = std::move(state.queue.front());
      state.queue.pop_front();
    }
    auto active = [&] { return state.epoch.load() == job.epoch; };
    bool completed = false;
    if (active()) {
      std::string root = job.request.app_cache();
      if (!root.empty() && active()) {
        completed = Sweep(root, CacheStartMillis(), WallTimeMillis(), active,
                          job.request.commit, job.request.layout);
      }
    }
    std::lock_guard<std::mutex> lock(state.mutex);
    if (active()) {
      state.outstanding[job.manual] = false;
      if (!job.manual && completed) state.automatic_done = true;
    }
  }
}
bool Schedule(Request request, bool manual) {
  auto& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  if (!request.app_cache || state.outstanding[manual] ||
      (!manual && state.automatic_done))
    return false;
  state.queue.push_back({std::move(request), state.epoch.load(), manual});
  if (!state.running) {
    pthread_t thread;
    if (pthread_create(&thread, nullptr, Drain, nullptr) != 0) {
      state.queue.pop_back();
      return false;
    }
    pthread_detach(thread);
    state.running = true;
  }
  state.outstanding[manual] = true;
  return true;
}

}  // namespace

void SetReporter(Reporter reporter) { g_reporter.store(reporter); }

bool SetExpirationDays(const std::string& value, bool allow_default) {
  // Nine decimal digits fit in int and in int64_t after conversion to ms.
  int days = 0;
  if (value.size() <= 9 &&
      value.find_first_not_of("0123456789") == std::string::npos) {
    for (char c : value) days = days * 10 + (c - '0');
  }
  if (!days && !allow_default) return false;
  g_expiration_days.store(days > 0 ? days : kDefaultDays);
  return true;
}

int64_t CacheStartMillis() {
  static const int64_t start_ms = WallTimeMillis();
  return start_ms;
}

bool OnAppBackground(bool enabled, Request request) {
  return enabled && Schedule(std::move(request), false);
}

bool ScheduleManual(Request request) {
  return Schedule(std::move(request), true);
}

void OnAppForeground() {
  auto& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  if (!state.running) {
    return;
  }
  ++state.epoch;
  state.queue.clear();
  state.outstanding[0] = state.outstanding[1] = false;
}

bool Sweep(const std::string& app_cache, int64_t start_ms, int64_t now_ms,
           const Enabled& enabled, const Commit& commit, Layout layout) {
  const int64_t ttl = g_expiration_days.load() * kMillisPerDay;
  if (app_cache.size() < 2 || app_cache[0] != '/' || now_ms <= ttl ||
      start_ms <= 0 || start_ms > now_ms || !enabled())
    return false;
  const auto start = std::chrono::steady_clock::now();
  SweepStats stats;
  auto system_cache = OpenDir(AT_FDCWD, app_cache.c_str());
  if (!system_cache) return false;
  const char* owned = OwnedDirectory(layout);
  const char* group = layout == Layout::kIOS ? kIOSPackages : kScratch;
  auto base = OpenDir(dirfd(system_cache.get()), owned);
  if (!base) return false;
  int root_fd = dirfd(base.get());
  if (mkdirat(root_fd, kTrash, 0700) && errno != EEXIST) return false;
  auto trash = OpenDir(root_fd, kTrash);
  if (!trash) return false;
  int trash_fd = dirfd(trash.get());
  auto inside_trash = [&] {
    return enabled() && StillAt(dirfd(system_cache.get()), owned, root_fd) &&
           StillAt(root_fd, kTrash, trash_fd);
  };
  bool trash_scanned = Each(trash.get(), inside_trash, [&](const char* name) {
    struct stat s {};
    if (TrashEntry(name) && Stat(trash_fd, name, s) && S_ISDIR(s.st_mode))
      RemoveDetached(trash_fd, name, inside_trash, 0, stats);
    return true;
  });
  int64_t cutoff = std::min(start_ms, now_ms - ttl);
  auto scan = [&](DIR* container, bool top) {
    int fd = dirfd(container);
    return Each(container, enabled, [&](const char* name) {
      if (top && (!strcmp(name, kTrash) || !strcmp(name, group))) return true;
      struct stat original {};
      if (!Stat(fd, name, original) ||
          !Expired(fd, name, original, cutoff, enabled, 0))
        return true;
      std::string target = S_ISDIR(original.st_mode) ? NewTrashName() : "";
      auto unchanged = [&] {
        struct stat current {};
        return inside_trash() && (top || StillAt(root_fd, group, fd)) &&
               Stat(fd, name, current) && Same(original, current) &&
               Old(current, cutoff);
      };
      auto guarded = [&](const std::function<void()>& action,
                         bool try_only = false) {
        if (commit) {
          commit(action, try_only);
        } else {
          action();
        }
      };
      if (S_ISREG(original.st_mode)) {
        guarded([&] {
          if (unchanged()) stats.Unlink(fd, name, original);
        });
        return true;
      }
      // Reserve the destination first. Waiting for a loader or allocating
      // the trash entry can make the initial package scan stale.
      bool reserved = false;
      guarded([&] {
        reserved = unchanged() && !target.empty() &&
                   !mkdirat(trash_fd, target.c_str(), 0700);
      });
      if (!reserved) return true;
      bool moved = false;
      // Walk on the worker, outside the playback guard. A cooperating loader
      // that renews the package after this pass is caught by unchanged().
      if (Expired(fd, name, original, cutoff, enabled, 0)) {
        guarded(
            [&] {
              moved = unchanged() &&
                      renameat(fd, name, trash_fd, target.c_str()) == 0;
            },
            true);
      }
      if (moved) {
        RemoveDetached(trash_fd, target.c_str(), inside_trash, 0, stats);
      } else if (inside_trash()) {
        unlinkat(trash_fd, target.c_str(), AT_REMOVEDIR);
      }
      return true;
    });
  };
  bool scanned = scan(base.get(), true) && enabled();
  if (scanned) {
    auto packages = OpenDir(root_fd, group);
    // The optional container may not have been created yet.
    scanned = packages ? scan(packages.get(), false) : errno == ENOENT;
  }
  const bool completed = trash_scanned && scanned && inside_trash();
  if (auto report = g_reporter.load()) {
    const std::chrono::duration<double, std::milli> elapsed =
        std::chrono::steady_clock::now() - start;
    const SweepMetrics metrics{{
        {"deleted_bytes", static_cast<double>(stats.bytes)},
        {"deleted_count", static_cast<double>(stats.count)},
        {"duration_ms", elapsed.count()},
        {"interrupted", !completed && !enabled() ? 1.0 : 0.0},
    }};
    report("animax_cache_cleanup", metrics);
  }
  return completed;
}
}  // namespace expired_cache
}  // namespace animax
}  // namespace lynx
