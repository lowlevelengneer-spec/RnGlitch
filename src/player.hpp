#pragma once

#include <cstdint>
#include <mutex>

#include "params.hpp"
#include "ring_buffer.hpp"
#include "rng.hpp"

// Temporal player: walks a playhead through the ring buffer at (mostly)
// 1 frame per tick. Two regimes share this class:
//
//  * near-live (default for camera/demo): the playhead hugs the live edge
//    (~3 frames behind the writer, i.e. ~0.1s at 30fps — no noticeable
//    call latency) while motion is broken by ALTERNATING phases: slow
//    (0.25–0.65x, brief freezes, occasional "chew" replays of a short old
//    segment; size set by Params::chewAmplitude, share of slow phases by
//    Params::chewFrequency) followed by fast
//    catch-up (1.5–2.4x, frames dropped) that resyncs to the live edge.
//    A hard cap on the accumulated lag prevents slow phases from turning
//    into seconds of delay.
//  * buffered (`nearLive == false`): the playhead trails the writer by
//    `bufferSeconds` and random events freeze / slow / speed up / jump
//    inside that window, at the cost of the buffer latency.
//
// This is the "рывки и замедления" part.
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
    // Queue a "chew" event: jump back to a short segment of already-shown
    // frames and replay it several times (size from Params::chewAmplitude
    // at start time), then let the fast phase resync.
    void forceChew();
    // Queue a styled chew: replay speed multiplier (>1 = snappier, finishes
    // sooner) and amplitude scale (0..1 shrink of the segment/passes).
    // Used by audio beats so the chew fits inside one beat interval.
    void forceChewStyled(double speedMul, double ampScale);

    double burstEnvelope() const; // 1.0 right after a burst, decaying to 0
    double bufferedFrames(const RingBuffer& ring) const; // writer ahead of playhead
    double currentSpeed() const; // playback speed of the most recent tick (1.0 = normal)
    bool chewing() const;        // a chew replay is in progress
    int64_t chewCount() const;   // total chews started (automatic + manual)
    bool started() const;

private:
    // Sets up a chew segment ending at the last emitted frame, sized by
    // params.chewAmplitude (0 disables chewing entirely). Caller must
    // hold mutex_. Returns false when no usable old segment is available.
    bool startChewLocked(const RingBuffer& ring, const Params& params, int fps);
    mutable std::mutex mutex_;
    FastRNG rng_;
    double playhead_ = 0.0;
    bool started_ = false;
    int eventTicksLeft_ = 0;
    double eventSpeed_ = 1.0;
    int burstTicksLeft_ = 0;
    int burstTicksTotal_ = 0;
    double lastSpeed_ = 1.0;
    bool nextPhaseFast_ = false; // near-live alternation: slow phase, then fast, then slow...
    // Chew state: replay [chewStartSeq_, chewStartSeq_+chewSegmentLen_) for
    // chewRepeatsLeft_ passes (counting the pass in progress).
    bool chewQueued_ = false;
    int64_t chewCount_ = 0;
    int chewRepeatsLeft_ = 0;
    double chewPassTicksLeft_ = 0.0; // in frames; decremented by chewSpeed_
    double chewSpeed_ = 1.0;         // replay speed of the active chew
    double chewSpeedPending_ = 1.25; // style for the next queued chew
    double chewAmpScalePending_ = 1.0;
    int chewSegmentLen_ = 0;
    int64_t chewStartSeq_ = 0;
};
