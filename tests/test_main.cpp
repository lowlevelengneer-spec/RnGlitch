#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "../src/audio.hpp"
#include "../src/effects.hpp"
#include "../src/jpeg.hpp"
#include "../src/params.hpp"
#include "../src/player.hpp"
#include "../src/png.hpp"
#include "../src/ring_buffer.hpp"
#include "../src/sink.hpp"
#include "../src/source.hpp"

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond, msg)                                                                  \
    do {                                                                                  \
        ++g_checks;                                                                       \
        if (!(cond)) {                                                                    \
            ++g_failures;                                                                 \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg);                     \
        }                                                                                 \
    } while (0)

static Frame solidFrame(int w, int h, uint8_t r, uint8_t g, uint8_t b, int tag = 0) {
    Frame f;
    f.w = w; f.h = h;
    f.rgb.assign(size_t(w) * size_t(h) * 3, 0);
    for (size_t i = 0; i + 2 < f.rgb.size(); i += 3) {
        f.rgb[i] = r; f.rgb[i + 1] = g; f.rgb[i + 2] = b;
    }
    if (!f.rgb.empty()) f.rgb[0] = uint8_t(tag);
    return f;
}

static Frame gradientWithBlackCentre(int w, int h) {
    Frame f;
    f.w = w; f.h = h;
    f.rgb.resize(size_t(w) * size_t(h) * 3);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            uint8_t* p = &f.rgb[size_t(y * w + x) * 3];
            p[0] = uint8_t(x * 255 / std::max(1, w - 1));
            p[1] = uint8_t(y * 255 / std::max(1, h - 1));
            p[2] = uint8_t((x + y) % 256);
        }
    for (int y = h / 2 - 12; y < h / 2 + 12; ++y)
        for (int x = w / 2 - 16; x < w / 2 + 16; ++x) {
            uint8_t* p = &f.rgb[size_t(y * w + x) * 3];
            p[0] = p[1] = p[2] = 0;
        }
    return f;
}

static bool hasPair(const std::vector<std::string>& args, const std::string& a,
                    const std::string& b) {
    for (size_t i = 0; i + 1 < args.size(); ++i)
        if (args[i] == a && args[i + 1] == b) return true;
    return false;
}

static uint32_t testCrc32(const uint8_t* data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int k = 0; k < 8; ++k) crc = (crc & 1) ? (0xEDB88320u ^ (crc >> 1)) : (crc >> 1);
    }
    return crc ^ 0xFFFFFFFFu;
}

static void testRng() {
    FastRNG a(123), b(123), c(124);
    bool same = true, diff = false;
    for (int i = 0; i < 1000; ++i) {
        uint64_t va = a.next(), vb = b.next(), vc = c.next();
        if (va != vb) same = false;
        if (va != vc) diff = true;
    }
    CHECK(same, "rng deterministic for same seed");
    CHECK(diff, "rng differs for different seed");
    FastRNG r(7);
    bool inRange = true;
    for (int i = 0; i < 1000; ++i) {
        double f = r.nextFloat();
        if (f < 0.0 || f >= 1.0) inRange = false;
        int v = r.rangeInt(-3, 5);
        if (v < -3 || v > 5) inRange = false;
    }
    CHECK(inRange, "rng ranges respected");
}

static void testRingBuffer() {
    RingBuffer ring(3);
    for (int i = 0; i < 5; ++i) ring.push(solidFrame(2, 2, 10, 20, 30, i));
    CHECK(ring.nextSeq() == 5, "ring nextSeq");
    CHECK(ring.oldestSeq() == 2, "ring overwrites oldest when full");
    Frame out;
    CHECK(!ring.getCopy(1, out), "ring expired frame unavailable");
    CHECK(ring.getCopy(2, out) && out.rgb[0] == 2, "ring oldest kept frame");
    CHECK(ring.getCopy(4, out) && out.rgb[0] == 4, "ring newest frame");
    ring.resize(6);
    CHECK(ring.capacity() == 6 && ring.oldestSeq() == 2, "ring grow keeps frames");
    CHECK(ring.getCopy(3, out) && out.rgb[0] == 3, "ring frame survives grow");
    ring.resize(2);
    CHECK(ring.oldestSeq() == 3, "ring shrink drops oldest");
    CHECK(ring.getCopy(4, out) && out.rgb[0] == 4, "ring newest survives shrink");
}

static void testPlayer() {
    const int fps = 10;
    Params p;
    p.jerkiness = 0.0;
    p.nearLive = false; // the classic buffered cases below
    p.bufferSeconds = 1.0; // latency = 10 ticks

    { // sequential playback once buffered (writer keeps feeding, like a camera)
        RingBuffer ring(1000);
        for (int i = 0; i < 200; ++i) ring.push(solidFrame(2, 2, 1, 2, 3, i));
        TemporalPlayer player(99);
        int64_t seq = -1;
        CHECK(player.next(ring, p, fps, false, seq), "player starts after latency");
        int64_t prev = seq;
        bool monotonic = true;
        for (int i = 0; i < 20; ++i) {
            ring.push(solidFrame(2, 2, 1, 2, 3, 200 + i));
            if (!player.next(ring, p, fps, false, seq) || seq != prev + 1) monotonic = false;
            prev = seq;
        }
        CHECK(monotonic, "player sequential at jerkiness=0");
    }
    { // still filling: nothing to show
        RingBuffer ring(200);
        for (int i = 0; i < 5; ++i) ring.push(solidFrame(2, 2, 1, 2, 3, i));
        TemporalPlayer player(99);
        int64_t seq = -1;
        CHECK(!player.next(ring, p, fps, false, seq), "player waits for buffer fill");
        // ...but EOF drains whatever is there
        CHECK(player.next(ring, p, fps, true, seq) && seq == 0, "player EOF starts at oldest");
    }
    { // freeze & jump & burst (live writer simulated by pushing per tick)
        RingBuffer ring(2000);
        int pushed = 0;
        for (int i = 0; i < 100; ++i) ring.push(solidFrame(2, 2, 1, 2, 3, i));
        pushed = 100;
        TemporalPlayer player(99);
        int64_t s0 = -1, s1 = -1;
        CHECK(player.next(ring, p, fps, false, s0), "freeze test start");
        player.forceFreeze(5);
        bool frozen = true;
        for (int i = 0; i < 5; ++i) {
            ring.push(solidFrame(2, 2, 1, 2, 3, pushed++));
            int64_t s = -1;
            // The frame after s0 is held: playhead advanced past s0 already.
            if (!player.next(ring, p, fps, false, s) || s != s0 + 1) frozen = false;
        }
        CHECK(frozen, "forceFreeze repeats the same frame");
        player.forceJump(10);
        ring.push(solidFrame(2, 2, 1, 2, 3, pushed++));
        CHECK(player.next(ring, p, fps, false, s1) && s1 == s0 + 1 + 10,
              "forceJump skips frames");
        player.forceBurst(20);
        CHECK(player.burstEnvelope() > 0.99, "burst envelope starts at 1");
        for (int i = 0; i < 25; ++i) {
            ring.push(solidFrame(2, 2, 1, 2, 3, pushed++));
            player.next(ring, p, fps, false, s1);
        }
        CHECK(player.burstEnvelope() == 0.0, "burst envelope decays to 0");
    }
    { // random jerks actually happen at high jerkiness
        RingBuffer ring(40000);
        for (int i = 0; i < 100; ++i) ring.push(solidFrame(2, 2, 1, 2, 3, i));
        Params jp = p;
        jp.jerkiness = 1.0;
        jp.bufferSeconds = 2.0;
        TemporalPlayer player(4242);
        std::set<int64_t> seen;
        int64_t seq = -1;
        int repeatsOrSkips = 0;
        int64_t prev = -100;
        for (int i = 0; i < 2000; ++i) {
            ring.push(solidFrame(2, 2, 1, 2, 3, i));
            ring.push(solidFrame(2, 2, 1, 2, 3, i));
            if (!player.next(ring, jp, fps, false, seq)) continue;
            if (prev >= 0 && seq != prev + 1) ++repeatsOrSkips;
            if (!seen.insert(seq).second) { /* replay */ }
            prev = seq;
        }
        CHECK(repeatsOrSkips > 0, "jerkiness produces freezes/jumps/slow-mo");
    }
    { // near-live: starts at the live edge and alternates slow/fast while
      // staying synced (bounded lag, no seconds of delay)
        const int nfps = 30;
        Params lp;
        lp.nearLive = true;
        lp.jerkiness = 0.0;
        lp.bufferSeconds = 3.0; // ignored while near-live
        RingBuffer ring(10000);
        int pushed = 0;
        for (int i = 0; i < 10; ++i) ring.push(solidFrame(2, 2, 1, 2, 3, pushed++));
        TemporalPlayer player(12345);
        int64_t seq = -1;
        CHECK(player.next(ring, lp, nfps, false, seq), "near-live starts immediately");
        CHECK(seq >= 6, "near-live starts at the live edge (lag ~3 frames, not bufferSeconds)"); // avail=10, target=3 -> seq 7
        lp.jerkiness = 1.0;
        int64_t prev = seq;
        int repeats = 0, skips = 0, backwards = 0, maxLag = 0;
        double minSpeed = 99.0, maxSpeed = 0.0;
        for (int i = 0; i < 1500; ++i) {
            ring.push(solidFrame(2, 2, 1, 2, 3, pushed++));
            if (!player.next(ring, lp, nfps, false, seq)) continue;
            int lag = int(ring.nextSeq() - 1 - seq);
            if (lag > maxLag) maxLag = lag;
            if (seq == prev) ++repeats;
            else if (seq > prev + 1) ++skips;
            else if (seq < prev) ++backwards;
            double sp = player.currentSpeed();
            if (sp < minSpeed) minSpeed = sp;
            if (sp > maxSpeed) maxSpeed = sp;
            prev = seq;
        }
        CHECK(repeats > 10, "near-live slow phases repeat frames (motion slows/freezes)");
        CHECK(skips > 10, "near-live fast phases skip frames (motion speeds up)");
        CHECK(minSpeed < 0.7, "near-live reaches slow speeds");
        CHECK(maxSpeed > 1.3, "near-live reaches fast catch-up speeds");
        CHECK(maxLag <= 60, "near-live lag stays bounded (no seconds of delay)");
        CHECK(backwards > 0, "near-live occasionally replays old frames (chew)");
    }
    { // chew: a short old segment is replayed multiple times, then playback
      // continues forward (and resyncs) — deterministic via forceChew()
        const int cfps = 30;
        Params cp;
        cp.nearLive = true;
        cp.jerkiness = 0.0; // no random phases: only the forced chew
        RingBuffer ring(1000);
        int pushed = 0;
        for (int i = 0; i < 100; ++i) ring.push(solidFrame(2, 2, 1, 2, 3, pushed++));
        TemporalPlayer player(777);
        int64_t seq = -1;
        CHECK(player.next(ring, cp, cfps, false, seq), "chew test starts");
        player.forceChew();
        std::vector<int64_t> shown;
        bool sawChewing = false, sawBackward = false;
        int64_t prev = seq;
        for (int i = 0; i < 80; ++i) {
            ring.push(solidFrame(2, 2, 1, 2, 3, pushed++));
            if (!player.next(ring, cp, cfps, false, seq)) continue;
            if (player.chewing()) sawChewing = true;
            if (seq < prev) sawBackward = true;
            shown.push_back(seq);
            prev = seq;
        }
        bool nonConsecutiveRepeat = false;
        for (size_t i = 0; i < shown.size() && !nonConsecutiveRepeat; ++i)
            for (size_t j = i + 2; j < shown.size(); ++j)
                if (shown[j] == shown[i]) { nonConsecutiveRepeat = true; break; }
        CHECK(sawChewing, "forceChew engages chewing state");
        CHECK(sawBackward, "chew jumps back to old frames");
        CHECK(nonConsecutiveRepeat, "chew shows the same old frames again (multiple passes)");
        CHECK(!player.chewing(), "chew finishes and releases playback");
    }
    { // chew amplitude & frequency knobs
        auto runForced = [](double amp) {
            Params cp;
            cp.nearLive = true;
            cp.jerkiness = 0.0; // no random phases: only the forced chew
            cp.chewAmplitude = amp;
            RingBuffer ring(4000);
            int pushed = 0;
            for (int i = 0; i < 150; ++i) ring.push(solidFrame(2, 2, 1, 2, 3, pushed++));
            TemporalPlayer player(99);
            int64_t seq = -1;
            player.next(ring, cp, 30, false, seq);
            player.forceChew();
            int chewTicks = 0;
            int64_t prev = seq;
            int backwards = 0;
            for (int i = 0; i < 250; ++i) {
                ring.push(solidFrame(2, 2, 1, 2, 3, pushed++));
                if (!player.next(ring, cp, 30, false, seq)) continue;
                if (player.chewing()) ++chewTicks;
                if (seq < prev) ++backwards;
                prev = seq;
            }
            return std::pair<int, int>(chewTicks, backwards);
        };
        auto small = runForced(0.15);
        auto big = runForced(1.0);
        auto off = runForced(0.0);
        CHECK(off.first == 0 && off.second == 0, "chewAmplitude=0 disables chewing");
        CHECK(big.first > small.first, "bigger chewAmplitude chews longer");
        CHECK(big.second >= small.second, "bigger chewAmplitude jumps back at least as much");

        auto runAuto = [](double freq) {
            Params cp;
            cp.nearLive = true;
            cp.jerkiness = 1.0;
            cp.chewAmplitude = 0.8;
            cp.chewFrequency = freq;
            RingBuffer ring(8000);
            int pushed = 0;
            for (int i = 0; i < 150; ++i) ring.push(solidFrame(2, 2, 1, 2, 3, pushed++));
            TemporalPlayer player(1234);
            int64_t seq = -1;
            for (int i = 0; i < 3000; ++i) {
                ring.push(solidFrame(2, 2, 1, 2, 3, pushed++));
                player.next(ring, cp, 30, false, seq);
            }
            return player.chewCount();
        };
        CHECK(runAuto(0.0) == 0, "chewFrequency=0: no automatic chews");
        CHECK(runAuto(1.0) > 0, "chewFrequency=1: automatic chews happen");
    }
}

static Params glitchyParams() {
    Params p;
    p.intensity = 1.5;
    p.pixelate = 0;
    p.tear = 0.0;
    p.rgbSplit = 0;
    p.noise = 0.0;
    p.blackBoost = 5.0;
    p.centerFocus = 2.0;
    return p;
}

static double changedFractionIn(const Frame& a, const Frame& b, int x0, int y0, int x1, int y1) {
    int changed = 0, total = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            ++total;
            const uint8_t* pa = &a.rgb[size_t(y * a.w + x) * 3];
            const uint8_t* pb = &b.rgb[size_t(y * a.w + x) * 3];
            if (pa[0] != pb[0] || pa[1] != pb[1] || pa[2] != pb[2]) ++changed;
        }
    return total ? double(changed) / total : 0.0;
}

static void testEffects() {
    const int w = 128, h = 96;
    Frame base = gradientWithBlackCentre(w, h);
    Params p = glitchyParams();

    { // determinism
        Frame a = base, b = base;
        Effects ea(77), eb(77);
        ea.apply(a, p, 0.0, 0);
        eb.apply(b, p, 0.0, 0);
        CHECK(a.rgb == b.rgb, "effects deterministic for same seed");
        Frame c = base;
        Effects ec(78);
        ec.apply(c, p, 0.0, 0);
        CHECK(c.rgb != a.rgb, "effects differ for different seed");
    }
    { // intensity 0 = identity
        Frame a = base;
        Params off = p;
        off.intensity = 0.0;
        off.pixelate = 8;
        Effects e(1);
        e.apply(a, off, 1.0, 5);
        CHECK(a.rgb == base.rgb, "intensity 0 leaves frame untouched");
    }
    { // black centre vs white surroundings
        Frame f = solidFrame(w, h, 255, 255, 255);
        const int cx0 = w / 2 - 16, cy0 = h / 2 - 12, cx1 = w / 2 + 16, cy1 = h / 2 + 12;
        for (int y = cy0; y < cy1; ++y)
            for (int x = cx0; x < cx1; ++x) {
                uint8_t* px = &f.rgb[size_t(y * w + x) * 3];
                px[0] = px[1] = px[2] = 0;
            }
        Frame orig = f;
        Effects e(5);
        e.apply(f, p, 0.5, 0);
        double inBlack = changedFractionIn(orig, f, cx0, cy0, cx1, cy1);
        double outside = changedFractionIn(orig, f, 0, 0, 24, 24); // white corner
        CHECK(inBlack > 0.05, "black centre square gets glitched");
        CHECK(inBlack > outside * 3.0, "black centre glitches much more than white corner");
    }
    { // centre black vs corner black (same colour, different position)
        Frame f = solidFrame(w, h, 255, 255, 255);
        auto paintBlack = [&](int x0, int y0) {
            for (int y = y0; y < y0 + 24; ++y)
                for (int x = x0; x < x0 + 24; ++x) {
                    uint8_t* px = &f.rgb[size_t(y * w + x) * 3];
                    px[0] = px[1] = px[2] = 0;
                }
        };
        paintBlack(w / 2 - 12, h / 2 - 12); // centre
        paintBlack(0, 0);                   // corner
        Frame orig = f;
        Effects e(9);
        e.apply(f, p, 0.0, 0);
        double centre = changedFractionIn(orig, f, w / 2 - 12, h / 2 - 12, w / 2 + 12, h / 2 + 12);
        double corner = changedFractionIn(orig, f, 0, 0, 24, 24);
        CHECK(centre > corner, "centre black glitches more than corner black");
        CHECK(centre > 0.03, "centre black visibly glitched");
    }
    { // pixelate reduces colour variety on a gradient
        Frame f = base;
        std::set<uint32_t> before, after;
        auto colours = [](const Frame& fr, std::set<uint32_t>& out) {
            for (size_t i = 0; i + 2 < fr.rgb.size(); i += 3)
                out.insert((uint32_t(fr.rgb[i]) << 16) | (uint32_t(fr.rgb[i + 1]) << 8) | fr.rgb[i + 2]);
        };
        colours(f, before);
        Params pp = p;
        pp.pixelate = 8;
        pp.intensity = 0.4;
        Effects e(3);
        e.apply(f, pp, 0.0, 0);
        colours(f, after);
        CHECK(after.size() < before.size(), "pixelate reduces unique colours");
    }
    { // vertical tear: a forced tear produces at least one column that is a
      // cyclic vertical shift of the original column; verticalTear=0 never does
        const int w = 64, h = 64;
        Frame orig;
        orig.w = w; orig.h = h;
        orig.rgb.assign(size_t(w) * size_t(h) * 3, 0);
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < w; ++x) {
                size_t i = size_t(y * w + x) * 3;
                orig.rgb[i + 0] = uint8_t((x * 37 + y * 11) % 256);
                orig.rgb[i + 1] = uint8_t((x * 13 + y * 53) % 256);
                orig.rgb[i + 2] = uint8_t((x * 91 + y * 7) % 256);
            }
        auto hasShiftedColumn = [&](const Frame& fr) {
            // The vertical shift is gated per pixel by the weight map and
            // later passes touch some pixels too, so look for a column that
            // substantially matches a cyclic vertical shift of the original.
            for (int x = 0; x < w; ++x) {
                for (int dy = 1; dy < h; ++dy) {
                    int same = 0;
                    for (int y = 0; y < h; ++y) {
                        int sy = (y + dy) % h;
                        const uint8_t* a = &fr.rgb[size_t(y * w + x) * 3];
                        const uint8_t* b = &orig.rgb[size_t(sy * w + x) * 3];
                        if (a[0] == b[0] && a[1] == b[1] && a[2] == b[2]) ++same;
                    }
                    if (same >= h * 55 / 100) return true;
                }
            }
            return false;
        };
        Params vp;
        vp.intensity = 0.05; // keep other passes nearly silent
        vp.pixelate = 0; vp.tear = 0.0; vp.rgbSplit = 0; vp.noise = 0.0;
        vp.verticalTear = 1.0;
        Effects e(4242);
        Frame torn = orig;
        e.triggerVerticalTear();
        e.apply(torn, vp, 0.0, 0);
        CHECK(hasShiftedColumn(torn), "forced vertical tear shifts a column slice");
        Params zp = vp;
        zp.verticalTear = 0.0;
        Effects e2(4242);
        bool anyShift = false;
        for (int i = 0; i < 30; ++i) {
            Frame f = orig;
            e2.apply(f, zp, 0.0, i);
            if (hasShiftedColumn(f)) anyShift = true;
        }
        CHECK(!anyShift, "verticalTear=0 never tears vertically");
    }
}

static void testAudio() {
    AudioAnalyzer an;
    std::vector<int16_t> buf(size_t(AudioAnalyzer::kSampleRate) / 10); // 100ms
    auto fillTone = [&](double freq, double amp, double phase0) {
        for (size_t i = 0; i < buf.size(); ++i) {
            double t = double(i) / double(AudioAnalyzer::kSampleRate);
            buf[i] = int16_t(amp * 32767.0 * std::sin(2.0 * 3.141592653589793 * freq * t + phase0));
        }
    };
    // silence: no level, no beats
    std::fill(buf.begin(), buf.end(), int16_t(0));
    for (int i = 0; i < 10; ++i) an.processPcm(buf.data(), buf.size());
    auto s0 = an.snapshot();
    CHECK(s0.level < 0.01 && s0.beatSeq == 0, "audio silence: no level, no beats");
    // quiet background, then periodic loud low bursts (~125 BPM pattern)
    for (int burst = 0; burst < 8; ++burst) {
        fillTone(220.0, 0.03, burst);
        for (int i = 0; i < 4; ++i) an.processPcm(buf.data(), buf.size()); // 0.4s quiet
        fillTone(55.0, 0.75, burst * 2.0);
        an.processPcm(buf.data(), buf.size()); // 0.1s loud bass burst
    }
    auto s1 = an.snapshot();
    CHECK(s1.level > 0.03, "audio level rises on loud bursts");
    CHECK(s1.beatSeq >= 3, "audio beat detector fires on bursts");
    CHECK(s1.lastBeatStrength > 0.1, "beat strength positive");
    CHECK(s1.bpm > 90.0 && s1.bpm < 180.0, "bpm estimate near the burst tempo");

    { // BeatReactor budget: at most one temporal jerk per beat, tears rarer
        BeatReactor reactor;
        const double bpm = 140.0;
        const double interval = 60.0 / bpm;
        int jerks = 0, tears = 0, beats = 0;
        for (double t = 0.0; t < 12.0; t += interval, ++beats) {
            auto a = reactor.onBeat(0.9, 0.8, bpm, false, t);
            if (a.chew || a.burst) ++jerks;
            if (a.chew && a.burst) CHECK(false, "never chew and burst on the same beat");
            if (a.tear) ++tears;
        }
        CHECK(jerks <= beats, "at most 1 temporal jerk per beat");
        CHECK(jerks >= beats - 1, "strong beats still jerk (keeps up with tempo)");
        CHECK(tears <= jerks * 3 / 5 + 1, "vertical tears at most every ~2 beats");
        BeatReactor busyReactor;
        int busyJerks = 0;
        for (double t = 0.0; t < 5.0; t += interval) {
            auto a = busyReactor.onBeat(0.95, 1.0, bpm, true, t); // chew still playing
            if (a.chew || a.burst) ++busyJerks;
        }
        CHECK(busyJerks == 0, "no jerk while a chew is still playing (let it finish)");
        BeatReactor weakReactor;
        auto w = weakReactor.onBeat(0.2, 0.5, bpm, false, 0.0); // eff 0.1 < threshold
        CHECK(!w.chew && !w.burst && !w.tear, "weak beats trigger nothing");
    }
    { // styled (beat) chew finishes noticeably faster than a normal chew
        auto chewDuration = [](bool styled) {
            Params cp;
            cp.nearLive = true;
            cp.jerkiness = 0.0;
            RingBuffer ring(4000);
            int pushed = 0;
            for (int i = 0; i < 150; ++i) ring.push(solidFrame(2, 2, 1, 2, 3, pushed++));
            TemporalPlayer player(99);
            int64_t seq = -1;
            player.next(ring, cp, 30, false, seq);
            if (styled)
                player.forceChewStyled(1.5, 0.55);
            else
                player.forceChew();
            int ticks = 0;
            for (int i = 0; i < 250; ++i) {
                ring.push(solidFrame(2, 2, 1, 2, 3, pushed++));
                if (!player.next(ring, cp, 30, false, seq)) continue;
                if (player.chewing()) ++ticks;
            }
            return ticks;
        };
        int normal = chewDuration(false);
        int styled = chewDuration(true);
        CHECK(normal > 0 && styled > 0, "both chew styles engage");
        CHECK(styled < normal, "beat-styled chew is faster than a normal chew");
    }
    { // audio mode path: jerkiness=0 (no random phases) still resyncs after
      // a chew via the deterministic fast catch-up, back to the live edge
        Params cp;
        cp.nearLive = true;
        cp.jerkiness = 0.0;
        RingBuffer ring(4000);
        int pushed = 0;
        for (int i = 0; i < 150; ++i) ring.push(solidFrame(2, 2, 1, 2, 3, pushed++));
        TemporalPlayer player(7);
        int64_t seq = -1;
        player.next(ring, cp, 30, false, seq);
        player.forceChewStyled(1.5, 0.55);
        bool sawChew = false;
        for (int i = 0; i < 300; ++i) {
            ring.push(solidFrame(2, 2, 1, 2, 3, pushed++));
            if (player.next(ring, cp, 30, false, seq) && player.chewing()) sawChew = true;
        }
        CHECK(sawChew, "audio-mode chew engages at jerkiness=0");
        CHECK(!player.chewing(), "audio-mode chew finishes");
        CHECK(player.bufferedFrames(ring) <= 10.0,
              "deterministic resync returns to the live edge without random phases");
    }
}

static void testPng() {
    Frame f;
    f.w = 3; f.h = 2;
    f.rgb = {255, 0, 0, 0, 255, 0, 0, 0, 255, 10, 20, 30, 40, 50, 60, 70, 80, 90};
    auto png = encodePngRGB(f);
    CHECK(png.size() > 8 + 25, "png has IHDR");
    const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    CHECK(std::memcmp(png.data(), sig, 8) == 0, "png signature");
    // Walk chunks, verify CRCs, rebuild raw scanlines from stored blocks.
    std::vector<uint8_t> raw;
    bool sawIhdr = false, sawIdat = false, sawIend = false;
    size_t pos = 8;
    auto be32 = [&](size_t at) {
        return (uint32_t(png[at]) << 24) | (uint32_t(png[at + 1]) << 16) |
               (uint32_t(png[at + 2]) << 8) | png[at + 3];
    };
    while (pos + 12 <= png.size()) {
        uint32_t len = be32(pos);
        std::string type(reinterpret_cast<const char*>(&png[pos + 4]), 4);
        uint32_t storedCrc = be32(pos + 8 + len);
        CHECK(testCrc32(&png[pos + 4], 4 + len) == storedCrc, "png chunk CRC");
        if (type == "IHDR") {
            sawIhdr = true;
            CHECK(be32(pos + 8) == 3 && be32(pos + 12) == 2, "png IHDR dims");
        } else if (type == "IDAT") {
            sawIdat = true;
            const uint8_t* z = &png[pos + 8];
            CHECK(z[0] == 0x78 && z[1] == 0x01, "png zlib header");
            size_t zp = 2;
            size_t remaining = len;
            while (remaining > 6) { // stored blocks until the Adler tail
                uint8_t hdr = z[zp++];
                uint16_t blen = uint16_t(z[zp] | (z[zp + 1] << 8));
                zp += 4;
                raw.insert(raw.end(), z + zp, z + zp + blen);
                zp += blen;
                remaining = len - zp;
                if (hdr & 1) break;
            }
        } else if (type == "IEND") {
            sawIend = true;
        }
        pos += 12 + len;
    }
    CHECK(sawIhdr && sawIdat && sawIend, "png chunk set");
    std::vector<uint8_t> expectRaw = {0, 255, 0, 0, 0, 255, 0, 0, 0, 255,
                                      0, 10, 20, 30, 40, 50, 60, 70, 80, 90};
    CHECK(raw == expectRaw, "png stored scanlines round-trip");
}

namespace {
class FakeSource : public InputSource {
public:
    int calls = 0;
    bool stoppedFlag = false;
    bool readFrame(Frame& out) override {
        ++calls;
        out.w = 2;
        out.h = 2;
        out.rgb.assign(12, 77);
        return true;
    }
    void stop() override { stoppedFlag = true; }
    bool isLive() const override { return true; }
};
} // namespace

static void testJpeg() {
    auto checkMarkers = [&](const std::vector<uint8_t>& jpg, int w, int h, const char* msg) {
        bool ok = jpg.size() > 20 && jpg[0] == 0xFF && jpg[1] == 0xD8 && // SOI
                  jpg[jpg.size() - 2] == 0xFF && jpg[jpg.size() - 1] == 0xD9; // EOI
        // Find SOF0 and verify dimensions.
        bool sofOk = false;
        for (size_t i = 0; i + 9 < jpg.size(); ++i) {
            if (jpg[i] == 0xFF && jpg[i + 1] == 0xC0) {
                int hh = (jpg[i + 5] << 8) | jpg[i + 6];
                int ww = (jpg[i + 7] << 8) | jpg[i + 8];
                sofOk = (ww == w && hh == h);
                break;
            }
        }
        CHECK(ok && sofOk, msg);
    };
    Frame grad = gradientWithBlackCentre(64, 48);
    auto jpg = encodeJpegRGB(grad, 85);
    checkMarkers(jpg, 64, 48, "jpeg markers/dims for gradient frame");
    CHECK(jpg.size() < grad.rgb.size(), "jpeg smaller than raw RGB");
    checkMarkers(encodeJpegRGB(solidFrame(16, 16, 0, 0, 0), 75), 16, 16, "jpeg solid black");
    checkMarkers(encodeJpegRGB(solidFrame(16, 16, 255, 255, 255), 75), 16, 16, "jpeg solid white");
    checkMarkers(encodeJpegRGB(solidFrame(1, 1, 255, 0, 0), 75), 1, 1, "jpeg 1x1 red");
    checkMarkers(encodeJpegRGB(solidFrame(17, 9, 10, 200, 90), 50), 17, 9, "jpeg odd dims");
}

static void testSwitchableSource() {
    SourceOptions opts;
    opts.width = 2;
    opts.height = 2;
    opts.fps = 0; // no pacing in the demo generator
    auto* fake = new FakeSource();
    SwitchableSource sw(std::unique_ptr<InputSource>(fake), opts, /*startInDemo=*/true);
    std::string error;
    CHECK(sw.start(error), "switchable source starts in demo mode (primary lazy)");
    CHECK(sw.demoMode() && sw.effectiveDemo(), "switchable starts in demo mode");

    Frame out;
    CHECK(sw.readFrame(out) && !out.empty(), "demo frame generated while demo on");
    CHECK(fake->calls == 0, "primary not read while demo is on");

    sw.setDemoMode(false);
    CHECK(!sw.demoMode() && !sw.effectiveDemo(), "switchable reports live mode");
    CHECK(sw.readFrame(out) && out.rgb[0] == 77, "primary frame after switching to live");
    CHECK(fake->calls == 1, "primary read exactly once after going live");

    sw.setDemoMode(true);
    CHECK(sw.readFrame(out), "demo frame again after toggling back");
    CHECK(fake->calls == 1, "primary untouched while back in demo");

    sw.stop();
    CHECK(fake->stoppedFlag, "stop propagates to the primary source");
}

static void testParamsAndFormats() {
    Params p;
    applyParamsJson(p, "{\"intensity\":1.5,\"pixelate\":12,\"enabled\":false,\"bogus\":9}");
    CHECK(p.intensity == 1.5 && p.pixelate == 12 && !p.enabled, "params json partial update");
    applyParamsJson(p, "{\"intensity\":99,\"bufferSeconds\":-1,\"tear\":-4,\"nearLive\":false}");
    CHECK(p.intensity == 2.0 && p.bufferSeconds == 0.0 && p.tear == 0.0 && !p.nearLive,
          "params clamping (buffer may be 0 in near-live mode)");
    CHECK(paramsToJson(p).find("\"intensity\":2") != std::string::npos, "params json output");
    CHECK(paramsToJson(p).find("\"nearLive\":false") != std::string::npos, "params json nearLive");
    applyParamsJson(p, "{\"chewAmplitude\":0.8,\"chewFrequency\":0.25}");
    CHECK(p.chewAmplitude == 0.8 && p.chewFrequency == 0.25, "params json chew knobs");
    applyParamsJson(p, "{\"chewAmplitude\":7,\"chewFrequency\":-2}");
    CHECK(p.chewAmplitude == 1.0 && p.chewFrequency == 0.0, "params clamping chew knobs");
    CHECK(paramsToJson(p).find("\"chewAmplitude\":1") != std::string::npos, "params json chewAmplitude output");
    CHECK(paramsToJson(p).find("\"chewFrequency\":0") != std::string::npos, "params json chewFrequency output");
    applyParamsJson(p, "{\"fps\":45,\"bitrateKbps\":2500}");
    CHECK(p.fps == 45 && p.bitrateKbps == 2500, "params json fps/bitrate");
    applyParamsJson(p, "{\"fps\":1000,\"bitrateKbps\":-5}");
    CHECK(p.fps == 60 && p.bitrateKbps == 0, "params clamping fps/bitrate");
    applyParamsJson(p, "{\"fps\":1}");
    CHECK(p.fps == 5, "params fps minimum clamp");
    CHECK(paramsToJson(p).find("\"fps\":5") != std::string::npos, "params json fps output");
    applyParamsJson(p, "{\"verticalTear\":0.33,\"audioReactivity\":0.9}");
    CHECK(p.verticalTear == 0.33 && p.audioReactivity == 0.9, "params json verticalTear/audioReactivity");
    applyParamsJson(p, "{\"verticalTear\":9,\"audioReactivity\":-1}");
    CHECK(p.verticalTear == 1.0 && p.audioReactivity == 0.0, "params clamping verticalTear/audioReactivity");

    CHECK(isDevicePath("/dev/video0"), "device path detected");
    CHECK(!isDevicePath("/dev/video"), "bare prefix not a device");
    CHECK(!isDevicePath("video0"), "relative name not a device");

    SourceOptions so;
    so.width = 640; so.height = 480; so.fps = 30;
    auto devArgs = FFmpegSource::buildArgs("/dev/video0", so);
    CHECK(hasPair(devArgs, "-f", "v4l2") && hasPair(devArgs, "-video_size", "640x480"),
          "ffmpeg input args for camera");
    auto fileArgs = FFmpegSource::buildArgs("/tmp/in.mp4", so);
    CHECK(!hasPair(fileArgs, "-f", "v4l2"), "ffmpeg input args for file have no v4l2");
    bool hasPad = false;
    for (auto& a : fileArgs)
        if (a.find("pad=640:480") != std::string::npos) hasPad = true;
    CHECK(hasPad, "ffmpeg input scales+pads to target size");
    CHECK(fileArgs.back() == "pipe:1", "ffmpeg input writes rawvideo to stdout");

    CHECK(classifyOutput("none", false) == SinkKind::None, "classify none");
    CHECK(classifyOutput("/dev/video2", false) == SinkKind::Loopback, "classify loopback");
    CHECK(classifyOutput("/dev/video2", true) == SinkKind::RawDevice, "classify raw device");
    CHECK(classifyOutput("udp://127.0.0.1:1234", false) == SinkKind::Url, "classify url");
    CHECK(classifyOutput("out.mp4", false) == SinkKind::File, "classify file");

    SinkOptions ko;
    ko.width = 640; ko.height = 480; ko.fps = 30;
    ko.bitrateKbps = 2500;
    auto brArgs = FFmpegSink::buildArgs(SinkKind::File, "out.mp4", ko, "libx264", "");
    CHECK(hasPair(brArgs, "-b:v", "2500k"), "sink битрейт: -b:v 2500k для libx264");
    ko.bitrateKbps = 0;
    auto noBrArgs = FFmpegSink::buildArgs(SinkKind::File, "out.mp4", ko, "libx264", "");
    CHECK(!hasPair(noBrArgs, "-b:v", "2500k"), "sink битрейт 0 = дефолт энкодера");
    auto loopArgs = FFmpegSink::buildArgs(SinkKind::Loopback, "/dev/video2", ko, "", "v4l2loopback");
    CHECK(hasPair(loopArgs, "-f", "v4l2loopback") && loopArgs.back() == "/dev/video2",
          "ffmpeg loopback output args");
    auto fileOut = FFmpegSink::buildArgs(SinkKind::File, "out.mp4", ko, "libx264");
    CHECK(hasPair(fileOut, "-c:v", "libx264") && hasPair(fileOut, "-preset", "veryfast") &&
              fileOut.back() == "out.mp4",
          "ffmpeg file output args");
}

static void testYuyv() {
    Frame f;
    f.w = 2; f.h = 1;
    f.rgb = {0, 0, 0, 255, 255, 255}; // black, white
    auto y = rgbToYuyv(f);
    CHECK(y.size() == 4, "yuyv size");
    CHECK(y[0] == 16 && y[2] == 235, "yuyv black/white luma (BT.601 limited)");
    CHECK(y[1] == 128 && y[3] == 128, "yuyv neutral chroma");
    Frame red;
    red.w = 2; red.h = 1;
    red.rgb = {255, 0, 0, 255, 0, 0};
    auto yr = rgbToYuyv(red);
    CHECK(yr[0] > 60 && yr[0] < 100, "yuyv red luma");
    CHECK(yr[3] == 240, "yuyv red V saturates to clamp");
}

int main() {
    testRng();
    testRingBuffer();
    testPlayer();
    testEffects();
    testAudio();
    testJpeg();
    testSwitchableSource();
    testPng();
    testParamsAndFormats();
    testYuyv();
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
