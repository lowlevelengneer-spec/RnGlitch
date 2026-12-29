#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "frame.hpp"

enum class SinkKind { File, Loopback, Url, RawDevice, None };

struct SinkOptions {
    int width = 640;
    int height = 480;
    int fps = 30;
    int bitrateKbps = 0; // >0: encode with -b:v <n>k instead of encoder default quality
    std::string ffmpegBin = "ffmpeg";
    std::string encoder = "auto"; // auto|libx264|mpeg4|libvpx-vp9
    bool rawDevice = false;       // write YUYV straight to the device instead of ffmpeg
};

class OutputSink {
public:
    virtual ~OutputSink() = default;
    virtual bool start(std::string& /*error*/) { return true; }
    virtual bool writeFrame(const Frame& frame) = 0;
    virtual bool close() { return true; }
};

bool ffmpegHasEncoder(const std::string& bin, const std::string& name);
bool ffmpegHasFormat(const std::string& bin, const std::string& name);
SinkKind classifyOutput(const std::string& output, bool rawDevice);
std::string resolveEncoder(SinkKind kind, const std::string& output, const SinkOptions& opts);
std::vector<uint8_t> rgbToYuyv(const Frame& frame); // BT.601 limited range

class NullSink : public OutputSink {
public:
    bool writeFrame(const Frame&) override { return true; }
};

// Opens the loopback device directly and writes YUYV frames.
// The device format must be preconfigured, e.g.:
//   v4l2-ctl -d /dev/video2 --set-fmt-video=width=640,height=480,pixelformat=YUYV
class RawDeviceSink : public OutputSink {
public:
    explicit RawDeviceSink(std::string device) : device_(std::move(device)) {}
    ~RawDeviceSink() override;
    bool start(std::string& error) override;
    bool writeFrame(const Frame& frame) override;
    bool close() override;

private:
    std::string device_;
    int fd_ = -1;
};

// Writes raw RGB24 frames into an ffmpeg subprocess. Depending on the kind:
// encodes a file, pushes to a v4l2loopback device (`-f v4l2loopback`), or
// streams to a URL (udp://, rtmp://, rtsp://, ...).
class FFmpegSink : public OutputSink {
public:
    FFmpegSink(SinkKind kind, std::string output, SinkOptions opts,
               std::string encoder, std::string loopbackFormat);
    ~FFmpegSink() override;

    bool start(std::string& error) override;
    bool writeFrame(const Frame& frame) override;
    bool close() override;

    static std::vector<std::string> buildArgs(SinkKind kind, const std::string& output,
                                              const SinkOptions& opts, const std::string& encoder,
                                              const std::string& loopbackFormat = "v4l2loopback");

private:
    SinkKind kind_;
    std::string output_;
    SinkOptions opts_;
    std::string encoder_;
    std::string loopbackFormat_;
    int pid_ = -1;
    int fd_ = -1;
    bool closed_ = false;
};

// Builds and starts the right sink for an --output value:
// "none" -> NullSink, /dev/video<N> -> loopback (ffmpeg or raw YUYV),
// contains "://" -> URL stream, otherwise a file path.
std::unique_ptr<OutputSink> makeSink(const std::string& output, const SinkOptions& opts,
                                     std::string& error, SinkKind* kindOut = nullptr);
