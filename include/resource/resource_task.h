// Copyright 2024 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_INCLUDE_RESOURCE_RESOURCE_TASK_H_
#define ANIMAX_INCLUDE_RESOURCE_RESOURCE_TASK_H_

#include <memory>
#include <string>
#include <utility>

#include "include/resource/bitmap.h"
#include "include/resource/raw_data.h"
#include "include/resource/uri_info.h"
namespace lynx {
namespace animax {

enum class ResourceRequestType {
  kInvalid = 0,
  kLoadRawData,
  kLoadBitmap,
  kDownloadToLocal,
};

enum class ImageSizeMode {
  kDefault = 0,  // Preserve the existing host's decoding policy.
  kOriginal,
  kExact,
};

struct ResourceRequest {
  ResourceRequestType type = ResourceRequestType::kInvalid;
  UriInfo uri_info{};
  int32_t width = 0;
  int32_t height = 0;
  std::string id{};
  std::string main_uri{};
  ImageSizeMode image_size_mode = ImageSizeMode::kDefault;
  // New independent loads may resolve one URI to different per-page bytes.
  // Preserve legacy URI-based temporary files unless explicitly requested.
  bool cache_by_content = false;
  bool temporary_zip = false;
};

enum class ResourcePayloadType {
  kRawData = 0,
  kBitmap,
  kFilePath,
  kEnumCount,
  kInvalid = kEnumCount,
};

struct TemporaryResourceFile {
  explicit TemporaryResourceFile(std::string cache_root)
      : zip_url_cache_root(std::move(cache_root)) {}
  virtual ~TemporaryResourceFile() = default;

  std::string zip_url_cache_root;
};

struct ResourcePayload {
  ResourcePayloadType type = ResourcePayloadType::kInvalid;
  std::string path{};
  std::unique_ptr<Bitmap> bitmap{};
  std::unique_ptr<RawData> raw_data{};
  // Keeps an SDK-owned temporary ZIP until extraction finishes.
  std::unique_ptr<TemporaryResourceFile> temporary_file{};
};

inline ResourcePayload MakePathResourcePayload(std::string path) {
  return ResourcePayload{.type = ResourcePayloadType::kFilePath,
                         .path = std::move(path)};
}

inline ResourcePayload MakeBitmapResourcePayload(
    std::unique_ptr<Bitmap> bitmap) {
  return ResourcePayload{.type = ResourcePayloadType::kBitmap,
                         .bitmap = std::move(bitmap)};
}

inline ResourcePayload MakeRawDataResourcePayload(
    std::unique_ptr<RawData> raw_data) {
  return ResourcePayload{
      .type = ResourcePayloadType::kRawData,
      .raw_data = std::move(raw_data),
  };
}

struct ResourceResponse {
  ResourcePayload payload{};
};

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_INCLUDE_RESOURCE_RESOURCE_TASK_H_
