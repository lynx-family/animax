// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#ifndef ANIMAX_SRC_RESOURCE_COMPOSITION_LOADER_ASSET_REQUEST_H_
#define ANIMAX_SRC_RESOURCE_COMPOSITION_LOADER_ASSET_REQUEST_H_

#include "include/resource/resource_task.h"
#include "include/resource/uri_info.h"

namespace lynx {
namespace animax {

class Asset;

// The request that loads a template asset, with its URI resolved against the
// composition's source. Its ID is the asset's own; callers that key assets
// differently overwrite it. An unresolvable URI leaves uri_info invalid.
ResourceRequest BuildAssetRequest(const MainResourceUriInfo& source,
                                  Asset& asset);

}  // namespace animax
}  // namespace lynx

#endif  // ANIMAX_SRC_RESOURCE_COMPOSITION_LOADER_ASSET_REQUEST_H_
