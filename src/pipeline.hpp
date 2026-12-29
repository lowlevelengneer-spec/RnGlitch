#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>

#include "effects.hpp"
#include "frame.hpp"
#include "params.hpp"
#include "player.hpp"
#include "ring_buffer.hpp"
#include "sink.hpp"
#include "source.hpp"

struct PipelineOptions {
    int fps = 30;
    int maxFrames = 0; // 0 = unlimited (until input EOF / stop)
    bool realtime = true;
    uint64_t seed = 42;
};

struct PipelineStats {
    int64_t framesIn = 0;
    int64_t framesOut = 0;
    double buffered = 0.0;   // frames between writer and playhead
    double burst = 0.0;      // current burst envelope 0..1
    double fpsOut = 0.0;
    int fpsTarget = 30; // configured output frame rate (Params::fps, live)
    double speed = 1.0;      // current playback speed (near-live slow/fast phases)
    double latencyMs = 0.0;  // buffered frames expressed as milliseconds
    int64_t uptimeSec = 0;
    bool started = false;
    bool chewing = false; // a chew replay of old frames is in progress
    int64_t chews = 0;    // total chews started since pipeline start
    bool nearLive = true;
    bool demoRequested = false; // GUI/CLI asked for the demo feed
    bool demo = false;          // effectively feeding demo frames right now
};

// reader thread -> ring buffer -> (per tick) temporal player -> effects ->
// sink writer, with the latest processed frame published for the GUI preview.
class Pipeline {
public:
    Pipeline(std::unique_ptr<InputSource> source, std::unique_ptr<OutputSink> sink,
             SharedParamsPtr params, PipelineOptions opts, size_t ringCapacity);

    int run(); // 0 = ok, 1 = no frames processed
    void stop();

    void triggerBurst();
    void triggerFreeze();
    void triggerChew();
    void setDemoMode(bool enabled);
    bool demoMode() const; // requested demo mode (GUI toggle state)
    PipelineStats stats() const;
    bool latestPreviewFrame(Frame& out) const;
    int64_t previewSeq() const; // monotonic counter of published previews (-1 = none yet)

private:
    std::unique_ptr<InputSource> source_;
    std::unique_ptr<OutputSink> sink_;
    SharedParamsPtr params_;
    PipelineOptions opts_;
    RingBuffer ring_;
    TemporalPlayer player_;
    Effects effects_;

    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> readerDone_{false};
    std::atomic<int64_t> framesIn_{0};
    std::atomic<int64_t> framesOut_{0};
    std::atomic<double> fpsOut_{0.0};

    mutable std::mutex previewMutex_;
    Frame preview_;
    std::atomic<int64_t> previewSeq_{-1};

    std::chrono::steady_clock::time_point startedAt_{};
};
