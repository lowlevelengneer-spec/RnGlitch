#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

// Audio tap + beat detector for audio-reactive glitching.
//
// Captures mono 8kHz PCM from a PulseAudio/PipeWire source through an
// ffmpeg subprocess ("-f pulse -i <device>"), the same way video devices
// are handled elsewhere in RnGlitch. The default device is the system
// output monitor ("@DEFAULT_MONITOR@"), i.e. whatever the user hears;
// "@DEFAULT_SOURCE@" captures the microphone.
//
// DSP (no dependencies): per 16ms window we compute overall RMS (the
// "level" — loud/dramatic moments) and a transient flux (positive jumps
// in total + high-frequency RMS). Dense/compressed music has a constant
// bass wall, so raw bass level is a poor beat signal — transients
// (kick clicks, snares) show up in flux instead. A beat is a flux spike
// well above its trailing ~1s average. Beats bump a counter; the
// pipeline polls it and reacts (chew / burst / vertical tear) with
// strength in 0..1. BPM is estimated from inter-beat intervals, folded
// into 60..180 (detectors also fire on eighth notes).
//
// If ffmpeg or the audio server is unavailable, start() fails / the
// reader thread hits EOF and the analyzer simply stays silent — the
// video pipeline is unaffected.
class AudioAnalyzer {
public:
    static constexpr int kSampleRate = 8000;

    struct Snapshot {
        bool running = false;    // capture thread/process alive
        bool available = false;  // audio data actually flowing
        double level = 0.0;      // smoothed overall RMS, ~0..1
        double beat = 0.0;       // decaying pulse after a beat, 0..1
        double bpm = 0.0;        // estimated tempo (0 = unknown)
        uint64_t beatSeq = 0;    // increments per detected beat
        double lastBeatStrength = 0.0; // strength of the most recent beat, 0..1
    };

    AudioAnalyzer() = default;
    ~AudioAnalyzer() { stop(); }
    AudioAnalyzer(const AudioAnalyzer&) = delete;
    AudioAnalyzer& operator=(const AudioAnalyzer&) = delete;

    // Spawns ffmpeg capturing `device` (a PulseAudio source name).
    // Returns false if the process could not be spawned at all (missing
    // ffmpeg binary etc.); a missing audio server surfaces as the thread
    // ending without data (available stays false).
    bool start(const std::string& ffmpegBin, const std::string& device, std::string& error);
    void stop();
    bool running() const { return running_.load(); }

    Snapshot snapshot() const;

    // Feeds mono int16 samples at kSampleRate into the DSP. Used by the
    // capture thread; also directly unit-testable with synthetic PCM.
    void processPcm(const int16_t* samples, size_t count);

private:
    void readerLoop(int fd);
    void finishWindow();

    std::thread thread_;
    std::atomic<bool> stopRequested_{false};
    std::atomic<bool> running_{false};
    std::atomic<bool> available_{false};
    std::atomic<int> pid_{-1};
    std::atomic<int> readFd_{-1};

    mutable std::mutex mutex_;
    double level_ = 0.0;
    double beatPulse_ = 0.0;
    double lastBeatStrength_ = 0.0;
    uint64_t beatSeq_ = 0;
    double bpm_ = 0.0;

    // DSP state (only touched by processPcm callers; the capture thread
    // is the single writer in production).
    double lowpass_ = 0.0;
    double winEnergy_ = 0.0;
    double winHpEnergy_ = 0.0;
    size_t winCount_ = 0;
    double prevRms_ = 0.0;
    double prevHpRms_ = 0.0;
    double fluxHistory_[62] = {}; // ~1s of 16ms windows
    size_t fluxPos_ = 0;
    size_t fluxCount_ = 0;
    double timeSec_ = 0.0;
    double lastBeatSec_ = -10.0;
};

// Decides what a detected beat should trigger, with a hard budget: at
// most ONE temporal jerk (chew or burst) per beat, gated by the estimated
// beat interval so each jerk finishes before the next beat lands ("чтобы
// они успевали"), plus an occasional vertical tear on very strong beats
// (at most every ~2 beats). Pure logic — unit-tested directly; the
// pipeline feeds it beats from AudioAnalyzer snapshots.
class BeatReactor {
public:
    struct Actions {
        bool chew = false;
        bool burst = false;
        bool tear = false;
    };

    // strength/reactivity 0..1, bpm 0 = unknown, busy = a chew is playing
    // right now, nowSec = monotonic seconds (e.g. tick / fps).
    Actions onBeat(double strength, double reactivity, double bpm, bool busy, double nowSec);

private:
    double nextJerkSec_ = -1e9;
    double nextTearSec_ = -1e9;
};

// Maps friendly CLI/GUI modes to PulseAudio source names:
// "monitor" -> system output monitor, "mic" -> default source,
// anything else is passed through as a literal device name.
inline std::string resolveAudioDevice(const std::string& mode) {
    if (mode == "monitor") return "@DEFAULT_MONITOR@";
    if (mode == "mic") return "@DEFAULT_SOURCE@";
    return mode;
}
