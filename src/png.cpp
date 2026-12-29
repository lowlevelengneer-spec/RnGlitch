#include "png.hpp"

#include <algorithm>
#include <array>

namespace {

uint32_t crc32(const uint8_t* data, size_t len) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t n = 0; n < 256; ++n) {
            uint32_t c = n;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            table[n] = c;
        }
        ready = true;
    }
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

uint32_t adler32(const uint8_t* data, size_t len) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < len; ++i) {
        a = (a + data[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

void putBE32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(uint8_t(v >> 24));
    out.push_back(uint8_t(v >> 16));
    out.push_back(uint8_t(v >> 8));
    out.push_back(uint8_t(v));
}

void putChunk(std::vector<uint8_t>& out, const char type[4], const std::vector<uint8_t>& data) {
    putBE32(out, uint32_t(data.size()));
    size_t crcStart = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    putBE32(out, crc32(&out[crcStart], 4 + data.size()));
}

} // namespace

std::vector<uint8_t> encodePngRGB(const Frame& frame) {
    std::vector<uint8_t> out;
    if (frame.empty()) return out;
    const int w = frame.w, h = frame.h;

    // Raw scanlines: filter byte 0 per row.
    std::vector<uint8_t> raw;
    raw.reserve(size_t(h) * (1 + size_t(w) * 3));
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        const uint8_t* row = &frame.rgb[size_t(y * w) * 3];
        raw.insert(raw.end(), row, row + size_t(w) * 3);
    }

    // zlib stream: 0x78 0x01 + stored blocks (<=65535 bytes) + Adler32 BE.
    std::vector<uint8_t> zlib;
    zlib.reserve(raw.size() + 16);
    zlib.push_back(0x78);
    zlib.push_back(0x01);
    size_t pos = 0;
    do {
        size_t chunk = std::min<size_t>(65535, raw.size() - pos);
        bool last = (pos + chunk == raw.size());
        zlib.push_back(last ? 0x01 : 0x00); // BFINAL in bit0, BTYPE=00 (stored)
        uint16_t len = uint16_t(chunk);
        uint16_t nlen = uint16_t(~len);
        zlib.push_back(uint8_t(len & 0xFF));
        zlib.push_back(uint8_t(len >> 8));
        zlib.push_back(uint8_t(nlen & 0xFF));
        zlib.push_back(uint8_t(nlen >> 8));
        zlib.insert(zlib.end(), raw.begin() + pos, raw.begin() + pos + chunk);
        pos += chunk;
    } while (pos < raw.size());
    putBE32(zlib, adler32(raw.data(), raw.size()));

    static const uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    out.insert(out.end(), kSig, kSig + 8);

    std::vector<uint8_t> ihdr;
    putBE32(ihdr, uint32_t(w));
    putBE32(ihdr, uint32_t(h));
    ihdr.push_back(8); // bit depth
    ihdr.push_back(2); // colour type RGB
    ihdr.push_back(0); // compression
    ihdr.push_back(0); // filter
    ihdr.push_back(0); // interlace
    putChunk(out, "IHDR", ihdr);
    putChunk(out, "IDAT", zlib);
    putChunk(out, "IEND", {});
    return out;
}
