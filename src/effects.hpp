#pragma once

#include <cstdint>
#include <vector>

#include "frame.hpp"
#include "params.hpp"
#include "rng.hpp"

// Spatial glitch effects, applied in-place on a frame owned by the pipeline.
//
// Central idea from the README — "особенно черные пиксели особенно в центре":
// every pixel gets a weight
//     w = centreWeight(x,y) * darknessWeight(luminance)
// where centreWeight is a radial falloff around the frame centre and
// darknessWeight = 0.06 + 0.94 * (1 - luminance)^blackBoost, so near-black
// pixels are hit hardest. Displacement, tearing, block corruption and noise
// all sample their probability from this weight map.
//
// `burst` (0..1, from TemporalPlayer) temporarily multiplies intensity and
// enlarges pixelation/tearing for a short, punchy glitch spike.
class Effects {
public:
    explicit Effects(uint64_t seed) : rng_(seed) {}

    void apply(Frame& frame, const Params& params, double burst, int64_t tick);

    // Force a vertical tear on the next apply() call (used for loud audio
    // beats). Consumed by apply().
    void triggerVerticalTear() { verticalTearQueued_ = true; }

private:
    void ensureCenterMap(int w, int h, double focus);

    FastRNG rng_;
    bool verticalTearQueued_ = false;
    std::vector<float> centerW_; // cached per (w,h,focus)
    int centerMapW_ = 0, centerMapH_ = 0;
    double centerFocus_ = -1.0;
};
