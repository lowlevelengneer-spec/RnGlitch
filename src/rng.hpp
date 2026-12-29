#pragma once

#include <cstdint>

// Fast deterministic PRNG (xorshift64*) used by the effects/player instead of
// std::rand / <random> engines: cheap per-pixel and reproducible from a seed.
class FastRNG {
public:
    explicit FastRNG(uint64_t seed = 1) { reseed(seed); }

    void reseed(uint64_t seed) {
        // splitmix64 finalizer to diffuse the seed into the state.
        uint64_t z = seed + 0x9E3779B97F4A7C15ULL;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        state_ = z ^ (z >> 31);
        if (state_ == 0) state_ = 0x2545F4914F6CDD1DULL;
    }

    uint64_t next() {
        uint64_t x = state_;
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        state_ = x;
        return x * 0x2545F4914F6CDD1DULL;
    }

    // Uniform double in [0, 1).
    double nextFloat() { return double(next() >> 11) * (1.0 / 9007199254740992.0); }

    // Uniform integer in [0, n). n must be > 0.
    int nextInt(int n) { return int(next() % uint64_t(n)); }

    // Uniform integer in [lo, hi], inclusive.
    int rangeInt(int lo, int hi) { return lo + nextInt(hi - lo + 1); }

private:
    uint64_t state_ = 1;
};
