#include "pipeline.hpp"

#include <algorithm>
#include <cmath>
#include <thread>

Pipeline::Pipeline(std::unique_ptr<InputSource> source, std::unique_ptr<OutputSink> sink,
                   SharedParamsPtr params, PipelineOptions opts, size_t ringCapacity)
    : source_(std::move(source)), sink_(std::move(sink)), params_(std::move(params)),
      opts_(opts), ring_(ringCapacity), player_(opts.seed * 2654435761ULL + 0x5EEDULL),
      effects_(opts.seed * 40503ULL + 0x6A17ULL) {}

void Pipeline::stop() {
    stopRequested_ = true;
    if (source_) source_->stop(); // unblocks a pipe read in the reader thread
}

void Pipeline::triggerBurst() { player_.forceBurst(std::max(1, params_->snapshot().fps * 3 / 4)); }
void Pipeline::triggerFreeze() { player_.forceFreeze(std::max(1, params_->snapshot().fps * 2 / 3)); }
void Pipeline::triggerChew() { player_.forceChew(); }

void Pipeline::setDemoMode(bool enabled) {
    if (source_) source_->setDemoMode(enabled);
}

bool Pipeline::demoMode() const { return source_ && source_->demoMode(); }

PipelineStats Pipeline::stats() const {
    PipelineStats s;
    s.framesIn = framesIn_.load();
    s.framesOut = framesOut_.load();
    s.buffered = player_.bufferedFrames(ring_);
    s.burst = player_.burstEnvelope();
    s.fpsOut = fpsOut_.load();
    s.fpsTarget = params_->snapshot().fps;
    s.speed = player_.currentSpeed();
    s.latencyMs = s.fpsTarget > 0 ? s.buffered * 1000.0 / double(s.fpsTarget) : 0.0;
    s.started = player_.started();
    s.chewing = player_.chewing();
    s.chews = player_.chewCount();
    s.nearLive = params_->snapshot().nearLive;
    s.demoRequested = source_ && source_->demoMode();
    s.demo = source_ && source_->effectiveDemo();
    if (startedAt_.time_since_epoch().count() > 0) {
        s.uptimeSec = int64_t(
            std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::steady_clock::now() - startedAt_).count());
    }
    return s;
}

bool Pipeline::latestPreviewFrame(Frame& out) const {
    std::lock_guard<std::mutex> lk(previewMutex_);
    if (preview_.empty()) return false;
    out = preview_;
    return true;
}

int64_t Pipeline::previewSeq() const { return previewSeq_.load(); }

int Pipeline::run() {
    startedAt_ = std::chrono::steady_clock::now();

    std::thread reader([this]() {
        Frame f;
        while (!stopRequested_.load() && source_->readFrame(f)) {
            framesIn_.fetch_add(1);
            ring_.push(std::move(f));
            f = Frame();
        }
        readerDone_ = true;
    });

    // Live output frame rate: Params::fps may change at runtime (GUI/CLI);
    // pacing, ring sizing and player timing follow it from the next tick.
    int curFps = std::max(1, params_->snapshot().fps);
    auto tickDur =
        std::chrono::milliseconds(std::max(1, 1000 / std::max(1, curFps)));
    auto nextTick = std::chrono::steady_clock::now();
    auto lastOutAt = std::chrono::steady_clock::now();
    bool sinkOk = true;
    Frame frame;
    int64_t tick = 0;
    int64_t outCount = 0;

    while (!stopRequested_.load()) {
        if (opts_.realtime) {
            std::this_thread::sleep_until(nextTick);
            nextTick += tickDur;
            auto now = std::chrono::steady_clock::now();
            if (nextTick < now - tickDur * 2) nextTick = now; // don't spiral after a stall
        }
        ++tick;

        Params p = params_->snapshot();
        if (p.fps != curFps) {
            curFps = std::max(1, p.fps);
            tickDur = std::chrono::milliseconds(std::max(1, 1000 / curFps));
            nextTick = std::chrono::steady_clock::now(); // apply the new rate now
        }
        // Keep the ring big enough for the (possibly just raised) latency.
        // In near-live mode only a small jitter window is needed; switching
        // back to buffered mode grows the ring on the fly (resize keeps the
        // newest frames and sequence numbers).
        double effBufferSec = p.nearLive ? 0.25 : p.bufferSeconds;
        size_t wantCap = size_t(effBufferSec * curFps) + size_t(2 * curFps) + 64;
        if (ring_.capacity() < wantCap) ring_.resize(wantCap);

        int64_t seq = -1;
        bool have = player_.next(ring_, p, curFps, readerDone_.load(), seq);
        if (!have) {
            if (readerDone_.load() && player_.exhausted(ring_, true)) break;
            if (!opts_.realtime) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        if (!ring_.getCopy(seq, frame)) continue; // overwritten meanwhile; skip a tick

        double burst = player_.burstEnvelope();
        effects_.apply(frame, p, burst, tick);

        if (!sink_->writeFrame(frame)) {
            sinkOk = false;
            break;
        }
        {
            std::lock_guard<std::mutex> lk(previewMutex_);
            preview_ = frame;
        }
        ++outCount;
        previewSeq_.store(outCount);
        framesOut_.store(outCount);
        auto now = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(now - lastOutAt).count();
        if (dt > 0.05) {
            double inst = 1.0 / dt;
            fpsOut_.store(fpsOut_.load() * 0.8 + inst * 0.2);
            lastOutAt = now;
        }
        if (opts_.maxFrames > 0 && outCount >= opts_.maxFrames) break;
    }

    stopRequested_ = true;
    if (source_) source_->stop();
    if (reader.joinable()) reader.join();
    bool sinkClosedOk = sink_->close();
    return (outCount > 0 && sinkOk && sinkClosedOk) ? 0 : 1;
}
