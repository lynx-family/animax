// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
// cspell:ignore ctim futimens

#include "src/resource/resource_loader/harmony/unzip_loader_harmony.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <climits>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <sstream>
#include <system_error>

#include "src/base/util/harmony/cache_lifecycle_harmony.h"
#include "src/resource/loader/exec_loader.h"
#include "src/resource/loader/lambda_loader.h"
#include "src/resource/resource_loader/harmony/unzip_directory.h"
#include "src/resource/resource_loader/unzip_util.h"

namespace lynx {
namespace animax {

namespace {
static constexpr std::string_view kUnzipSuffix = "animax_unzip_";

// Renew only SDK-owned packages. A sweep must recheck their timestamp under
// this same lock immediately before detaching them.
bool RenewPackage(const std::string& path) {
  bool renewed = false;
  harmony::WithPackageLock([&] {
    int fd =
        open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return;
    renewed = futimens(fd, nullptr) == 0;
    close(fd);
  });
  return renewed;
}

// One directory per ZIP version. Loads of the same version reuse it; a changed
// ZIP gets a new directory, so files that another animation is still reading
// are never rewritten. A replaced file has a new inode, and any write updates
// the status change time, which, unlike the modification time, cannot be set
// back.
std::string GetVersionString(const std::string& path) {
  struct stat info {};
  const bool has_info = stat(path.c_str(), &info) == 0;
  std::stringstream ss;
  ss << std::hex << std::setw(16) << std::setfill('0')
     << std::hash<std::string>{}(path) << '_' << (has_info ? info.st_size : 0)
     << '_' << (has_info ? info.st_ino : 0) << '_'
     << (has_info ? info.st_ctim.tv_sec : 0) << '_'
     << (has_info ? info.st_ctim.tv_nsec : 0);
  return ss.str();
}

template <bool Normalize>
bool CheckEntry(std::string& name) {
  if (name.empty() || name.find('\0') != std::string::npos) return false;
  auto relative =
      std::filesystem::path(name).relative_path().lexically_normal();
  if (!relative.empty() && *relative.begin() == "..") return false;
  // Both layouts reject invalid or escaping names before writing. The
  // legacy extractor treats a leading slash as package-relative.
  if (Normalize) {
    const bool directory = name.back() == '/';
    name = relative.empty() ? "./" : relative.string();
    if (directory && name.back() != '/') name += '/';
  }
  return true;
}

// Extracts into a private directory and publishes it with one rename, so a
// reused directory holds what a new extraction would produce and concurrent
// loads never share a target. Returns an empty path when extraction fails.
UnzipResponse UnzipOnce(const std::string& zip_path,
                        const std::string& unzip_path,
                        const std::string& legacy_fallback = {}) {
  const bool owned = !legacy_fallback.empty();
  auto result = [&](std::string path) {
    UnzipResponse response{.path = std::move(path)};
    if (owned)
      response.zip_parent =
          std::filesystem::path(zip_path).parent_path().string();
    return response;
  };
  std::error_code error;
  auto reuse = [&] {
    return owned ? RenewPackage(unzip_path)
                 : std::filesystem::is_directory(unzip_path, error);
  };
  if (reuse()) return result(unzip_path);
  std::string temp_path;
  if (owned) {
    temp_path = unzip_path + ".tmp.XXXXXX";
    // The SDK directory may have become unavailable after it was selected.
    if (!mkdtemp(temp_path.data())) return UnzipOnce(zip_path, legacy_fallback);
  } else {
    static std::atomic<uint64_t> sequence{0};
    temp_path = unzip_path + '_' + std::to_string(getpid()) + '_' +
                std::to_string(sequence.fetch_add(1)) + ".tmp";
  }
  // TODO(aiyongbiao.rick): Extracting some archives stops at a record the
  // parser does not recognize. Such a result is still used, as before, and is
  // published like a full one, since extracting the same ZIP again stops at
  // the same record. Change kUnzipSuffix when the parser learns such records,
  // so these directories are not reused.
  const auto status =
      owned ? UnzipUtil::Unzip(zip_path, temp_path, CheckEntry<true>, PATH_MAX)
            : UnzipUtil::Unzip(zip_path, temp_path, CheckEntry<false>);
  if (status != UnzipResult::kSuccess &&
      status != UnzipResult::kUnknownRecord) {
    std::filesystem::remove_all(temp_path, error);
    if (status == UnzipResult::kOutputPathTooLong && owned &&
        legacy_fallback.size() < unzip_path.size()) {
      return UnzipOnce(zip_path, legacy_fallback);
    }
    return {};
  }
  std::filesystem::rename(temp_path, unzip_path, error);
  if (!error) {
    return result(unzip_path);
  }
  // Another load may have published the same version first.
  if (reuse()) {
    std::filesystem::remove_all(temp_path, error);
    return result(unzip_path);
  }
  return result(std::move(temp_path));
}
}  // namespace

UnzipLoaderHarmony::UnzipLoaderHarmony() : UnzipLoaderHarmony(false) {}

UnzipLoaderHarmony::UnzipLoaderHarmony(bool migrate) {
  auto unzip = MakeLambdaLoader<UnzipRequest, UnzipResponse>(
      [migrate](UnzipRequest request, auto callback) {
        auto& zip_path = request.zip_file_path;
        auto parent_path = std::filesystem::path(zip_path).parent_path();

        if (zip_path.empty() || parent_path.empty()) {
          callback(UnzipResponse{},
                   LoaderError{.code = kInvalidArgument,
                               .message = "Zip or unzip path is invalid."});
          return;
        }

        auto name =
            std::string(kUnzipSuffix).append(GetVersionString(zip_path));
        auto legacy = parent_path / name;
        std::filesystem::path cache;
        if (migrate) cache = harmony::GetSdkCacheDirectory();
        const bool owned = harmony::UseSdkUnzipDirectory(cache, legacy);
        auto response = owned ? UnzipOnce(zip_path, (cache / name).string(),
                                          legacy.string())
                              : UnzipOnce(zip_path, legacy.string());
        if (response.path.empty()) {
          callback(UnzipResponse{},
                   LoaderError{.code = kUnzipFailed,
                               .message = "Failed to unzip " + zip_path});
          return;
        }
        callback(std::move(response), LoaderError{});
      });
  loader_ = ResourceThreadExecLoader(unzip);
}

void UnzipLoaderHarmony::Load(UnzipRequest request, CallbackType callback) {
  loader_->Load(std::move(request), std::move(callback));
}

}  // namespace animax
}  // namespace lynx
