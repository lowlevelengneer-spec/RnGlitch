#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// One video frame in packed RGB24 (R,G,B interleaved, row-major, no padding).
struct Frame {
    int w = 0;
    int h = 0;
    int64_t seq = -1;
    std::vector<uint8_t> rgb;

    bool empty() const { return w <= 0 || h <= 0 || rgb.size() < size_t(w) * size_t(h) * 3; }
    size_t bytes() const { return size_t(w) * size_t(h) * 3; }
};

inline Frame resizeNearest(const Frame& src, int nw, int nh) {
    Frame out;
    if (src.empty() || nw <= 0 || nh <= 0) return out;
    out.w = nw;
    out.h = nh;
    out.seq = src.seq;
    out.rgb.resize(size_t(nw) * size_t(nh) * 3);
    for (int y = 0; y < nh; ++y) {
        int sy = int(int64_t(y) * src.h / nh);
        for (int x = 0; x < nw; ++x) {
            int sx = int(int64_t(x) * src.w / nw);
            const uint8_t* s = &src.rgb[size_t(sy * src.w + sx) * 3];
            uint8_t* d = &out.rgb[size_t(y * nw + x) * 3];
            d[0] = s[0];
            d[1] = s[1];
            d[2] = s[2];
        }
    }
    return out;
}
