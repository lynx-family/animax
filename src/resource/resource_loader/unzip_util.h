// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_RESOURCE_RESOURCE_LOADER_UNZIP_UTIL_H_
#define ANIMAX_SRC_RESOURCE_RESOURCE_LOADER_UNZIP_UTIL_H_

#include <string>
#include <vector>

namespace lynx {
namespace animax {

enum class UnzipResult {
  kSuccess,
  // Entries were extracted, then a record the parser does not recognize was
  // found. Some archives end this way although their files are complete.
  kUnknownRecord,
  kFailed,
  // A caller migrating the package can retry with a shorter destination.
  kOutputPathTooLong,
};

class UnzipUtil {
 public:
  /**
   * Unzips the specified ZIP file to the target directory.
   *
   * @param src_path The path to the source ZIP file.
   * @param target_path The path to the target directory.
   * @return true if the operation was successful, false otherwise.
   */
  static bool UnzipToPath(const std::string& src_path,
                          const std::string& target_path);

  // Like UnzipToPath, but tells a failure apart from an extraction that
  // stopped at a record the parser does not recognize. The optional output
  // limit includes the terminating NUL.
  static UnzipResult Unzip(const std::string& src_path,
                           const std::string& target_path,
                           bool (*check_entry)(std::string&) = nullptr,
                           size_t output_limit = std::string::npos);

 private:
  // Recursively create directories
  static bool CreateDirectories(const std::string& path);

  // Decompress the ZIP data
  static int Decompress(const std::vector<char>& compressed_data,
                        std::vector<char>& decompressed_data);
};

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_RESOURCE_RESOURCE_LOADER_UNZIP_UTIL_H_
