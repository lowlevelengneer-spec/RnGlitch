#include "audio.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {
constexpr size_t kWindowSamples = 256; // 32ms at 8kHz
constexpr double kLowpassAlpha = 0.12; // ~150Hz cutoff at 8kHz: kick/bass band
} // namespace

bool AudioAnalyzer::start(const std::string& ffmpegBin, const std::string& device,
                          std::string& error) {
    if (running_.load()) return true;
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
        ::dup2(pipefd[1], STDOUT_FILENO);
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        int devnull = ::open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            ::dup2(devnull, STDERR_FILENO);
            ::close(devnull);
        }
        std::string rate = std::to_string(kSampleRate);
        std::vector<const char*> args = {ffmpegBin.c_str(), "-hide_banner", "-loglevel", "error",
                                         "-f", "pulse", "-i", device.c_str(),
                                         "-ac", "1", "-ar", rate.c_str(),
                                         "-f", "s16le", "-acodec", "pcm_s16le", "pipe:1", nullptr};
        ::execvp(ffmpegBin.c_str(), const_cast<char* const*>(args.data()));
        _exit(127);
    }
    ::close(pipefd[1]);
    pid_.store(int(pid));
    readFd_.store(pipefd[0]);
    stopRequested_.store(false);
    running_.store(true);
    available_.store(false);
    thread_ = std::thread(&AudioAnalyzer::readerLoop, this, pipefd[0]);
    return true;
}

void AudioAnalyzer::stop() {
    stopRequested_.store(true);
    int fd = readFd_.exchange(-1);
    if (fd >= 0) ::close(fd);
    if (thread_.joinable()) thread_.join();
    int pid = pid_.exchange(-1);
    if (pid > 0) {
        ::kill(pid_t(pid), SIGTERM);
        int status = 0;
        ::waitpid(pid_t(pid), &status, 0);
    }
    running_.store(false);
    available_.store(false);
}

void AudioAnalyzer::readerLoop(int fd) {
    uint8_t buf[8192];
    int16_t samples[4096];
    while (!stopRequested_.load()) {
        ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n <= 0) break; // EOF (ffmpeg died / no audio server) or closed by stop()
        available_.store(true);
        size_t count = size_t(n) / 2;
        for (size_t i = 0; i < count; ++i) {
            uint16_t u = uint16_t(buf[i * 2]) | (uint16_t(buf[i * 2 + 1]) << 8);
            samples[i] = int16_t(u);
        }
        processPcm(samples, count);
    }
    available_.store(false);
    running_.store(false);
}

void AudioAnalyzer::processPcm(const int16_t* samples, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        double x = double(samples[i]) / 32768.0;
        lowpass_ += kLowpassAlpha * (x - lowpass_);
        winEnergy_ += x * x;
        winBassEnergy_ += lowpass_ * lowpass_;
        timeSec_ += 1.0 / double(kSampleRate);
        if (++winCount_ >= kWindowSamples) finishWindow();
    }
}

void AudioAnalyzer::finishWindow() {
    const double rms = std::sqrt(winEnergy_ / double(winCount_));
    const double bassRms = std::sqrt(winBassEnergy_ / double(winCount_));
    winEnergy_ = 0.0;
    winBassEnergy_ = 0.0;
    winCount_ = 0;

    // Trailing bass average (history ring of the last ~1.5s of windows).
    double avg = 0.0;
    for (double v : history_) avg += v;
    avg /= double(sizeof(history_) / sizeof(history_[0]));

    const double now = timeSec_;
    const bool cooldownOk = (now - lastBeatSec_) > 0.18;
    double strength = 0.0;
    if (cooldownOk && avg > 1e-6 && bassRms > avg * 1.45 && bassRms > 0.02) {
        strength = std::min(1.0, std::max(0.15, (bassRms / avg - 1.2) * 0.9));
    }

    history_[historyPos_] = bassRms;
    historyPos_ = (historyPos_ + 1) % (sizeof(history_) / sizeof(history_[0]));

    std::lock_guard<std::mutex> lk(mutex_);
    // Level: fast attack, slow release so loud passages stay "hot".
    level_ += (rms - level_) * (rms > level_ ? 0.5 : 0.08);
    beatPulse_ *= 0.86; // ~32ms window: visibly decays over ~0.3-0.5s
    if (strength > 0.0) {
        beatPulse_ = std::max(beatPulse_, strength);
        lastBeatStrength_ = strength;
        ++beatSeq_;
        double interval = now - lastBeatSec_;
        if (interval > 0.25 && interval < 2.0) {
            double instBpm = 60.0 / interval;
            bpm_ = bpm_ > 0.0 ? bpm_ * 0.6 + instBpm * 0.4 : instBpm;
        }
        lastBeatSec_ = now;
    }
}

BeatReactor::Actions BeatReactor::onBeat(double strength, double reactivity, double bpm,
                                         bool busy, double nowSec) {
    Actions a;
    const double eff = strength * reactivity;
    if (eff < 0.12) return a;
    // Planned beat interval: from the tempo estimate when known, else a
    // typical ~133 BPM. Clamped so cooldowns stay sane at extremes.
    double interval = bpm > 20.0 ? 60.0 / bpm : 0.45;
    interval = std::min(1.0, std::max(0.25, interval));

    // Temporal jerk: at most one per beat, and only once the previous one
    // had time to finish (cooldown ~ one beat interval).
    if (!busy && nowSec >= nextJerkSec_) {
        if (eff > 0.30) {
            a.chew = true;
        } else {
            a.burst = true;
        }
        nextJerkSec_ = nowSec + std::min(1.2, std::max(0.22, interval * 0.95));
    }
    // Vertical tear: only on very strong beats, at most every ~2 beats.
    // (This is the allowed second disruption on top of the temporal jerk.)
    if (eff > 0.5 && nowSec >= nextTearSec_) {
        a.tear = true;
        nextTearSec_ = nowSec + std::min(2.5, std::max(0.5, interval * 1.9));
    }
    return a;
}

AudioAnalyzer::Snapshot AudioAnalyzer::snapshot() const {
    Snapshot s;
    s.running = running_.load();
    s.available = available_.load();
    std::lock_guard<std::mutex> lk(mutex_);
    s.level = level_;
    s.beat = beatPulse_;
    s.bpm = bpm_;
    s.beatSeq = beatSeq_;
    s.lastBeatStrength = lastBeatStrength_;
    return s;
}
