#pragma once

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <vector>

#include "frame.hpp"

struct SourceOptions {
    int width = 640;
    int height = 480;
    int fps = 30;
    std::string ffmpegBin = "ffmpeg";
};

class InputSource {
public:
    virtual ~InputSource() = default;
    virtual bool start(std::string& /*error*/) { return true; }
    virtual bool readFrame(Frame& out) = 0;
    virtual void stop() {}
    virtual bool isLive() const { return true; }
    // Runtime switch to the synthetic demo feed (used by the GUI so effects
    // can be configured on the demo scene before going live with a camera).
    virtual void setDemoMode(bool /*enabled*/) {}
    virtual bool demoMode() const { return false; }         // requested mode
    virtual bool effectiveDemo() const { return demoMode(); } // actually feeding demo frames
};

bool isDevicePath(const std::string& path); // /dev/video<N>
std::string findFfmpeg();                  // $RNGLITCH_FFMPEG or "ffmpeg"

// Synthetic animated source: moving gradient, a big black disc near the
// centre (perfect for previewing the black+centre glitch weighting),
// bouncing blocks. Needs no camera and no ffmpeg.
class DemoSource : public InputSource {
public:
    explicit DemoSource(const SourceOptions& opts) : opts_(opts) {}
    bool readFrame(Frame& out) override;
    void stop() override { stopped_ = true; }
    bool isLive() const override { return true; }

private:
    SourceOptions opts_;
    int64_t tick_ = 0;
    std::atomic<bool> stopped_{false};
    std::chrono::steady_clock::time_point nextAt_{};
    bool paced_ = false;
};

// Runtime-switchable source: wraps the real input (camera/file/URL) and a
// DemoSource. While demo mode is on (GUI toggle, or --demo/--demo-preview at
// startup) frames come from the synthetic generator and the primary input is
// not read; a live primary is started lazily on the first switch back to
// live, so the GUI can be configured before the camera is even opened. If a
// live primary dies (device gone), the feed falls back to demo frames instead
// of tearing the stream down; a file primary still propagates EOF normally.
class SwitchableSource : public InputSource {
public:
    SwitchableSource(std::unique_ptr<InputSource> primary, const SourceOptions& opts,
                     bool startInDemo);

    bool start(std::string& error) override;
    bool readFrame(Frame& out) override;
    void stop() override;
    bool isLive() const override { return true; }

    void setDemoMode(bool enabled) override { demoMode_ = enabled; }
    bool demoMode() const override { return demoMode_.load(); }
    bool effectiveDemo() const override {
        return demoMode_.load() || !primary_ || primaryFailed_.load();
    }

private:
    bool ensurePrimaryStarted();

    std::unique_ptr<InputSource> primary_;
    DemoSource demo_;
    std::atomic<bool> demoMode_{false};
    bool primaryLive_ = false;
    bool lazyPrimary_ = false;
    std::atomic<bool> primaryStarted_{false};
    std::atomic<bool> primaryFailed_{false};
    bool fallbackLogged_ = false; // only touched by the reader thread
};

// Reads raw RGB24 frames from an ffmpeg subprocess whose stdout is a pipe.
// Input may be a regular file, a URL (rtsp/http/...), or a V4L2 device
// (/dev/video0, read with `-f v4l2`). Output is always scaled+padded to the
// requested WxH at the requested fps, so downstream code sees fixed geometry.
class FFmpegSource : public InputSource {
public:
    FFmpegSource(std::string input, const SourceOptions& opts);
    ~FFmpegSource() override;

    bool start(std::string& error) override;
    bool readFrame(Frame& out) override;
    void stop() override;
    bool isLive() const override { return live_; }

    static std::vector<std::string> buildArgs(const std::string& input, const SourceOptions& opts);

private:
    std::string input_;
    SourceOptions opts_;
    int pid_ = -1;
    int fd_ = -1;
    bool live_ = false;
    bool reaped_ = false;
};
