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

void Pipeline::setAudioEnabled(bool enabled, const std::string& mode) {
    audioRequested_.store(enabled);
    if (!enabled) {
        audio_.stop();
        return;
    }
    if (audio_.running()) return;
    std::string error;
    const std::string device = resolveAudioDevice(mode.empty() ? "monitor" : mode);
    if (!audio_.start(opts_.ffmpegBin, device, error)) {
        std::fprintf(stderr, "rnglitch: audio tap failed to start: %s\n", error.c_str());
    } else {
        std::printf("rnglitch: audio tap on (%s)\n", device.c_str());
    }
}

bool Pipeline::audioEnabled() const { return audioRequested_.load(); }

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
    {
        AudioAnalyzer::Snapshot a = audio_.snapshot();
        s.audioOn = audioRequested_.load(); // intent; availability is separate
        s.audioAvailable = a.available;
        s.audioLevel = a.level;
        s.audioBeat = a.beat;
        s.bpm = a.bpm;
    }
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
    // Audio-reactive state: last seen beat + the per-beat reaction budget
    // (max 1 temporal jerk per beat, gated by the tempo estimate).
    uint64_t lastBeatSeq = 0;
    BeatReactor beatReactor;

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

        // --- audio reactions: beats make the video chew / burst / tear,
        //     sustained loudness ("drama") pushes the spatial glitch harder.
        //     Budget: at most ONE temporal jerk per beat (BeatReactor gates
        //     by the tempo estimate and by whether a chew is still playing),
        //     beat chews are styled fast/short so they finish within the beat.
        AudioAnalyzer::Snapshot audioSnap;
        bool audioLive = false;
        if (audioRequested_.load()) {
            audioSnap = audio_.snapshot();
            audioLive = audioSnap.available;
            if (audioSnap.beatSeq != lastBeatSeq) {
                lastBeatSeq = audioSnap.beatSeq;
                auto actions = beatReactor.onBeat(audioSnap.lastBeatStrength, p.audioReactivity,
                                                  audioSnap.bpm, player_.chewing(),
                                                  double(tick) / double(std::max(1, curFps)));
                if (actions.chew && p.nearLive && p.chewAmplitude > 0.001) {
                    player_.forceChewStyled(1.5, 0.55); // fast & short: fits the beat
                } else if (actions.burst) {
                    player_.forceBurst(std::max(2, curFps / 4));
                }
                if (actions.tear) effects_.triggerVerticalTear();
            }
        }

        // Audio mode: temporal jerks come ONLY from beats (handled above)
        // and explicit GUI buttons — never from the random jerkiness roller.
        Params playerParams = p;
        if (audioLive) playerParams.jerkiness = 0.0;

        int64_t seq = -1;
        bool have = player_.next(ring_, playerParams, curFps, readerDone_.load(), seq);
        if (!have) {
            if (readerDone_.load() && player_.exhausted(ring_, true)) break;
            if (!opts_.realtime) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        if (!ring_.getCopy(seq, frame)) continue; // overwritten meanwhile; skip a tick

        double burst = player_.burstEnvelope();
        Params ep = p;
        if (audioLive && p.audioReactivity > 0.001) {
            const double lvl = std::min(1.0, audioSnap.level * 3.0); // RMS 0.33 -> full
            const double r = p.audioReactivity;
            ep.intensity *= (1.0 + 0.6 * r * lvl + 0.4 * r * audioSnap.beat);
            ep.noise = std::min(1.0, ep.noise * (1.0 + 0.8 * r * lvl));
        }
        effects_.apply(frame, ep, burst, tick);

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
    audio_.stop();
    if (source_) source_->stop();
    if (reader.joinable()) reader.join();
    bool sinkClosedOk = sink_->close();
    return (outCount > 0 && sinkOk && sinkClosedOk) ? 0 : 1;
}
