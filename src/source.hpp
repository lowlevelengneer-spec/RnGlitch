#pragma once

#include <atomic>
#include <chrono>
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
