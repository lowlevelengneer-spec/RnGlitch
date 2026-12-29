#include "player.hpp"

#include <algorithm>
#include <cmath>

namespace {

// Near-live target lag in frames: ~0.1s of video, clamped to [1, 4] frames.
inline double nearLiveTargetLag(int fps) {
    return std::min(4.0, std::max(1.0, double(fps) * 0.1));
}

} // namespace

bool TemporalPlayer::next(const RingBuffer& ring, const Params& params, int fps,
                          bool sourceEof, int64_t& outSeq) {
    std::lock_guard<std::mutex> lk(mutex_);
    const int64_t avail = ring.nextSeq();
    const int64_t oldest = ring.oldestSeq();
    const double targetLag =
        params.nearLive ? nearLiveTargetLag(fps) : std::max(1.0, params.bufferSeconds * double(fps));
    const double latency = targetLag;

    if (!started_) {
        if (avail < latency && !sourceEof) return false; // still filling the buffer
        playhead_ = sourceEof && avail <= latency
                        ? double(oldest)
                        : std::max(double(oldest), double(avail) - latency);
        started_ = true;
    }

    if (burstTicksLeft_ > 0) --burstTicksLeft_;

    double speed = 1.0;
    if (params.nearLive && fps > 0) {
        // --- near-live: hug the live edge, break the motion by alternating
        // slow phases with fast catch-up phases that drop frames to resync.
        const double maxLag = targetLag + std::max(4.0, double(fps) * 0.75);
        if (chewQueued_) {
            chewQueued_ = false;
            startChewLocked(ring, params, fps);
        }
        double lag = double(avail) - playhead_;
        if (!sourceEof && lag > maxLag && chewRepeatsLeft_ <= 0) {
            // A slow/freeze phase accumulated too much delay: resync now.
            // (An active chew is exempt: it ends soon and the fast phase
            // that follows resyncs by dropping frames.)
            playhead_ = std::max(double(oldest), double(avail) - targetLag);
            eventTicksLeft_ = 0;
            nextPhaseFast_ = false;
            lag = double(avail) - playhead_;
        }
        bool chewingThisTick = false;
        if (chewRepeatsLeft_ > 0) {
            if (chewPassTicksLeft_ <= 0) {
                // Previous pass finished on the last tick: restart the
                // segment for the next pass, or end the chew.
                --chewRepeatsLeft_;
                if (chewRepeatsLeft_ > 0) {
                    playhead_ = double(chewStartSeq_);
                    chewPassTicksLeft_ = chewSegmentLen_;
                }
            }
            if (chewRepeatsLeft_ > 0) {
                speed = chewSpeed_; // styled chews replay faster (1.25-1.5x)
                chewPassTicksLeft_ -= chewSpeed_;
                chewingThisTick = true;
            }
        }
        if (chewingThisTick) {
            // Replaying an old segment at normal speed; the fast phase
            // after the chew resyncs to the live edge.
        } else if (eventTicksLeft_ > 0) {
            speed = eventSpeed_;
            --eventTicksLeft_;
        } else if (nextPhaseFast_ && lag > targetLag + 2.0 && !sourceEof) {
            // Deterministic fast catch-up after a slow phase / chew. This
            // does not depend on the random roll below, so resync also
            // works with jerkiness=0 (e.g. audio mode, where jerks must
            // come only from beats, never from the random phase roller).
            nextPhaseFast_ = false;
            eventSpeed_ = 1.9;
            double surplus = std::max(0.0, double(avail - int64_t(playhead_)) - targetLag);
            int ticks = int(surplus / std::max(0.1, eventSpeed_ - 1.0));
            eventTicksLeft_ =
                std::min(std::max(ticks, std::max(2, fps / 6)), std::max(3, fps * 3 / 2));
            speed = eventSpeed_;
            --eventTicksLeft_;
        } else if (params.jerkiness > 0.001) {
            double p = params.jerkiness * (burstTicksLeft_ > 0 ? 0.35 : 0.09);
            if (rng_.nextFloat() < p) {
                const bool fast = nextPhaseFast_;
                nextPhaseFast_ = !nextPhaseFast_;
                if (!fast) {
                    // chewFrequency 0..1 -> 0..45% of slow phases are chews;
                    // the rest split between brief freezes and slow motion.
                    const int chewShare = int(params.chewFrequency * 45.0);
                    const int freezeShare = std::max(0, 15 - chewShare / 3);
                    const int kind = rng_.nextInt(100);
                    if (kind < freezeShare) { // brief freeze
                        eventSpeed_ = 0.0;
                        eventTicksLeft_ =
                            std::max(2, int(fps * (0.12 + rng_.nextFloat() * 0.25)));
                    } else if (kind < freezeShare + chewShare) { // chew
                        chewQueued_ = true; // starts next tick at the then-current playhead
                        eventSpeed_ = 1.0;
                        eventTicksLeft_ = 0;
                    } else { // slow motion
                        eventSpeed_ = 0.25 + rng_.nextFloat() * 0.4;
                        eventTicksLeft_ =
                            std::max(3, int(fps * (0.3 + rng_.nextFloat() * 0.7)));
                    }
                } else { // fast catch-up: drop frames until back at the target lag
                    eventSpeed_ = 1.5 + rng_.nextFloat() * 0.9;
                    double surplus = std::max(0.0, double(avail - int64_t(playhead_)) - targetLag);
                    int ticks = int(surplus / std::max(0.1, eventSpeed_ - 1.0));
                    ticks = std::min(std::max(ticks, std::max(2, fps / 6)), std::max(3, fps * 3 / 2));
                    eventTicksLeft_ = ticks;
                }
                speed = eventSpeed_;
                if (eventTicksLeft_ > 0) --eventTicksLeft_;
            }
        }
        if (!chewingThisTick && eventTicksLeft_ <= 0 && speed == 1.0 && !sourceEof) {
            // Gentle resync without a phase: drift back toward the target lag.
            double l = double(avail) - playhead_;
            if (l > targetLag + 2.0) speed = std::min(2.0, 1.0 + (l - targetLag) * 0.08);
        }
    } else if (eventTicksLeft_ > 0) {
        speed = eventSpeed_;
        --eventTicksLeft_;
    } else if (params.jerkiness > 0.001 && fps > 0) {
        // Baseline: an event every few seconds. During a burst: much denser.
        double p = params.jerkiness * 0.010;
        if (burstTicksLeft_ > 0) p *= 4.0;
        if (rng_.nextFloat() < p) {
            int kind = rng_.nextInt(100);
            if (kind < 35) { // freeze frame
                eventSpeed_ = 0.0;
                eventTicksLeft_ = 3 + rng_.nextInt(std::max(1, fps / 2));
            } else if (kind < 65) { // slow motion
                eventSpeed_ = 0.15 + rng_.nextFloat() * 0.3;
                eventTicksLeft_ = int(fps * (0.5 + rng_.nextFloat()));
            } else if (kind < 80) { // fast-forward catch-up
                eventSpeed_ = 1.7 + rng_.nextFloat() * 0.8;
                eventTicksLeft_ = int(fps * (0.3 + rng_.nextFloat() * 0.7));
            } else if (kind < 90) { // jump forward (skipped frames)
                playhead_ += 5 + rng_.nextInt(std::max(1, fps * 2 / 3));
                eventSpeed_ = 1.0;
                eventTicksLeft_ = 2;
            } else { // jump back (replay: stutter)
                playhead_ -= 5 + rng_.nextInt(std::max(1, fps * 2 / 3));
                eventSpeed_ = 1.0;
                eventTicksLeft_ = 2;
            }
            speed = eventSpeed_;
            if (eventTicksLeft_ > 0) --eventTicksLeft_;
        }
    }

    lastSpeed_ = speed;

    if (playhead_ < double(oldest)) playhead_ = double(oldest); // writer overwrote us
    if (playhead_ >= double(avail)) return false;                // caught up

    outSeq = int64_t(std::floor(playhead_));
    if (outSeq < oldest) outSeq = oldest;
    if (outSeq >= avail) outSeq = avail - 1;
    playhead_ += speed;
    return true;
}

bool TemporalPlayer::exhausted(const RingBuffer& ring, bool sourceEof) const {
    std::lock_guard<std::mutex> lk(mutex_);
    return sourceEof && started_ && playhead_ >= double(ring.nextSeq());
}

void TemporalPlayer::forceFreeze(int ticks) {
    std::lock_guard<std::mutex> lk(mutex_);
    eventSpeed_ = 0.0;
    eventTicksLeft_ = std::max(1, ticks);
}

void TemporalPlayer::forceJump(int frames) {
    std::lock_guard<std::mutex> lk(mutex_);
    playhead_ += double(frames);
}

void TemporalPlayer::forceBurst(int ticks) {
    std::lock_guard<std::mutex> lk(mutex_);
    burstTicksLeft_ = std::max(1, ticks);
    burstTicksTotal_ = burstTicksLeft_;
}

void TemporalPlayer::forceChew() {
    std::lock_guard<std::mutex> lk(mutex_);
    chewSpeedPending_ = 1.25; // a touch snappier than realtime replay
    chewAmpScalePending_ = 1.0;
    chewQueued_ = true;
}

void TemporalPlayer::forceChewStyled(double speedMul, double ampScale) {
    std::lock_guard<std::mutex> lk(mutex_);
    chewSpeedPending_ = std::min(2.0, std::max(1.0, speedMul));
    chewAmpScalePending_ = std::min(1.0, std::max(0.1, ampScale));
    chewQueued_ = true;
}

bool TemporalPlayer::startChewLocked(const RingBuffer& ring, const Params& params, int fps) {
    // Segment ends at the last emitted frame; it must still be in the ring.
    // Amplitude 0..1 scales everything about the chew:
    //   segment length  ~ (0.10–0.24s) * (0.4 + 2.2*A), clamped to [2, 0.6s]
    //   replay passes   1 + A*3 (± random), clamped to [1, 4]
    //   total duration  capped at fps * (0.35 + 0.9*A) ticks
    // At the default A=0.5 that is a ~0.15–0.36s segment shown 2–3 times
    // (total <= ~0.8s); A=1 chews up to ~1.25s of old frames 4 times.
    const double amp = std::min(1.0, params.chewAmplitude * chewAmpScalePending_);
    if (amp <= 0.001 || fps <= 0) return false;
    const int64_t oldest = ring.oldestSeq();
    const int64_t endSeq = int64_t(std::floor(playhead_)) - 1;
    if (endSeq < oldest) return false;
    const double lenSec = (0.10 + rng_.nextFloat() * 0.14) * (0.4 + 2.2 * amp);
    int len = std::clamp(int(fps * lenSec), 2, std::max(2, int(fps * 0.6)));
    len = std::min(len, int(endSeq - oldest + 1));
    if (len < 2) return false;
    int passes = std::clamp(1 + int(amp * 3.0 + rng_.nextFloat() * 0.9), 1, 4);
    // Cap the total chew duration so the lag accumulated while replaying
    // stays bounded (an active chew is exempt from the hard resync, and
    // the fast phase that follows cleans up whatever lag remains).
    const int maxTicks = std::max(4, int(fps * (0.35 + 0.9 * amp)));
    while (passes > 1 && passes * len > maxTicks) --passes;
    if (passes * len > maxTicks) len = std::max(2, maxTicks / passes);
    chewSegmentLen_ = len;
    chewStartSeq_ = endSeq - len + 1;
    chewRepeatsLeft_ = passes;
    chewPassTicksLeft_ = double(len);
    chewSpeed_ = chewSpeedPending_;
    chewSpeedPending_ = 1.25; // consume the style; next chew starts default
    chewAmpScalePending_ = 1.0;
    ++chewCount_;
    playhead_ = double(chewStartSeq_);
    eventTicksLeft_ = 0;
    nextPhaseFast_ = true; // after the chew, catch up to the live edge
    return true;
}

bool TemporalPlayer::chewing() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return chewRepeatsLeft_ > 0;
}

int64_t TemporalPlayer::chewCount() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return chewCount_;
}

double TemporalPlayer::burstEnvelope() const {
    std::lock_guard<std::mutex> lk(mutex_);
    if (burstTicksLeft_ <= 0 || burstTicksTotal_ <= 0) return 0.0;
    return double(burstTicksLeft_) / double(burstTicksTotal_);
}

double TemporalPlayer::bufferedFrames(const RingBuffer& ring) const {
    std::lock_guard<std::mutex> lk(mutex_);
    if (!started_) return double(ring.nextSeq());
    return std::max(0.0, double(ring.nextSeq()) - playhead_);
}

bool TemporalPlayer::started() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return started_;
}

double TemporalPlayer::currentSpeed() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return lastSpeed_;
}
