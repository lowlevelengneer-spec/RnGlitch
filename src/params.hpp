#pragma once

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>

// Live-tunable effect parameters. Owned by SharedParams so the CLI, the
// pipeline thread and the GUI HTTP server can all reach the same copy.
struct Params {
    bool enabled = true;
    double intensity = 0.7;     // master spatial-glitch strength, 0..2
    int pixelate = 8;           // mosaic block size in px, 0 = off, 2..40
    double tear = 0.7;          // horizontal band tearing, 0..1
    double verticalTear = 0.5;  // rare vertical band tears (column slices shifted
                                // vertically), 0..1; also fired by loud audio beats
    int rgbSplit = 3;           // R/B channel shift in px, 0..32
    double noise = 0.4;         // weighted noise injection, 0..1
    double blackBoost = 2.5;    // darkness emphasis exponent, 0..6 (0 = flat)
    double centerFocus = 1.2;   // radial centre emphasis, 0..4 (0 = flat)
    double jerkiness = 0.6;     // temporal events (freeze/slow/jump), 0..1
    double chewAmplitude = 0.5; // chew size: segment length, replay passes and total
                                // duration scale with it, 0..1 (0 = chewing off)
    double chewFrequency = 0.5; // share of slow phases that become automatic
                                // chews, 0..1 (0 = never; manual CHEW still works
                                // unless the amplitude is 0)
    double bufferSeconds = 3.0; // buffered-mode latency, 0..8 (ignored in near-live mode)
    int fps = 30;               // output/processing frame rate, 5..60; applied live by
                                // the pipeline (pacing + player timing). The source may
                                // cap the effective rate (camera/demo feed rate).
    double audioReactivity = 0.7; // how strongly audio beats/level drive chews,
                                // bursts and vertical tears, 0..1 (needs audio on)
    int bitrateKbps = 0;        // output encoder bitrate for file/URL sinks, kbit/s,
                                // 0 = encoder default (CRF/quality mode). Applied when
                                // the sink (process) starts; not used for loopback/raw.
    bool nearLive = true;       // stay at the live edge (~3 frames), broken motion via
                                // alternating slow/fast phases with resync; no 3s delay
};

inline Params clampParams(Params p) {
    p.intensity = std::min(2.0, std::max(0.0, p.intensity));
    p.pixelate = std::min(40, std::max(0, p.pixelate));
    if (p.pixelate == 1) p.pixelate = 2;
    p.tear = std::min(1.0, std::max(0.0, p.tear));
    p.verticalTear = std::min(1.0, std::max(0.0, p.verticalTear));
    p.audioReactivity = std::min(1.0, std::max(0.0, p.audioReactivity));
    p.rgbSplit = std::min(32, std::max(0, p.rgbSplit));
    p.noise = std::min(1.0, std::max(0.0, p.noise));
    p.blackBoost = std::min(6.0, std::max(0.0, p.blackBoost));
    p.centerFocus = std::min(4.0, std::max(0.0, p.centerFocus));
    p.jerkiness = std::min(1.0, std::max(0.0, p.jerkiness));
    p.chewAmplitude = std::min(1.0, std::max(0.0, p.chewAmplitude));
    p.chewFrequency = std::min(1.0, std::max(0.0, p.chewFrequency));
    p.bufferSeconds = std::min(8.0, std::max(0.0, p.bufferSeconds));
    p.fps = std::min(60, std::max(5, p.fps));
    p.bitrateKbps = std::min(20000, std::max(0, p.bitrateKbps));
    return p;
}

inline std::string paramsToJson(const Params& p) {
    char buf[1280];
    std::snprintf(buf, sizeof(buf),
                  "{\"enabled\":%s,\"intensity\":%.4g,\"pixelate\":%d,\"tear\":%.4g,"
                  "\"rgbSplit\":%d,\"noise\":%.4g,\"blackBoost\":%.4g,\"centerFocus\":%.4g,"
                  "\"jerkiness\":%.4g,\"chewAmplitude\":%.4g,\"chewFrequency\":%.4g,"
                  "\"bufferSeconds\":%.4g,\"nearLive\":%s,\"fps\":%d,\"bitrateKbps\":%d,"
                  "\"verticalTear\":%.4g,\"audioReactivity\":%.4g}",
                  p.enabled ? "true" : "false", p.intensity, p.pixelate, p.tear, p.rgbSplit,
                  p.noise, p.blackBoost, p.centerFocus, p.jerkiness, p.chewAmplitude,
                  p.chewFrequency, p.bufferSeconds, p.nearLive ? "true" : "false",
                  p.fps, p.bitrateKbps, p.verticalTear, p.audioReactivity);
    return std::string(buf);
}

namespace detail {
inline bool jsonGetDouble(const std::string& body, const char* key, double& out) {
    std::string pat = std::string("\"") + key + "\"";
    size_t pos = body.find(pat);
    if (pos == std::string::npos) return false;
    pos = body.find(':', pos + pat.size());
    if (pos == std::string::npos) return false;
    const char* s = body.c_str() + pos + 1;
    char* end = nullptr;
    double v = std::strtod(s, &end);
    if (end == s) return false;
    out = v;
    return true;
}
inline bool jsonGetBool(const std::string& body, const char* key, bool& out) {
    std::string pat = std::string("\"") + key + "\"";
    size_t pos = body.find(pat);
    if (pos == std::string::npos) return false;
    pos = body.find(':', pos + pat.size());
    if (pos == std::string::npos) return false;
    if (body.compare(pos + 1, 5, " true") == 0 || body.compare(pos + 1, 4, "true") == 0) {
        out = true;
        return true;
    }
    if (body.compare(pos + 1, 6, " false") == 0 || body.compare(pos + 1, 5, "false") == 0) {
        out = false;
        return true;
    }
    return false;
}
} // namespace detail

// Applies any subset of known keys found in a flat JSON object body.
// Unknown keys are ignored, missing keys keep their current values.
inline void applyParamsJson(Params& p, const std::string& body) {
    double v;
    bool b;
    if (detail::jsonGetBool(body, "enabled", b)) p.enabled = b;
    if (detail::jsonGetDouble(body, "intensity", v)) p.intensity = v;
    if (detail::jsonGetDouble(body, "pixelate", v)) p.pixelate = int(v);
    if (detail::jsonGetDouble(body, "tear", v)) p.tear = v;
    if (detail::jsonGetDouble(body, "rgbSplit", v)) p.rgbSplit = int(v);
    if (detail::jsonGetDouble(body, "noise", v)) p.noise = v;
    if (detail::jsonGetDouble(body, "blackBoost", v)) p.blackBoost = v;
    if (detail::jsonGetDouble(body, "centerFocus", v)) p.centerFocus = v;
    if (detail::jsonGetDouble(body, "jerkiness", v)) p.jerkiness = v;
    if (detail::jsonGetDouble(body, "chewAmplitude", v)) p.chewAmplitude = v;
    if (detail::jsonGetDouble(body, "chewFrequency", v)) p.chewFrequency = v;
    if (detail::jsonGetDouble(body, "bufferSeconds", v)) p.bufferSeconds = v;
    if (detail::jsonGetBool(body, "nearLive", b)) p.nearLive = b;
    if (detail::jsonGetDouble(body, "fps", v)) p.fps = int(v);
    if (detail::jsonGetDouble(body, "bitrateKbps", v)) p.bitrateKbps = int(v);
    if (detail::jsonGetDouble(body, "verticalTear", v)) p.verticalTear = v;
    if (detail::jsonGetDouble(body, "audioReactivity", v)) p.audioReactivity = v;
    p = clampParams(p);
}

class SharedParams {
public:
    explicit SharedParams(const Params& initial) : params_(clampParams(initial)) {}

    Params snapshot() const {
        std::lock_guard<std::mutex> lk(mutex_);
        return params_;
    }
    void applyJson(const std::string& body) {
        std::lock_guard<std::mutex> lk(mutex_);
        applyParamsJson(params_, body);
    }
    std::string json() const {
        std::lock_guard<std::mutex> lk(mutex_);
        return paramsToJson(params_);
    }

private:
    mutable std::mutex mutex_;
    Params params_;
};

using SharedParamsPtr = std::shared_ptr<SharedParams>;
