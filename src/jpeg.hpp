#pragma once

#include <cstdint>
#include <vector>

#include "frame.hpp"

// Minimal baseline JPEG encoder (JFIF, 4:2:0 chroma subsampling, quality
// 1..100) written from scratch: FDCT + quantization with the standard
// Annex-K quantization tables, and Huffman tables computed from the actual
// symbol frequencies of the frame being encoded (two-pass). Dependency-free
// like the PNG encoder; used for the realtime MJPEG GUI preview, where a
// ~1MB stored PNG per frame is far too heavy.
std::vector<uint8_t> encodeJpegRGB(const Frame& frame, int quality = 75);
