#pragma once

#include <cstdint>
#include <mutex>

#include "params.hpp"
#include "ring_buffer.hpp"
#include "rng.hpp"

// Temporal player: walks a playhead through the ring buffer at (mostly)
// 1 frame per tick, `bufferSeconds` behind the writer. Random events change
// the walk: freeze (speed 0), slow motion, fast-forward, or instant jumps
// forward/back inside the buffer. This is the "рывки и замедления" part.
//
// All durations are in ticks (= output frames). Thread-safe: the pipeline
// calls next() once per tick, the GUI may call force*() any time.
class TemporalPlayer {
public:
    explicit TemporalPlayer(uint64_t seed) : rng_(seed) {}

    // Advances the playhead by one tick and returns the sequence number to
    // display, or false when there is nothing to show yet (still filling
    // the latency buffer, or caught up with the writer).
    bool next(const RingBuffer& ring, const Params& params, int fps, bool sourceEof,
              int64_t& outSeq);

    // True when started, source is at EOF and the playhead passed the last frame.
    bool exhausted(const RingBuffer& ring, bool sourceEof) const;

    void forceFreeze(int ticks);
    void forceJump(int frames); // negative = back inside the buffer
    void forceBurst(int ticks);

    double burstEnvelope() const; // 1.0 right after a burst, decaying to 0
    double bufferedFrames(const RingBuffer& ring) const; // writer ahead of playhead
    bool started() const;

private:
    mutable std::mutex mutex_;
    FastRNG rng_;
    double playhead_ = 0.0;
    bool started_ = false;
    int eventTicksLeft_ = 0;
    double eventSpeed_ = 1.0;
    int burstTicksLeft_ = 0;
    int burstTicksTotal_ = 0;
};
