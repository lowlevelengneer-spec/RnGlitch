#include "source.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

bool isDevicePath(const std::string& path) {
    const std::string prefix = "/dev/video";
    if (path.rfind(prefix, 0) != 0 || path.size() <= prefix.size()) return false;
    for (size_t i = prefix.size(); i < path.size(); ++i)
        if (!std::isdigit(static_cast<unsigned char>(path[i]))) return false;
    return true;
}

std::string findFfmpeg() {
    const char* env = std::getenv("RNGLITCH_FFMPEG");
    return (env && *env) ? std::string(env) : std::string("ffmpeg");
}

// ---------------- DemoSource ----------------

bool DemoSource::readFrame(Frame& out) {
    if (stopped_) return false;
    // Pace generation at the target fps so the pipeline's reader thread
    // behaves like a real camera instead of spinning.
    auto now = std::chrono::steady_clock::now();
    if (!paced_) {
        nextAt_ = now;
        paced_ = true;
    }
    if (opts_.fps > 0) {
        std::this_thread::sleep_until(nextAt_);
        nextAt_ += std::chrono::milliseconds(std::max(1, 1000 / opts_.fps));
        if (nextAt_ < now) nextAt_ = now + std::chrono::milliseconds(1);
    }

    const int w = opts_.width, h = opts_.height;
    out.w = w;
    out.h = h;
    out.rgb.assign(size_t(w) * size_t(h) * 3, 0);
    const double t = double(tick_);
    // Moving gradient background.
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            uint8_t* p = &out.rgb[size_t(y * w + x) * 3];
            p[0] = uint8_t((x + int(t * 2)) % 256);
            p[1] = uint8_t((y + int(t)) % 256);
            p[2] = uint8_t((x + y + int(t * 3)) % 256);
        }
    }
    auto fillRect = [&](int x0, int y0, int rw, int rh, uint8_t r, uint8_t g, uint8_t b) {
        for (int y = std::max(0, y0); y < std::min(h, y0 + rh); ++y)
            for (int x = std::max(0, x0); x < std::min(w, x0 + rw); ++x) {
                uint8_t* p = &out.rgb[size_t(y * w + x) * 3];
                p[0] = r; p[1] = g; p[2] = b;
            }
    };
    // Big black disc drifting around the centre — the black+centre glitch magnet.
    const double ccx = w / 2.0 + std::sin(t * 0.03) * w * 0.18;
    const double ccy = h / 2.0 + std::cos(t * 0.021) * h * 0.15;
    const double rad = std::min(w, h) * 0.26;
    for (int y = 0; y < h; ++y) {
        double dy = y - ccy;
        if (std::abs(dy) > rad) continue;
        for (int x = 0; x < w; ++x) {
            double dx = x - ccx;
            if (dx * dx + dy * dy <= rad * rad) {
                uint8_t* p = &out.rgb[size_t(y * w + x) * 3];
                p[0] = p[1] = p[2] = 0;
            }
        }
    }
    // Bouncing bright block + a black bar sweeping the edges.
    int bx = int((std::sin(t * 0.05) * 0.5 + 0.5) * (w - 80));
    int by = int((std::cos(t * 0.037) * 0.5 + 0.5) * (h - 60));
    fillRect(bx, by, 64, 48, 240, 240, 200);
    fillRect(int((tick_ * 3) % (w + 120)) - 60, 0, 28, h, 5, 5, 5);
    // Frame counter stripe on the top row.
    uint8_t v = uint8_t(tick_ % 256);
    for (int x = 0; x < std::min(w, 64); ++x) out.rgb[size_t(x) * 3 + 1] = v;

    ++tick_;
    return true;
}

// ---------------- SwitchableSource ----------------

SwitchableSource::SwitchableSource(std::unique_ptr<InputSource> primary, const SourceOptions& opts,
                                   bool startInDemo)
    : primary_(std::move(primary)), demo_(opts), demoMode_(startInDemo) {
    primaryLive_ = primary_ && primary_->isLive();
    // Defer opening a live primary (camera/URL) until the user actually
    // switches to it, so the GUI demo can be configured first.
    lazyPrimary_ = startInDemo && primaryLive_;
}

bool SwitchableSource::ensurePrimaryStarted() {
    if (!primary_) return false;
    if (primaryFailed_.load()) return false;
    if (primaryStarted_.load()) return true;
    std::string error;
    if (primary_->start(error)) {
        primaryStarted_ = true;
        return true;
    }
    std::fprintf(stderr, "rnglitch: cannot start live input: %s\n", error.c_str());
    primaryFailed_ = true;
    return false;
}

bool SwitchableSource::start(std::string& error) {
    if (!primary_) return true;
    if (lazyPrimary_) return true; // started on first switch to live
    if (ensurePrimaryStarted()) return true;
    error = "cannot start primary input (see stderr above)";
    return false;
}

bool SwitchableSource::readFrame(Frame& out) {
    if (demoMode_.load() || !primary_) return demo_.readFrame(out);
    if (ensurePrimaryStarted() && primary_->readFrame(out)) return true;
    if (!primaryLive_) return false; // file EOF / failure propagates normally
    if (!fallbackLogged_) {
        std::fprintf(stderr,
                     "rnglitch: live input unavailable, falling back to demo feed "
                     "(toggle DEMO off in the GUI once the camera works)\n");
        fallbackLogged_ = true;
    }
    primaryFailed_ = true;
    return demo_.readFrame(out);
}

void SwitchableSource::stop() {
    demo_.stop();
    if (primary_) primary_->stop();
}

// ---------------- FFmpegSource ----------------

FFmpegSource::FFmpegSource(std::string input, const SourceOptions& opts)
    : input_(std::move(input)), opts_(opts) {
    live_ = isDevicePath(input_) || input_.find("://") != std::string::npos;
}

FFmpegSource::~FFmpegSource() {
    stop();
    if (fd_ >= 0) ::close(fd_);
    if (pid_ > 0 && !reaped_) {
        int st = 0;
        ::waitpid(pid_, &st, 0);
    }
}

std::vector<std::string> FFmpegSource::buildArgs(const std::string& input, const SourceOptions& opts) {
    std::string sz = std::to_string(opts.width) + "x" + std::to_string(opts.height);
    std::string vf = "fps=" + std::to_string(opts.fps) +
                     ",scale=" + sz + ":force_original_aspect_ratio=decrease" +
                     ",pad=" + std::to_string(opts.width) + ":" + std::to_string(opts.height) +
                     ":(ow-iw)/2:(oh-ih)/2";
    std::vector<std::string> args = {"-hide_banner", "-loglevel", "warning"};
    if (isDevicePath(input)) {
        args.insert(args.end(), {"-f", "v4l2", "-video_size", sz,
                                 "-framerate", std::to_string(opts.fps)});
    }
    args.insert(args.end(), {"-i", input, "-vf", vf, "-an", "-f", "rawvideo",
                             "-pix_fmt", "rgb24", "pipe:1"});
    return args;
}

bool FFmpegSource::start(std::string& error) {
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
    if (pid == 0) { // child: ffmpeg stdout -> pipe, stderr inherited
        ::dup2(pipefd[1], STDOUT_FILENO);
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        auto args = buildArgs(input_, opts_);
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(opts_.ffmpegBin.c_str()));
        for (auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        ::execvp(opts_.ffmpegBin.c_str(), argv.data());
        std::fprintf(stderr, "rnglitch: exec %s failed: %s\n", opts_.ffmpegBin.c_str(),
                     std::strerror(errno));
        _exit(127);
    }
    ::close(pipefd[1]);
    pid_ = int(pid);
    fd_ = pipefd[0];
    return true;
}

bool FFmpegSource::readFrame(Frame& out) {
    if (fd_ < 0 || pid_ < 0) return false;
    out.w = opts_.width;
    out.h = opts_.height;
    out.rgb.resize(out.bytes());
    size_t got = 0;
    while (got < out.rgb.size()) {
        ssize_t n = ::read(fd_, out.rgb.data() + got, out.rgb.size() - got);
        if (n == 0) break; // EOF
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        got += size_t(n);
    }
    return got == out.rgb.size();
}

void FFmpegSource::stop() {
    if (pid_ > 0) {
        ::kill(pid_t(pid_), SIGTERM);
        pid_ = -1;
    }
}
