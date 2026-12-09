// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_RESOURCE_RESOURCE_LOADER_HARMONY_UNZIP_DIRECTORY_H_
#define ANIMAX_SRC_RESOURCE_RESOURCE_LOADER_HARMONY_UNZIP_DIRECTORY_H_

#include <sys/stat.h>

#include <cerrno>
#include <filesystem>

namespace lynx {
namespace animax {
namespace harmony {

inline bool UseSdkUnzipDirectory(const std::filesystem::path& cache,
                                 const std::filesystem::path& legacy) {
  if (cache.empty()) return false;
  struct stat info {};
  if (legacy.parent_path() != cache && !lstat(legacy.c_str(), &info) &&
      S_ISDIR(info.st_mode))
    return false;
  // Retain the legacy destination when the SDK directory cannot be prepared.
  auto ensure = [&](const std::filesystem::path& path) {
    return (mkdir(path.c_str(), 0700) == 0 || errno == EEXIST) &&
           !lstat(path.c_str(), &info) && S_ISDIR(info.st_mode);
  };
  return ensure(cache.parent_path()) && ensure(cache);
}

}  // namespace harmony
}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_RESOURCE_RESOURCE_LOADER_HARMONY_UNZIP_DIRECTORY_H_
