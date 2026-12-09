// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/resource/resource_loader/unzip_util.h"

#include <unistd.h>

#include <cstdlib>
#include <fstream>
#include <string>

#include "gtest/gtest.h"

namespace lynx {
namespace animax {

TEST(UnzipUtilTest, RejectsTruncatedEntriesBeforeWriting) {
  char dir[] = "/tmp/animax-zip-XXXXXX";
  ASSERT_NE(mkdtemp(dir), nullptr);
  std::string header(30, '\0');
  header.replace(0, 4, "PK\x03\x04");
  header[26] = 1;
  const auto zip = std::string(dir) + "/input.zip";
  auto unzip = [&](const std::string& bytes) {
    std::ofstream(zip, std::ios::binary) << bytes;
    return UnzipUtil::Unzip(zip, dir);
  };
  EXPECT_EQ(UnzipResult::kFailed, unzip(header.substr(0, 3)));
  EXPECT_EQ(UnzipResult::kFailed, unzip(header.substr(0, 29)));
  EXPECT_EQ(UnzipResult::kFailed, unzip(header));
  header[28] = 1;
  EXPECT_EQ(UnzipResult::kFailed, unzip(header + "x"));
  header[28] = 0;
  header[18] = 2;
  EXPECT_EQ(UnzipResult::kFailed, unzip(header + "xa"));
  header[18] = 0;
  header[6] = 8;
  std::string descriptor(16, '\0');
  descriptor.replace(0, 4, "PK\x07\x08");
  descriptor[8] = descriptor[12] = 1;
  EXPECT_EQ(UnzipResult::kFailed,
            unzip(header + "xa" + descriptor.substr(0, 10)));
  const auto output = std::string(dir) + "/x";
  EXPECT_NE(access(output.c_str(), F_OK), 0);
  EXPECT_EQ(UnzipResult::kSuccess, unzip(header + "xa" + descriptor));
  EXPECT_EQ(UnzipResult::kUnknownRecord,
            unzip(header + "xa" + descriptor + "tail"));
  unlink(output.c_str());
  unlink(zip.c_str());
  rmdir(dir);
}

}  // namespace animax
}  // namespace lynx
