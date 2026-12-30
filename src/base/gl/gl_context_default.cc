// Copyright 2026 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "src/base/gl/gl_util.h"

namespace lynx {
namespace animax {

// Other backends do not manage an EGL context on the AnimaX worker.
bool IsEGLContextCurrent() { return false; }
bool MakeExistingEGLContextCurrent() { return false; }
void ResetEGLContext() {}

}  // namespace animax
}  // namespace lynx
