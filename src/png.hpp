#pragma once

#include <cstdint>
#include <vector>

#include "frame.hpp"

// Minimal PNG encoder (8-bit RGB, filter None, zlib "stored" DEFLATE blocks).
// Dependency-free on purpose: the GUI preview uses it instead of libjpeg/png.
// Stored blocks are larger than compressed ones, which is fine for a
// throttled, downscaled localhost preview.
std::vector<uint8_t> encodePngRGB(const Frame& frame);
