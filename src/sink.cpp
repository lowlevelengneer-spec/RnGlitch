#include "sink.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <utility>

#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

std::string runCapture(const std::vector<std::string>& argv) {
    int pipefd[2];
    if (::pipe(pipefd) != 0) return "";
    pid_t pid = ::fork();
    if (pid < 0) {
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        return "";
    }
    if (pid == 0) {
        int devnull = ::open("/dev/null", O_WRONLY);
        if (devnull >= 0) ::dup2(devnull, STDERR_FILENO);
        ::dup2(pipefd[1], STDOUT_FILENO);
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        std::vector<char*> av;
        for (auto& a : argv) av.push_back(const_cast<char*>(a.c_str()));
        av.push_back(nullptr);
        ::execvp(argv[0].c_str(), av.data());
        _exit(127);
    }
    ::close(pipefd[1]);
    std::string out;
    char buf[4096];
    ssize_t n;
    while ((n = ::read(pipefd[0], buf, sizeof(buf))) > 0) out.append(buf, size_t(n));
    ::close(pipefd[0]);
    int st = 0;
    ::waitpid(pid, &st, 0);
    return out;
}

bool writeAll(int fd, const uint8_t* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = ::write(fd, data + sent, len - sent);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false; // EPIPE etc. (SIGPIPE is ignored in main)
        }
        sent += size_t(n);
    }
    return true;
}

std::string extensionLower(const std::string& path) {
    size_t dot = path.rfind('.');
    if (dot == std::string::npos) return "";
    std::string ext = path.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return char(std::tolower(c)); });
    return ext;
}

} // namespace

bool ffmpegHasEncoder(const std::string& bin, const std::string& name) {
    std::string out = runCapture({bin, "-hide_banner", "-encoders"});
    return out.find(name) != std::string::npos;
}

bool ffmpegHasFormat(const std::string& bin, const std::string& name) {
    std::string out = runCapture({bin, "-hide_banner", "-formats"});
    return out.find(name) != std::string::npos;
}

SinkKind classifyOutput(const std::string& output, bool rawDevice) {
    if (output == "none") return SinkKind::None;
    if (output.rfind("/dev/video", 0) == 0) {
        // cheap local check (full digit check lives in source.hpp)
        return rawDevice ? SinkKind::RawDevice : SinkKind::Loopback;
    }
    if (output.find("://") != std::string::npos) return SinkKind::Url;
    return SinkKind::File;
}

std::string resolveEncoder(SinkKind kind, const std::string& output, const SinkOptions& opts) {
    if (opts.encoder != "auto") return opts.encoder;
    std::string ext = extensionLower(output);
    auto has = [&](const char* e) { return ffmpegHasEncoder(opts.ffmpegBin, e); };
    if (kind == SinkKind::File && ext == ".webm")
        return has("libvpx-vp9") ? "libvpx-vp9" : (has("libx264") ? "libx264" : "mpeg4");
    if (kind == SinkKind::File && (ext == ".avi" || ext == ".mpg" || ext == ".mpeg"))
        return has("mpeg4") ? "mpeg4" : (has("libx264") ? "libx264" : "mpeg4");
    return has("libx264") ? "libx264" : "mpeg4";
}

std::vector<uint8_t> rgbToYuyv(const Frame& frame) {
    std::vector<uint8_t> out;
    if (frame.empty()) return out;
    out.resize(size_t(frame.w) * size_t(frame.h) * 2);
    auto clampR = [](float v, float lo, float hi) {
        return uint8_t(std::min(hi, std::max(lo, std::round(v))));
    };
    for (int y = 0; y < frame.h; ++y) {
        for (int x = 0; x < frame.w; x += 2) {
            const uint8_t* p0 = &frame.rgb[size_t(y * frame.w + x) * 3];
            const uint8_t* p1 = (x + 1 < frame.w) ? p0 + 3 : p0;
            // BT.601 limited range: Y in [16,235], Cb/Cr in [16,240] centred
            // on 128. Cb = 0.564*(B-Y), Cr = 0.713*(R-Y), scaled by 224/255.
            auto Yf = [&](const uint8_t* p) {
                return 0.299f * p[0] + 0.587f * p[1] + 0.114f * p[2];
            };
            auto Y = [&](const uint8_t* p) {
                return clampR(16.0f + (219.0f / 255.0f) * Yf(p), 16, 235);
            };
            const float kCb = (224.0f / 255.0f) * 0.564f;
            const float kCr = (224.0f / 255.0f) * 0.713f;
            float u = 128.0f +
                      kCb * 0.5f * ((float(p0[2]) - Yf(p0)) + (float(p1[2]) - Yf(p1)));
            float v = 128.0f +
                      kCr * 0.5f * ((float(p0[0]) - Yf(p0)) + (float(p1[0]) - Yf(p1)));
            uint8_t* d = &out[size_t(y * frame.w + x) * 2];
            d[0] = Y(p0);
            d[1] = clampR(u, 16, 240);
            d[2] = Y(p1);
            d[3] = clampR(v, 16, 240);
        }
    }
    return out;
}

// ---------------- RawDeviceSink ----------------

RawDeviceSink::~RawDeviceSink() { close(); }

bool RawDeviceSink::start(std::string& error) {
    fd_ = ::open(device_.c_str(), O_WRONLY);
    if (fd_ < 0) {
        error = "cannot open " + device_ + ": " + std::strerror(errno) +
                " (does the v4l2loopback device exist? see README)";
        return false;
    }
    return true;
}

bool RawDeviceSink::writeFrame(const Frame& frame) {
    if (fd_ < 0) return false;
    auto yuyv = rgbToYuyv(frame);
    return writeAll(fd_, yuyv.data(), yuyv.size());
}

bool RawDeviceSink::close() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    return true;
}

// ---------------- FFmpegSink ----------------

FFmpegSink::FFmpegSink(SinkKind kind, std::string output, SinkOptions opts,
                       std::string encoder, std::string loopbackFormat)
    : kind_(kind), output_(std::move(output)), opts_(std::move(opts)),
      encoder_(std::move(encoder)), loopbackFormat_(std::move(loopbackFormat)) {}

FFmpegSink::~FFmpegSink() { close(); }

std::vector<std::string> FFmpegSink::buildArgs(SinkKind kind, const std::string& output,
                                               const SinkOptions& opts, const std::string& encoder,
                                               const std::string& loopbackFormat) {
    std::string sz = std::to_string(opts.width) + "x" + std::to_string(opts.height);
    std::vector<std::string> args = {"-hide_banner", "-loglevel", "warning", "-y",
                                     "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", sz,
                                     "-r", std::to_string(opts.fps), "-i", "pipe:0"};
    auto addEncoder = [&]() {
        args.insert(args.end(), {"-an", "-c:v", encoder});
        const std::string br = opts.bitrateKbps > 0 ? std::to_string(opts.bitrateKbps) + "k" : "";
        if (encoder == "libx264") {
            args.insert(args.end(), {"-preset", "veryfast", "-tune", "zerolatency",
                                     "-pix_fmt", "yuv420p"});
            if (!br.empty()) args.insert(args.end(), {"-b:v", br});
        } else if (encoder == "libvpx-vp9") {
            // -b:v 0 = CRF (quality) mode; a positive bitrate switches to ABR.
            args.insert(args.end(), {"-b:v", br.empty() ? "0" : br, "-pix_fmt", "yuv420p"});
        } else { // mpeg4 and friends
            if (!br.empty())
                args.insert(args.end(), {"-b:v", br, "-pix_fmt", "yuv420p"});
            else
                args.insert(args.end(), {"-q:v", "3", "-pix_fmt", "yuv420p"});
        }
    };
    if (kind == SinkKind::Loopback) {
        args.insert(args.end(), {"-an", "-pix_fmt", "yuv420p", "-f", loopbackFormat, output});
    } else {
        addEncoder();
        args.push_back(output);
    }
    return args;
}

bool FFmpegSink::start(std::string& error) {
    int pipefd[2];
    if (::pipe(pipefd) != 0) {
        error = std::string("pipe() failed: ") + std::strerror(errno);
        return false;
    }
    pid_t pid = ::fork();
    if (pid < 0) {
        error = std::string("fork() failed: ") + std::strerror(errno);
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        return false;
    }
    if (pid == 0) {
        ::dup2(pipefd[0], STDIN_FILENO);
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        auto args = buildArgs(kind_, output_, opts_, encoder_, loopbackFormat_);
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(opts_.ffmpegBin.c_str()));
        for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        ::execvp(opts_.ffmpegBin.c_str(), argv.data());
        std::fprintf(stderr, "rnglitch: exec %s failed: %s\n", opts_.ffmpegBin.c_str(),
                     std::strerror(errno));
        _exit(127);
    }
    ::close(pipefd[0]);
    pid_ = int(pid);
    fd_ = pipefd[1];
    return true;
}

bool FFmpegSink::writeFrame(const Frame& frame) {
    if (fd_ < 0 || frame.empty()) return false;
    return writeAll(fd_, frame.rgb.data(), frame.rgb.size());
}

bool FFmpegSink::close() {
    if (closed_) return true;
    closed_ = true;
    if (fd_ >= 0) {
        ::close(fd_); // EOF: ffmpeg finalises the file/stream
        fd_ = -1;
    }
    if (pid_ > 0) {
        int st = 0;
        ::waitpid(pid_, &st, 0);
        pid_ = -1;
        return WIFEXITED(st) && WEXITSTATUS(st) == 0;
    }
    return true;
}

std::unique_ptr<OutputSink> makeSink(const std::string& output, const SinkOptions& opts,
                                     std::string& error, SinkKind* kindOut) {
    SinkKind kind = classifyOutput(output, opts.rawDevice);
    if (kindOut) *kindOut = kind;
    switch (kind) {
    case SinkKind::None: {
        auto s = std::make_unique<NullSink>();
        if (!s->start(error)) return nullptr;
        return s;
    }
    case SinkKind::RawDevice: {
        auto s = std::make_unique<RawDeviceSink>(output);
        if (!s->start(error)) return nullptr;
        return s;
    }
    case SinkKind::Loopback: {
        std::string fmt;
        if (ffmpegHasFormat(opts.ffmpegBin, "v4l2loopback")) {
            fmt = "v4l2loopback";
        } else if (ffmpegHasFormat(opts.ffmpegBin, "v4l2")) {
            fmt = "v4l2";
        } else {
            error = "this ffmpeg has neither the v4l2loopback nor the v4l2 output format; "
                    "retry with --loopback-raw (direct YUYV writes, see README)";
            return nullptr;
        }
        auto s = std::make_unique<FFmpegSink>(kind, output, opts, "", fmt);
        if (!s->start(error)) return nullptr;
        return s;
    }
    case SinkKind::File:
    case SinkKind::Url: {
        std::string enc = resolveEncoder(kind, output, opts);
        auto s = std::make_unique<FFmpegSink>(kind, output, opts, enc, "");
        if (!s->start(error)) return nullptr;
        return s;
    }
    }
    error = "unknown output kind";
    return nullptr;
}
