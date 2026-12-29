#include "effects.hpp"

#include <algorithm>
#include <cmath>

namespace {

inline float luminance01(const uint8_t* p) {
    // Rec.601 luma, integer-ish (fast enough and monotonic in brightness).
    return float(299 * p[0] + 587 * p[1] + 114 * p[2]) / 255000.0f;
}

inline uint8_t clampU8(int v) { return uint8_t(std::min(255, std::max(0, v))); }

} // namespace

void Effects::ensureCenterMap(int w, int h, double focus) {
    if (w == centerMapW_ && h == centerMapH_ && std::abs(focus - centerFocus_) < 0.001) return;
    centerMapW_ = w;
    centerMapH_ = h;
    centerFocus_ = focus;
    centerW_.assign(size_t(w) * size_t(h), 1.0f);
    if (focus <= 0.001) return;
    const double cx = (w - 1) / 2.0, cy = (h - 1) / 2.0;
    for (int y = 0; y < h; ++y) {
        double dy = (y - cy) / std::max(1.0, cy);
        for (int x = 0; x < w; ++x) {
            double dx = (x - cx) / std::max(1.0, cx);
            double r2 = dx * dx + dy * dy; // 0 at centre, ~1 at edges, ~2 at corners
            centerW_[size_t(y * w + x)] = float(std::exp(-r2 * focus));
        }
    }
}

void Effects::apply(Frame& frame, const Params& p, double burst, int64_t tick) {
    if (frame.empty() || !p.enabled || p.intensity <= 0.001) return;
    const int w = frame.w, h = frame.h;
    const double effIntensity = std::min(3.0, p.intensity * (1.0 + 1.5 * burst));

    // Snapshot: several passes read the pre-glitch image while writing the frame.
    std::vector<uint8_t> src = frame.rgb;

    // ---- per-pixel weight map: darkness^blackBoost * radial centre falloff
    ensureCenterMap(w, h, p.centerFocus);
    std::vector<float> weight(size_t(w) * size_t(h));
    for (size_t i = 0; i < weight.size(); ++i) {
        float dark = 1.0f - luminance01(&src[i * 3]);
        float darkW = p.blackBoost <= 0.01f ? 1.0f : std::pow(dark, float(p.blackBoost));
        darkW = 0.06f + 0.94f * darkW; // floor: bright areas glitch a little, black a lot
        weight[i] = centerW_[i] * darkW;
    }

    // ---- pixelate (mosaic): block colour sampled from the block centre
    int block = p.pixelate;
    if (block >= 2) {
        int bs = block + (burst > 0.05 ? int(block * burst) : 0);
        bs = std::max(2, bs);
        for (int by = 0; by < h; by += bs) {
            int sy = std::min(h - 1, by + bs / 2);
            for (int bx = 0; bx < w; bx += bs) {
                int sx = std::min(w - 1, bx + bs / 2);
                const uint8_t* s = &src[size_t(sy * w + sx) * 3];
                for (int y = by; y < std::min(h, by + bs); ++y) {
                    uint8_t* row = &frame.rgb[size_t(y * w + bx) * 3];
                    for (int x = bx; x < std::min(w, bx + bs); ++x) {
                        row[size_t(x - bx) * 3 + 0] = s[0];
                        row[size_t(x - bx) * 3 + 1] = s[1];
                        row[size_t(x - bx) * 3 + 2] = s[2];
                    }
                }
            }
        }
        src = frame.rgb; // following passes tear the pixelated image, not the clean one
    }

    // ---- weighted pixel displacement: dark centre pixels get ripped sideways
    {
        const float probScale = float(std::min(2.0, effIntensity) * 0.22);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                size_t i = size_t(y * w + x);
                if (rng_.nextFloat() < weight[i] * probScale) {
                    int dx = rng_.rangeInt(-10, 10);
                    int dy = rng_.rangeInt(-2, 2);
                    int sx = ((x + dx) % w + w) % w;
                    int sy = std::min(h - 1, std::max(0, y + dy));
                    const uint8_t* s = &src[size_t(sy * w + sx) * 3];
                    uint8_t* d = &frame.rgb[i * 3];
                    d[0] = s[0];
                    d[1] = s[1];
                    d[2] = s[2];
                }
            }
        }
    }

    // ---- tear: horizontal bands shifted sideways, band positions sampled by
    //      accumulated per-row weight (dark, central rows tear most)
    if (p.tear > 0.001) {
        std::vector<double> rowW(h, 0.0);
        for (int y = 0; y < h; ++y) {
            double sum = 0.0;
            const float* wr = &weight[size_t(y * w)];
            for (int x = 0; x < w; ++x) sum += wr[x];
            rowW[y] = sum + 1e-6;
        }
        std::vector<double> cum(h);
        double tot = 0.0;
        for (int y = 0; y < h; ++y) {
            tot += rowW[y];
            cum[y] = tot;
        }
        auto pickRow = [&]() {
            double t = rng_.nextFloat() * tot;
            int lo = 0, hi = h - 1;
            while (lo < hi) {
                int mid = (lo + hi) / 2;
                if (cum[mid] < t) lo = mid + 1; else hi = mid;
            }
            return lo;
        };
        int bands = int(std::round(p.tear * effIntensity * 4.0)) + (burst > 0.3 ? 2 : 0);
        bands = std::min(8, std::max(1, bands));
        for (int b = 0; b < bands; ++b) {
            int cy = pickRow();
            int bh = rng_.rangeInt(4, 28) + int(burst * 20);
            int y0 = std::max(0, cy - bh / 2);
            int y1 = std::min(h, y0 + bh);
            int shift = int((4 + rng_.nextFloat() * 36) * (0.3 + p.tear) *
                            (0.4 + 0.6 * std::min(1.5, effIntensity)));
            shift = std::min(std::max(1, shift), std::max(1, w / 3));
            if (rng_.nextFloat() < 0.5) shift = -shift;
            for (int y = y0; y < y1; ++y) {
                const uint8_t* srow = &src[size_t(y * w) * 3];
                uint8_t* drow = &frame.rgb[size_t(y * w) * 3];
                for (int x = 0; x < w; ++x) {
                    int sx = ((x + shift) % w + w) % w;
                    drow[size_t(x) * 3 + 0] = srow[size_t(sx) * 3 + 0];
                    drow[size_t(x) * 3 + 1] = srow[size_t(sx) * 3 + 1];
                    drow[size_t(x) * 3 + 2] = srow[size_t(sx) * 3 + 2];
                }
            }
        }
    }

    // ---- vertical tear: rare vertical slices shifted up/down (the classic
    //      "signal slipped sideways" glitch, rotated 90°). Bands are picked
    //      by accumulated per-column weight (dark, central columns first),
    //      and the shift is gated per pixel by the same weight map, so the
    //      tear bites hardest into the dark centre. Base rate is low
    //      (~verticalTear * 1.2% of frames) and bursts/forced triggers
    //      (audio beats) make it fire more often.
    {
        const bool forced = verticalTearQueued_;
        verticalTearQueued_ = false;
        double prob = p.verticalTear * 0.012 + (burst > 0.5 ? burst * 0.08 : 0.0);
        if (forced || (p.verticalTear > 0.001 && rng_.nextFloat() < prob)) {
            // Column weights -> cumulative distribution for band picking.
            std::vector<double> colW(w, 0.0);
            for (int x = 0; x < w; ++x) {
                double sum = 0.0;
                for (int y = 0; y < h; ++y) sum += weight[size_t(y * w + x)];
                colW[x] = sum + 1e-6;
            }
            std::vector<double> cum(w);
            double tot = 0.0;
            for (int x = 0; x < w; ++x) {
                tot += colW[x];
                cum[x] = tot;
            }
            auto pickCol = [&]() {
                double t = rng_.nextFloat() * tot;
                int lo = 0, hi = w - 1;
                while (lo < hi) {
                    int mid = (lo + hi) / 2;
                    if (cum[mid] < t) lo = mid + 1; else hi = mid;
                }
                return lo;
            };
            int bands = 1;
            if (rng_.nextFloat() < p.verticalTear * 0.6) ++bands;
            if (burst > 0.3 || forced) ++bands;
            bands = std::min(3, bands);
            for (int b = 0; b < bands; ++b) {
                int cx = pickCol();
                int bw = rng_.rangeInt(3, 36) + int(burst * 16);
                int x0 = std::max(0, cx - bw / 2);
                int x1 = std::min(w, x0 + bw);
                int dy = int((6 + rng_.nextFloat() * 90) * (0.3 + p.verticalTear));
                dy = std::min(std::max(2, dy), std::max(2, h / 2));
                if (rng_.nextFloat() < 0.5) dy = -dy;
                for (int x = x0; x < x1; ++x) {
                    for (int y = 0; y < h; ++y) {
                        size_t i = size_t(y * w + x);
                        if (rng_.nextFloat() < 0.15f + 0.85f * weight[i]) {
                            int sy = ((y + dy) % h + h) % h; // wrap: slice rolls
                            const uint8_t* s = &src[size_t(sy * w + x) * 3];
                            uint8_t* d = &frame.rgb[i * 3];
                            d[0] = s[0]; d[1] = s[1]; d[2] = s[2];
                        }
                    }
                }
            }
        }
    }

    // ---- block corruption: invert / channel-roll / solid-fill / block-copy /
    //      row-shuffle, probability from the block's mean weight
    {
        const int bs = burst > 0.3 ? 24 : 16;
        const float kProb = float(std::min(2.0, effIntensity) * 0.38);
        for (int by = 0; by < h; by += bs) {
            for (int bx = 0; bx < w; bx += bs) {
                int bw = std::min(bs, w - bx), bh = std::min(bs, h - by);
                // Sample the weight map at a few points inside the block.
                float meanW = 0.0f;
                const int probes[5][2] = {{0, 0}, {bw - 1, 0}, {0, bh - 1}, {bw - 1, bh - 1}, {bw / 2, bh / 2}};
                for (auto& pr : probes) meanW += weight[size_t((by + pr[1]) * w + bx + pr[0])];
                meanW /= 5.0f;
                if (rng_.nextFloat() >= meanW * kProb) continue;

                int action = rng_.nextInt(5);
                if (action == 0) { // invert
                    for (int y = by; y < by + bh; ++y)
                        for (int x = bx; x < bx + bw; ++x) {
                            uint8_t* d = &frame.rgb[size_t(y * w + x) * 3];
                            d[0] = uint8_t(255 - d[0]); d[1] = uint8_t(255 - d[1]); d[2] = uint8_t(255 - d[2]);
                        }
                } else if (action == 1) { // channel roll
                    for (int y = by; y < by + bh; ++y)
                        for (int x = bx; x < bx + bw; ++x) {
                            uint8_t* d = &frame.rgb[size_t(y * w + x) * 3];
                            uint8_t r = d[0];
                            d[0] = d[1]; d[1] = d[2]; d[2] = r;
                        }
                } else if (action == 2) { // solid random colour
                    uint8_t c[3];
                    for (int cch = 0; cch < 3; ++cch) c[cch] = uint8_t(rng_.nextInt(256));
                    for (int y = by; y < by + bh; ++y)
                        for (int x = bx; x < bx + bw; ++x) {
                            uint8_t* d = &frame.rgb[size_t(y * w + x) * 3];
                            d[0] = c[0]; d[1] = c[1]; d[2] = c[2];
                        }
                } else if (action == 3) { // copy another block (datamosh flavour)
                    int ox = rng_.nextInt(std::max(1, w - bw + 1));
                    int oy = rng_.nextInt(std::max(1, h - bh + 1));
                    for (int y = 0; y < bh; ++y)
                        for (int x = 0; x < bw; ++x) {
                            const uint8_t* s = &src[size_t((oy + y) * w + ox + x) * 3];
                            uint8_t* d = &frame.rgb[size_t((by + y) * w + bx + x) * 3];
                            d[0] = s[0]; d[1] = s[1]; d[2] = s[2];
                        }
                } else { // cyclic row shuffle inside the block
                    int sh = rng_.rangeInt(1, std::max(1, bh - 1));
                    for (int y = 0; y < bh; ++y) {
                        int sy = by + (y + sh) % bh;
                        const uint8_t* s = &src[size_t(sy * w + bx) * 3];
                        uint8_t* d = &frame.rgb[size_t((by + y) * w + bx) * 3];
                        for (int x = 0; x < bw; ++x) {
                            d[size_t(x) * 3 + 0] = s[size_t(x) * 3 + 0];
                            d[size_t(x) * 3 + 1] = s[size_t(x) * 3 + 1];
                            d[size_t(x) * 3 + 2] = s[size_t(x) * 3 + 2];
                        }
                    }
                }
            }
        }
    }

    // ---- RGB split: R and B channels pulled apart horizontally
    int split = p.rgbSplit + (burst > 0.05 ? int(burst * 10 * std::min(1.5, effIntensity)) : 0);
    if (split > 0) {
        split = std::min(split, w / 2);
        // Source for the split: the snapshot, so R and B don't chase each
        // other's writes.
        const std::vector<uint8_t>& prev = src;
        for (int y = 0; y < h; ++y) {
            const uint8_t* srow = &prev[size_t(y * w) * 3];
            uint8_t* drow = &frame.rgb[size_t(y * w) * 3];
            for (int x = 0; x < w; ++x) {
                int xr = std::min(w - 1, x + split);
                int xb = std::max(0, x - split);
                drow[size_t(x) * 3 + 0] = srow[size_t(xr) * 3 + 0];
                // G stays
                drow[size_t(x) * 3 + 2] = srow[size_t(xb) * 3 + 2];
            }
        }
    }

    // ---- rolling dark band, shifted a few px (rolling-shutter tear)
    {
        int bandH = std::max(2, h / 12);
        int period = h + bandH;
        int yBand = int((tick * 3) % period) - bandH;
        for (int y = std::max(0, yBand); y < std::min(h, yBand + bandH); ++y) {
            const uint8_t* srow = &src[size_t(y * w) * 3];
            uint8_t* drow = &frame.rgb[size_t(y * w) * 3];
            for (int x = 0; x < w; ++x) {
                int sx = std::min(w - 1, x + 6);
                drow[size_t(x) * 3 + 0] = uint8_t(srow[size_t(sx) * 3 + 0] * 0.45f);
                drow[size_t(x) * 3 + 1] = uint8_t(srow[size_t(sx) * 3 + 1] * 0.45f);
                drow[size_t(x) * 3 + 2] = uint8_t(srow[size_t(sx) * 3 + 2] * 0.45f);
            }
        }
    }

    // ---- weighted noise: dark centre pixels sparkle hardest
    if (p.noise > 0.001) {
        const float density = float(p.noise * std::min(2.0, effIntensity) * 0.5);
        for (size_t i = 0; i < weight.size(); ++i) {
            if (rng_.nextFloat() < weight[i] * density) {
                uint8_t* d = &frame.rgb[i * 3];
                int ch = rng_.nextInt(3);
                int delta = rng_.nextInt(255) - 127;
                d[ch] = clampU8(int(d[ch]) + delta);
                if (rng_.nextFloat() < 0.3) d[rng_.nextInt(3)] = uint8_t(rng_.nextInt(256));
            }
        }
    }
}
