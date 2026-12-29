#include <csignal>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <unistd.h>

#include "gui_server.hpp"
#include "pipeline.hpp"
#include "sink.hpp"
#include "source.hpp"

namespace {

const char* kVersion = "rnglitch 0.5.2";

Pipeline* g_pipeline = nullptr;
void onSignal(int) {
    if (g_pipeline) g_pipeline->stop();
}

void printHelp() {
    std::printf(
        "%s — buffered video glitcher (Arch Linux target)\n\n"
        "Input:  video file, URL, /dev/video0 camera, or --demo synthetics\n"
        "Output: file, v4l2loopback virtual webcam (/dev/video2), URL stream,\n"
        "        or \"none\" (GUI preview only)\n\n"
        "Options:\n"
        "  --input <path|url>     default /dev/video0\n"
        "  --output <path|url>    default /dev/video2 (use \"none\" for preview-only)\n"
        "  --width <int>          default 640\n"
        "  --height <int>         default 480\n"
        "  --fps <int>            output frame rate 5..60, default 30 (also live-adjustable in the GUI)\n"
        "  --bitrate <kbit/s>     output encoder bitrate for file/URL sinks, 0=auto (default), e.g. 2500\n"
        "  --buffer <seconds>     buffered-mode latency, default 3 (implies --buffered when > 0.25)\n"
        "  --near-live            no-latency live edge (~0.1s): motion breaks into alternating\n"
        "                       slow/fast phases (default for camera/demo/URL inputs)\n"
        "  --buffered             old mode: play back bufferSeconds behind the writer\n"
        "  --intensity <0..2>     master glitch strength, default 0.7\n"
        "  --pixelate <int>       mosaic block px, 0=off, default 8\n"
        "  --tear <0..1>          horizontal band tearing, default 0.7\n"
        "  --vertical-tear <0..1> rare vertical slice tears, default 0.5\n"
        "  --rgb-split <int>      R/B channel shift px, default 3\n"
        "  --noise <0..1>         black/centre weighted noise, default 0.4\n"
        "  --black-boost <0..6>   emphasis exponent for dark pixels, default 2.5\n"
        "  --center-focus <0..4>  radial centre emphasis, default 1.2\n"
        "  --jerkiness <0..1>     freeze/slow/jump event density, default 0.6\n"
        "  --chew-amplitude <0..1> chew size (segment length x replay passes), default 0.5, 0=off\n"
        "  --chew-frequency <0..1> share of slow phases that auto-chew, default 0.5\n"
        "  --audio <mode>         listen to PC audio (pulseaudio monitor), beats trigger\n"
        "                       chews/bursts/vertical tears: monitor (default) | mic | <device>\n"
        "  --audio-reactivity <0..1> strength of audio reactions, default 0.7\n"
        "  --seed <int>           deterministic RNG seed, default 42\n"
        "  --demo                 synthetic animated input (no camera needed)\n"
        "  --demo-preview         start in GUI demo mode (toggle DEMO off in the GUI to go\n"
        "                       live; the camera is opened lazily on the first switch to live)\n"
        "  --gui / --no-gui       web GUI on/Off (default on)\n"
        "  --gui-addr <host:port> default 127.0.0.1:8080\n"
        "  --loopback-raw         write YUYV directly to the loopback device\n"
        "                       (needs v4l2-ctl format setup, see README)\n"
        "  --encoder <name>       auto|libx264|mpeg4|libvpx-vp9, default auto\n"
        "  --max-frames <int>     stop after N output frames (0 = unlimited)\n"
        "  --fast                 process as fast as possible instead of realtime\n"
        "  --list-devices         show /dev/video* and ffmpeg capabilities, then exit\n"
        "  --version, --help\n",
        kVersion);
}

struct Cli {
    std::string input = "/dev/video0";
    std::string output = "/dev/video2";
    int width = 640, height = 480, fps = 30;
    int bitrateKbps = 0;
    double buffer = 3.0;
    double intensity = 0.7, tear = 0.7, noise = 0.4, blackBoost = 2.5;
    double verticalTear = 0.5;
    double centerFocus = 1.2, jerkiness = 0.6;
    double chewAmplitude = 0.5, chewFrequency = 0.5;
    double audioReactivity = 0.7;
    std::string audioMode; // empty = off; "monitor" | "mic" | pulse source name
    int pixelate = 8, rgbSplit = 3;
    uint64_t seed = 42;
    bool demo = false, demoPreview = false, gui = true, loopbackRaw = false, fast = false;
    bool nearLive = true, nearLiveExplicit = false;
    bool listDevices = false, help = false, version = false;
    std::string guiAddr = "127.0.0.1:8080";
    std::string encoder = "auto";
    int maxFrames = 0;
};

bool parseCli(int argc, char** argv, Cli& cli, std::string& error) {
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg.rfind("--", 0) != 0) {
            error = "unexpected argument: " + arg;
            return false;
        }
        std::string key = arg.substr(2);
        std::string val;
        size_t eq = key.find('=');
        if (eq != std::string::npos) {
            val = key.substr(eq + 1);
            key = key.substr(0, eq);
        }
        auto needVal = [&]() -> bool {
            if (!val.empty()) return true;
            if (i + 1 >= argc) { error = "--" + key + " needs a value"; return false; }
            val = argv[++i];
            return true;
        };
        auto toInt = [&](int& dst) -> bool {
            if (!needVal()) return false;
            dst = std::atoi(val.c_str());
            return true;
        };
        auto toDouble = [&](double& dst) -> bool {
            if (!needVal()) return false;
            dst = std::atof(val.c_str());
            return true;
        };
        if (key == "help" || key == "h") cli.help = true;
        else if (key == "version") cli.version = true;
        else if (key == "demo") cli.demo = true;
        else if (key == "demo-preview") cli.demoPreview = true;
        else if (key == "near-live") { cli.nearLive = true; cli.nearLiveExplicit = true; }
        else if (key == "buffered") { cli.nearLive = false; cli.nearLiveExplicit = true; }
        else if (key == "gui") cli.gui = true;
        else if (key == "no-gui") cli.gui = false;
        else if (key == "loopback-raw") cli.loopbackRaw = true;
        else if (key == "fast") cli.fast = true;
        else if (key == "list-devices") cli.listDevices = true;
        else if (key == "input") { if (!needVal()) return false; cli.input = val; }
        else if (key == "output") { if (!needVal()) return false; cli.output = val; }
        else if (key == "gui-addr") { if (!needVal()) return false; cli.guiAddr = val; }
        else if (key == "encoder") { if (!needVal()) return false; cli.encoder = val; }
        else if (key == "width") { if (!toInt(cli.width)) return false; }
        else if (key == "height") { if (!toInt(cli.height)) return false; }
        else if (key == "fps") { if (!toInt(cli.fps)) return false; }
        else if (key == "bitrate") { if (!toInt(cli.bitrateKbps)) return false; }
        else if (key == "pixelate") { if (!toInt(cli.pixelate)) return false; }
        else if (key == "rgb-split") { if (!toInt(cli.rgbSplit)) return false; }
        else if (key == "seed") { int s = 0; if (!toInt(s)) return false; cli.seed = uint64_t(s); }
        else if (key == "max-frames") { if (!toInt(cli.maxFrames)) return false; }
        else if (key == "buffer") {
            if (!toDouble(cli.buffer)) return false;
            if (cli.buffer > 0.25) { cli.nearLive = false; cli.nearLiveExplicit = true; }
        }
        else if (key == "intensity") { if (!toDouble(cli.intensity)) return false; }
        else if (key == "tear") { if (!toDouble(cli.tear)) return false; }
        else if (key == "vertical-tear") { if (!toDouble(cli.verticalTear)) return false; }
        else if (key == "noise") { if (!toDouble(cli.noise)) return false; }
        else if (key == "black-boost") { if (!toDouble(cli.blackBoost)) return false; }
        else if (key == "center-focus") { if (!toDouble(cli.centerFocus)) return false; }
        else if (key == "jerkiness") { if (!toDouble(cli.jerkiness)) return false; }
        else if (key == "chew-amplitude") { if (!toDouble(cli.chewAmplitude)) return false; }
        else if (key == "chew-frequency") { if (!toDouble(cli.chewFrequency)) return false; }
        else if (key == "audio-reactivity") { if (!toDouble(cli.audioReactivity)) return false; }
        else if (key == "audio") { if (!needVal()) return false; cli.audioMode = val; }
        else { error = "unknown option --" + key + " (try --help)"; return false; }
    }
    return true;
}

int listDevices(const std::string& ffmpegBin) {
    std::printf("Video devices:\n");
    bool any = false;
    for (int i = 0; i < 64; ++i) {
        std::string p = "/dev/video" + std::to_string(i);
        if (::access(p.c_str(), F_OK) == 0) {
            char link[256];
            ssize_t n = ::readlink(p.c_str(), link, sizeof(link) - 1);
            std::string suffix;
            if (n > 0) suffix = " -> " + std::string(link, size_t(n));
            std::printf("  %s%s\n", p.c_str(), suffix.c_str());
            any = true;
        }
    }
    if (!any) std::printf("  (none found)\n");
    std::printf("ffmpeg: %s\n", ffmpegBin.c_str());
    std::printf("  libx264 encoder:  %s\n", ffmpegHasEncoder(ffmpegBin, "libx264") ? "yes" : "no");
    std::printf("  libvpx-vp9:       %s\n", ffmpegHasEncoder(ffmpegBin, "libvpx-vp9") ? "yes" : "no");
    std::printf("  v4l2loopback fmt: %s\n", ffmpegHasFormat(ffmpegBin, "v4l2loopback") ? "yes" : "no");
    std::printf("  v4l2 fmt:         %s\n", ffmpegHasFormat(ffmpegBin, "v4l2") ? "yes" : "no");
    std::printf("\nCreate the virtual webcam (Arch):\n"
                "  sudo modprobe v4l2loopback devices=1 video_nr=2 card_label=RnGlitch exclusive_caps=1\n"
                "Then pick 'RnGlitch' (/dev/video2) as the camera in Zoom/Meet/Telegram/Discord.\n");
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    std::signal(SIGPIPE, SIG_IGN); // broken pipes must not kill us; write() reports EPIPE

    Cli cli;
    std::string error;
    if (!parseCli(argc, argv, cli, error)) {
        std::fprintf(stderr, "rnglitch: %s\n", error.c_str());
        return 2;
    }
    if (cli.help) { printHelp(); return 0; }
    if (cli.version) { std::printf("%s\n", kVersion); return 0; }

    const std::string ffmpegBin = findFfmpeg();
    if (cli.listDevices) return listDevices(ffmpegBin);
    if (cli.width <= 0 || cli.height <= 0 || cli.fps <= 0) {
        std::fprintf(stderr, "rnglitch: --width/--height/--fps must be positive\n");
        return 2;
    }

    // Near-live is the default for live feeds (camera/demo/URL); plain files
    // keep the buffered playhead so fast offline processing drains correctly,
    // unless the user explicitly asked for --near-live/--buffered.
    const bool inputIsPlainFile = !cli.demo && !isDevicePath(cli.input) &&
                                  cli.input.find("://") == std::string::npos;
    if (!cli.nearLiveExplicit && inputIsPlainFile) cli.nearLive = false;

    // Friendly prechecks for devices (the #1 source of confusion with v4l2loopback).
    // With --demo-preview the camera is opened lazily on the switch to live,
    // so a missing device must not stop the GUI demo from starting.
    const std::string input = cli.demo ? std::string("(demo)")
                                       : cli.demoPreview ? cli.input + " (demo preview first)"
                                                         : cli.input;
    if (!cli.demo && !cli.demoPreview && isDevicePath(cli.input) &&
        ::access(cli.input.c_str(), F_OK) != 0) {
        std::fprintf(stderr,
                     "rnglitch: input device %s does not exist.\n"
                     "Check `ls /dev/video*` (camera or --list-devices). "
                     "For a virtual camera: sudo modprobe v4l2loopback devices=1 video_nr=2 "
                     "card_label=RnGlitch exclusive_caps=1\n",
                     cli.input.c_str());
        return 2;
    }
    SinkKind outKind = classifyOutput(cli.output, cli.loopbackRaw);
    if ((outKind == SinkKind::Loopback || outKind == SinkKind::RawDevice) &&
        ::access(cli.output.c_str(), F_OK) != 0) {
        std::fprintf(stderr,
                     "rnglitch: output device %s does not exist.\n"
                     "Create the virtual webcam first:\n"
                     "  sudo modprobe v4l2loopback devices=1 video_nr=2 card_label=RnGlitch exclusive_caps=1\n"
                     "or use --output none.mp4 / --output none for the GUI preview.\n",
                     cli.output.c_str());
        return 2;
    }

    Params params;
    params.intensity = cli.intensity;
    params.pixelate = cli.pixelate;
    params.tear = cli.tear;
    params.verticalTear = cli.verticalTear;
    params.rgbSplit = cli.rgbSplit;
    params.noise = cli.noise;
    params.blackBoost = cli.blackBoost;
    params.centerFocus = cli.centerFocus;
    params.jerkiness = cli.jerkiness;
    params.chewAmplitude = cli.chewAmplitude;
    params.chewFrequency = cli.chewFrequency;
    params.fps = cli.fps; // live-tunable from the GUI afterwards
    params.bitrateKbps = cli.bitrateKbps;
    params.audioReactivity = cli.audioReactivity;
    params.bufferSeconds = cli.buffer;
    params.nearLive = cli.nearLive;
    auto shared = std::make_shared<SharedParams>(params);

    SourceOptions sopts;
    sopts.width = cli.width; sopts.height = cli.height; sopts.fps = cli.fps;
    sopts.ffmpegBin = ffmpegBin;
    // The GUI can switch between the real input and the synthetic demo feed
    // at runtime (DEMO button); with --demo there is no primary at all.
    std::unique_ptr<InputSource> primary;
    if (!cli.demo) primary = std::make_unique<FFmpegSource>(cli.input, sopts);
    std::unique_ptr<InputSource> source = std::make_unique<SwitchableSource>(
        std::move(primary), sopts, cli.demo || cli.demoPreview);
    if (!source->start(error)) {
        std::fprintf(stderr, "rnglitch: cannot start input: %s\n", error.c_str());
        return 2;
    }

    SinkOptions sinkOpts;
    sinkOpts.width = cli.width; sinkOpts.height = cli.height; sinkOpts.fps = cli.fps;
    sinkOpts.bitrateKbps = cli.bitrateKbps;
    sinkOpts.ffmpegBin = ffmpegBin;
    sinkOpts.encoder = cli.encoder;
    sinkOpts.rawDevice = cli.loopbackRaw;
    auto sink = makeSink(cli.output, sinkOpts, error);
    if (!sink) {
        std::fprintf(stderr, "rnglitch: cannot start output: %s\n", error.c_str());
        return 2;
    }

    PipelineOptions popts;
    popts.fps = cli.fps;
    popts.maxFrames = cli.maxFrames;
    popts.seed = cli.seed;
    popts.realtime = cli.fast ? false : !inputIsPlainFile;
    popts.ffmpegBin = ffmpegBin;

    double effBufferSec = cli.nearLive ? 0.25 : cli.buffer;
    size_t ringCap = size_t(effBufferSec * cli.fps) + size_t(2 * cli.fps) + 64;
    Pipeline pipeline(std::move(source), std::move(sink), shared, popts, ringCap);
    g_pipeline = &pipeline;
    if (!cli.audioMode.empty()) pipeline.setAudioEnabled(true, cli.audioMode);
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    std::unique_ptr<GuiServer> gui;
    if (cli.gui) {
        gui = std::make_unique<GuiServer>(shared, pipeline, cli.guiAddr);
        if (gui->start()) {
            std::printf("rnglitch: GUI http://%s\n", cli.guiAddr.c_str());
        } else {
            std::fprintf(stderr, "rnglitch: warning: cannot bind GUI %s, continuing without it\n",
                         cli.guiAddr.c_str());
            gui.reset();
        }
    }

    std::printf("rnglitch: %s -> %s  %dx%d@%d  %s  intensity=%.2f\n",
                input.c_str(), cli.output.c_str(), cli.width, cli.height, cli.fps,
                cli.nearLive ? "near-live (~0.1s)" : "buffered", cli.intensity);
    if (!cli.nearLive) std::printf("rnglitch: buffer=%.2fs\n", cli.buffer);
    std::fflush(stdout);

    int rc = pipeline.run();
    g_pipeline = nullptr;
    if (gui) gui->stop();

    PipelineStats s = pipeline.stats();
    std::printf("rnglitch: done. framesIn=%lld framesOut=%lld\n",
                (long long)s.framesIn, (long long)s.framesOut);
    return rc;
}
