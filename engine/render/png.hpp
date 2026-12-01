// A minimal PNG writer (zlib) for RGBA8 pixels, top row first: snapshots of both renderer backends.
#pragma once

#include <cstdint>
#include <string>

namespace ron {
bool write_png_rgba(const std::string& path, int w, int h, const uint8_t* rgba_top_first);
}
