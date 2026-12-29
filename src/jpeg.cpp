#include "jpeg.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>

namespace {

// Standard Annex-K quantization tables (natural order).
const uint8_t kQuantLum[64] = {
    16, 11, 10, 16, 24, 40, 51, 61,
    12, 12, 14, 19, 26, 58, 60, 55,
    14, 13, 16, 24, 40, 57, 69, 56,
    14, 17, 22, 29, 51, 87, 80, 62,
    18, 22, 37, 56, 68, 109, 103, 77,
    24, 35, 55, 64, 81, 104, 113, 92,
    49, 64, 78, 87, 103, 121, 120, 101,
    72, 92, 95, 98, 112, 100, 103, 99,
};
const uint8_t kQuantChr[64] = {
    17, 18, 24, 47, 99, 99, 99, 99,
    18, 21, 26, 66, 99, 99, 99, 99,
    24, 26, 56, 99, 99, 99, 99, 99,
    47, 66, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
};
// Zigzag scan order: zigzag position -> natural (row-major) index.
const uint8_t kZigzag[64] = {
    0, 1, 8, 16, 9, 2, 3, 10,
    17, 24, 32, 25, 18, 11, 4, 5,
    12, 19, 26, 33, 40, 48, 41, 34,
    27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36,
    29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46,
    53, 60, 61, 54, 47, 55, 62, 63,
};

inline double clamp255(double v) { return std::min(255.0, std::max(0.0, v)); }

inline void put16(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(uint8_t(v >> 8));
    out.push_back(uint8_t(v));
}
inline void putMarker(std::vector<uint8_t>& out, uint8_t marker) {
    out.push_back(0xFF);
    out.push_back(marker);
}

struct BitWriter {
    std::vector<uint8_t>& out;
    uint32_t buf = 0;
    int bits = 0;
    explicit BitWriter(std::vector<uint8_t>& o) : out(o) {}
    void put(uint32_t code, int len) {
        if (len <= 0) return;
        buf = (buf << len) | (code & ((len >= 32) ? 0xFFFFFFFFu : ((1u << len) - 1u)));
        bits += len;
        while (bits >= 8) {
            bits -= 8;
            uint8_t b = uint8_t((buf >> bits) & 0xFF);
            out.push_back(b);
            if (b == 0xFF) out.push_back(0x00); // byte stuffing
        }
        buf &= bits ? ((1u << bits) - 1u) : 0u;
    }
    void flush() {
        if (bits > 0) {
            uint32_t pad = (1u << (8 - bits)) - 1u; // pad with 1 bits
            put(pad, 8 - bits);
        }
    }
};

struct HuffTable {
    std::array<uint32_t, 256> code{};
    std::array<uint8_t, 256> len{};
    std::vector<uint8_t> symbols; // DHT order: by (length, symbol)
    std::array<int, 16> counts{};
};

struct HuffNode {
    long long freq = 0;
    int symbol = -1;
    int left = -1, right = -1;
    int minSymbol = 256;
    long long serial = 0;
};

// Builds canonical Huffman code lengths from a frequency table. If the tree
// comes out deeper than 16 (the JPEG limit), frequencies are progressively
// smoothed toward uniform and the tree rebuilt.
HuffTable buildHuffman(const std::array<long long, 256>& freqIn) {
    std::vector<int> present;
    for (int s = 0; s < 256; ++s)
        if (freqIn[s] > 0) present.push_back(s);

    HuffTable tab;
    if (present.empty()) return tab;
    if (present.size() == 1) {
        int s = present[0];
        tab.code[s] = 0;
        tab.len[s] = 1;
        tab.counts.fill(0);
        tab.counts[0] = 1;
        tab.symbols = {uint8_t(s)};
        return tab;
    }

    std::array<int, 256> lengths{};
    lengths.fill(0);
    for (long long smooth = 0;; smooth = smooth ? smooth * 2 + 1 : 1) {
        std::array<long long, 256> freq = freqIn;
        if (smooth > 0)
            for (int s : present) freq[s] += smooth;

        std::vector<HuffNode> nodes;
        nodes.reserve(2 * present.size());
        long long serial = 0;
        // Hand-rolled smallest-two selection (<=256 symbols, called once per
        // frame per table — plenty fast, and fully deterministic).
        std::vector<int> alive;
        for (int s : present) {
            HuffNode n;
            n.freq = freq[s];
            n.symbol = s;
            n.minSymbol = s;
            n.serial = serial++;
            nodes.push_back(n);
            alive.push_back(int(nodes.size()) - 1);
        }
        auto takeMin = [&]() {
            int best = 0;
            for (size_t i = 1; i < alive.size(); ++i) {
                const HuffNode& a = nodes[alive[i]];
                const HuffNode& b = nodes[alive[best]];
                if (a.freq < b.freq ||
                    (a.freq == b.freq &&
                     (a.minSymbol < b.minSymbol ||
                      (a.minSymbol == b.minSymbol && a.serial < b.serial))))
                    best = int(i);
            }
            int idx = alive[best];
            alive.erase(alive.begin() + best);
            return idx;
        };
        while (alive.size() > 1) {
            int l = takeMin(), r = takeMin();
            HuffNode n;
            n.freq = nodes[l].freq + nodes[r].freq;
            n.left = l;
            n.right = r;
            n.minSymbol = std::min(nodes[l].minSymbol, nodes[r].minSymbol);
            n.serial = serial++;
            nodes.push_back(n);
            alive.push_back(int(nodes.size()) - 1);
        }
        int root = alive[0];
        lengths.fill(0);
        int maxLen = 0;
        std::vector<std::pair<int, int>> stack{{root, 0}};
        while (!stack.empty()) {
            auto [idx, depth] = stack.back();
            stack.pop_back();
            const HuffNode& n = nodes[idx];
            if (n.symbol >= 0) {
                lengths[n.symbol] = depth;
                maxLen = std::max(maxLen, depth);
            } else {
                stack.push_back({n.left, depth + 1});
                stack.push_back({n.right, depth + 1});
            }
        }
        if (maxLen <= 16) break;
        if (smooth > (1 << 20)) break; // extremely defensive; smoothing converges first
    }

    // Canonical codes sorted by (length, symbol).
    std::vector<int> order = present;
    std::sort(order.begin(), order.end(), [&](int a, int b) {
        if (lengths[a] != lengths[b]) return lengths[a] < lengths[b];
        return a < b;
    });
    tab.counts.fill(0);
    uint32_t code = 0;
    int prevLen = 0;
    for (int s : order) {
        int len = lengths[s];
        if (len <= 0 || len > 16) len = 16;
        code <<= (len - prevLen);
        tab.code[s] = code;
        tab.len[s] = uint8_t(len);
        tab.counts[len - 1]++;
        tab.symbols.push_back(uint8_t(s));
        ++code;
        prevLen = len;
    }
    return tab;
}

inline int categoryOf(int v) {
    int a = std::abs(v), c = 0;
    while (a) {
        ++c;
        a >>= 1;
    }
    return c;
}
inline uint32_t coeffBits(int v, int cat) {
    int bits = v >= 0 ? v : v - 1;
    return uint32_t(bits & ((1 << cat) - 1));
}

struct Block {
    uint8_t comp = 0; // 0=Y, 1=Cb, 2=Cr (DC prediction is per component)
    std::array<short, 64> c{};
};

const double* cosTable() {
    static const std::array<std::array<double, 8>, 8> table = [] {
        std::array<std::array<double, 8>, 8> t{};
        const double pi = 3.14159265358979323846;
        for (int u = 0; u < 8; ++u)
            for (int x = 0; x < 8; ++x)
                t[u][x] = std::cos((2 * x + 1) * u * pi / 16.0);
        return t;
    }();
    return &table[0][0];
}

// FDCT + quantization of one level-shifted 8x8 block (row-major samples).
void fdctQuantize(const double samples[64], const uint8_t quant[64], short out[64]) {
    const double* C = cosTable();
    double tmp[64];
    for (int y = 0; y < 8; ++y) {
        for (int u = 0; u < 8; ++u) {
            double s = 0;
            for (int x = 0; x < 8; ++x) s += samples[y * 8 + x] * C[u * 8 + x];
            tmp[y * 8 + u] = s;
        }
    }
    const double cu[8] = {0.7071067811865476, 1, 1, 1, 1, 1, 1, 1};
    for (int x = 0; x < 8; ++x) {
        for (int v = 0; v < 8; ++v) {
            double s = 0;
            for (int y = 0; y < 8; ++y) s += tmp[y * 8 + x] * C[v * 8 + y];
            double f = 0.25 * cu[v] * cu[x] * s;
            double q = f / double(quant[v * 8 + x]);
            long r = std::lround(q);
            out[v * 8 + x] = short(std::min(2047L, std::max(-2047L, r)));
        }
    }
}

} // namespace

std::vector<uint8_t> encodeJpegRGB(const Frame& frame, int quality) {
    std::vector<uint8_t> out;
    if (frame.empty()) return out;
    quality = std::min(100, std::max(1, quality));
    const int scale = quality < 50 ? 5000 / quality : 200 - quality * 2;
    uint8_t quantLum[64], quantChr[64];
    for (int i = 0; i < 64; ++i) {
        quantLum[i] = uint8_t(std::min(255, std::max(1, (int(kQuantLum[i]) * scale + 50) / 100)));
        quantChr[i] = uint8_t(std::min(255, std::max(1, (int(kQuantChr[i]) * scale + 50) / 100)));
    }

    const int w = frame.w, h = frame.h;
    const int pw = ((w + 15) / 16) * 16;
    const int ph = ((h + 15) / 16) * 16;
    auto rgbAt = [&](int x, int y) -> const uint8_t* {
        x = std::min(w - 1, std::max(0, x));
        y = std::min(h - 1, std::max(0, y));
        return &frame.rgb[size_t(y * w + x) * 3];
    };
    auto yAt = [&](int x, int y) {
        const uint8_t* p = rgbAt(x, y);
        return 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2];
    };
    auto chromaAt = [&](int comp, int x, int y) {
        const uint8_t* p = rgbAt(x, y);
        return comp == 1 ? 128.0 - 0.168736 * p[0] - 0.331264 * p[1] + 0.5 * p[2]
                         : 128.0 + 0.5 * p[0] - 0.418688 * p[1] - 0.081312 * p[2];
    };

    // Pass 1: FDCT + quantization for every block, in MCU scan order.
    std::vector<Block> blocks;
    blocks.reserve(size_t(pw / 16) * size_t(ph / 16) * 6);
    double samples[64];
    for (int my = 0; my < ph; my += 16) {
        for (int mx = 0; mx < pw; mx += 16) {
            const int yOff[4][2] = {{0, 0}, {8, 0}, {0, 8}, {8, 8}};
            for (auto& off : yOff) {
                for (int by = 0; by < 8; ++by)
                    for (int bx = 0; bx < 8; ++bx)
                        samples[by * 8 + bx] = clamp255(yAt(mx + off[0] + bx, my + off[1] + by)) - 128.0;
                Block b;
                b.comp = 0;
                fdctQuantize(samples, quantLum, b.c.data());
                blocks.push_back(b);
            }
            for (int comp = 1; comp <= 2; ++comp) {
                for (int by = 0; by < 8; ++by) {
                    for (int bx = 0; bx < 8; ++bx) {
                        int x0 = mx + bx * 2, y0 = my + by * 2;
                        double avg = (chromaAt(comp, x0, y0) + chromaAt(comp, x0 + 1, y0) +
                                      chromaAt(comp, x0, y0 + 1) + chromaAt(comp, x0 + 1, y0 + 1)) * 0.25;
                        samples[by * 8 + bx] = clamp255(avg) - 128.0;
                    }
                }
                Block b;
                b.comp = uint8_t(comp);
                fdctQuantize(samples, quantChr, b.c.data());
                blocks.push_back(b);
            }
        }
    }

    // Symbol traversal shared by frequency counting and encoding. The
    // callback receives (dcCategory, dcDiff, acSymbol, acValue, acSize) per
    // symbol in scan order, with per-component DC prediction.
    auto traverse = [&](auto&& onSymbol) {
        int prevDC[3] = {0, 0, 0};
        for (const Block& b : blocks) {
            int diff = int(b.c[0]) - prevDC[b.comp];
            prevDC[b.comp] = b.c[0];
            int dcCat = categoryOf(diff);
            onSymbol(dcCat, diff, -1, 0, 0);
            int run = 0;
            for (int i = 1; i < 64; ++i) {
                int coef = b.c[kZigzag[i]];
                if (coef == 0) {
                    ++run;
                    continue;
                }
                while (run > 15) {
                    onSymbol(-1, 0, 0xF0, 0, 0); // ZRL
                    run -= 16;
                }
                int sz = categoryOf(coef);
                onSymbol(-1, 0, (run << 4) | sz, coef, sz);
                run = 0;
            }
            if (run > 0) onSymbol(-1, 0, 0x00, 0, 0); // EOB
        }
    };

    std::array<long long, 256> dcFreq{};
    std::array<long long, 256> acFreq{};
    dcFreq.fill(0);
    acFreq.fill(0);
    traverse([&](int dcCat, int, int acSym, int, int) {
        if (dcCat >= 0) dcFreq[dcCat]++;
        else acFreq[acSym]++;
    });
    HuffTable dcTab = buildHuffman(dcFreq);
    HuffTable acTab = buildHuffman(acFreq);

    // Headers.
    putMarker(out, 0xD8); // SOI
    putMarker(out, 0xE0); // APP0 JFIF
    put16(out, 16);
    const char jfif[] = "JFIF";
    out.insert(out.end(), jfif, jfif + 4);
    out.push_back(0);
    out.push_back(1); out.push_back(2); // version 1.02
    out.push_back(0);                   // density units: none
    put16(out, 1); put16(out, 1);       // X/Y density
    out.push_back(0); out.push_back(0); // thumbnails

    auto writeDqt = [&](int id, const uint8_t quant[64]) {
        putMarker(out, 0xDB);
        put16(out, 67);
        out.push_back(uint8_t(id));
        for (int i = 0; i < 64; ++i) out.push_back(quant[kZigzag[i]]);
    };
    writeDqt(0, quantLum);
    writeDqt(1, quantChr);

    putMarker(out, 0xC0); // SOF0 baseline
    put16(out, 8 + 3 * 3);
    out.push_back(8);
    put16(out, uint32_t(h));
    put16(out, uint32_t(w));
    out.push_back(3);
    out.push_back(1); out.push_back(0x22); out.push_back(0); // Y: 2x2, quant table 0
    out.push_back(2); out.push_back(0x11); out.push_back(1); // Cb: 1x1, quant table 1
    out.push_back(3); out.push_back(0x11); out.push_back(1); // Cr: 1x1, quant table 1

    auto writeDht = [&](int cls, int id, const HuffTable& tab) {
        putMarker(out, 0xC4);
        put16(out, uint32_t(2 + 1 + 16 + tab.symbols.size()));
        out.push_back(uint8_t((cls << 4) | id));
        for (int c : tab.counts) out.push_back(uint8_t(c));
        out.insert(out.end(), tab.symbols.begin(), tab.symbols.end());
    };
    writeDht(0, 0, dcTab);
    writeDht(1, 0, acTab);

    putMarker(out, 0xDA); // SOS
    put16(out, 6 + 2 * 3);
    out.push_back(3);
    out.push_back(1); out.push_back(0x00); // Y: DC table 0, AC table 0
    out.push_back(2); out.push_back(0x00);
    out.push_back(3); out.push_back(0x00);
    out.push_back(0);   // Ss
    out.push_back(63);  // Se
    out.push_back(0);   // Ah/Al

    // Pass 2: entropy coding.
    BitWriter bw(out);
    traverse([&](int dcCat, int dcDiff, int acSym, int acVal, int acSize) {
        if (dcCat >= 0) {
            bw.put(dcTab.code[dcCat], dcTab.len[dcCat]);
            if (dcCat > 0) bw.put(coeffBits(dcDiff, dcCat), dcCat);
        } else {
            bw.put(acTab.code[acSym], acTab.len[acSym]);
            if (acSize > 0) bw.put(coeffBits(acVal, acSize), acSize);
        }
    });
    bw.flush();
    putMarker(out, 0xD9); // EOI
    return out;
}
