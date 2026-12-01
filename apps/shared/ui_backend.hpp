// The renderer backend the shared front-end code draws with: Metal on the Mac (platform/metal) or OpenGL
// (platform/gl). Each binary links exactly one of them; both define the same API in namespace ron::gfx.
#pragma once

#include "ui.hpp"  // platform/metal/ui.hpp or platform/gl/ui.hpp (whichever is on the include path)

namespace ron { namespace backend = ::ron::gfx; }
