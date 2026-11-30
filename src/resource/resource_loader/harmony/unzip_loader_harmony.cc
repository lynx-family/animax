// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.
// cspell:ignore ctim

#include "src/resource/resource_loader/harmony/unzip_loader_harmony.h"

#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <sstream>
#include <system_error>

#include "src/resource/loader/exec_loader.h"
#include "src/resource/loader/lambda_loader.h"
#include "src/resource/resource_loader/unzip_util.h"

namespace lynx {
namespace animax {

namespace {
static constexpr std::string_view kUnzipSuffix = "animax_unzip_";

std::filesystem::path GetParentPath(const std::string& path) {
  return std::filesystem::path(path).parent_path();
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

// Extracts into a private directory and publishes it with one rename, so a
// reused directory holds what a new extraction would produce and concurrent
// loads never share a target. Returns an empty path when extraction fails.
std::string UnzipOnce(const std::string& zip_path,
                      const std::string& unzip_path) {
  std::error_code error;
  if (std::filesystem::is_directory(unzip_path, error)) {
    return unzip_path;
  }
  static std::atomic<uint64_t> sequence{0};
  auto temp_path = unzip_path + '_' + std::to_string(getpid()) + '_' +
                   std::to_string(sequence.fetch_add(1)) + ".tmp";
  // TODO(aiyongbiao.rick): Extracting some archives stops at a record the
  // parser does not recognize. Such a result is still used, as before, and is
  // published like a full one, since extracting the same ZIP again stops at
  // the same record. Change kUnzipSuffix when the parser learns such records,
  // so these directories are not reused.
  if (UnzipUtil::Unzip(zip_path, temp_path) == UnzipResult::kFailed) {
    std::filesystem::remove_all(temp_path, error);
    return {};
  }
  std::filesystem::rename(temp_path, unzip_path, error);
  if (!error) {
    return unzip_path;
  }
  // Another load may have published the same version first.
  if (std::filesystem::is_directory(unzip_path, error)) {
    std::filesystem::remove_all(temp_path, error);
    return unzip_path;
  }
  return temp_path;
}
}  // namespace

UnzipLoaderHarmony::UnzipLoaderHarmony() {
  auto unzip = MakeLambdaLoader<UnzipRequest, UnzipResponse>(
      [](UnzipRequest request, auto callback) {
        auto& zip_path = request.zip_file_path;
        auto parent_path = GetParentPath(zip_path);

        if (zip_path.empty() || parent_path.empty()) {
          callback(UnzipResponse{},
                   LoaderError{.code = kInvalidArgument,
                               .message = "Zip or unzip path is invalid."});
          return;
        }

        auto unzip_path = UnzipOnce(
            zip_path,
            (parent_path /
             std::string(kUnzipSuffix).append(GetVersionString(zip_path)))
                .string());
        if (unzip_path.empty()) {
          callback(UnzipResponse{},
                   LoaderError{.code = kUnzipFailed,
                               .message = "Failed to unzip " + zip_path});
          return;
        }
        callback(UnzipResponse{.path = std::move(unzip_path)}, LoaderError{});
      });
  loader_ = ResourceThreadExecLoader(unzip);
}

void UnzipLoaderHarmony::Load(UnzipRequest request, CallbackType callback) {
  loader_->Load(std::move(request), std::move(callback));
}

}  // namespace animax
}  // namespace lynx
