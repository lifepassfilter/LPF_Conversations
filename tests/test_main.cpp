// Conversations — tests on synthetic signals.
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <algorithm>
#include <array>
#include <random>
#include <string>
#include <vector>
#include "../core/engine.h"

using namespace lpfd;

// ---------- allocation counter (to prove process() never allocates) ----------
static std::atomic<bool> g_countAllocs{false};
static std::atomic<long> g_allocs{0};
#if !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
void* operator new(std::size_t sz) {
    if (g_countAllocs) ++g_allocs;
    if (void* p = std::malloc(sz ? sz : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#define LPFD_ALLOC_CHECK 1
#endif

static int g_fail = 0, g_pass = 0;
#define CHECK(cond, ...)                                                      \
    do {                                                                      \
        if (cond) ++g_pass;                                                   \
        else { ++g_fail; std::printf("  FAIL %s:%d: ", __FILE__, __LINE__);   \
               std::printf(__VA_ARGS__); std::printf("\n"); }                 \
    } while (0)

static const double SR = 44100.0;

// ---------- signal helpers ----------
struct Note { double start, dur, hz, amp; };

static double midiToHz(double m) { return 440.0 * std::pow(2.0, (m - 69.0) / 12.0); }

// harmonic tone, 5 ms attack, exponential-ish release 20 ms at the end
static void addTone(std::vector<float>& buf, const Note& n, bool pluck = false) {
    const int s0 = (int)(n.start * SR), len = (int)(n.dur * SR);
    const int rel = (int)(0.02 * SR), att = (int)(0.005 * SR);
    double ph = 0.0;
    for (int i = 0; i < len + rel && s0 + i < (int)buf.size(); ++i) {
        double env = i < att ? (double)i / att : 1.0;
        if (pluck) env *= std::exp(-3.0 * i / SR);
        if (i >= len) env *= 1.0 - (double)(i - len) / rel;
        double v = 0.0;
        for (int k = 1; k <= 6; ++k) v += std::sin(k * ph) / k;
        buf[s0 + i] += (float)(n.amp * env * v * 0.6);
        ph += 2.0 * M_PI * n.hz / SR;
    }
}

static void addNoise(std::vector<float>& buf, double start, double dur, double amp,
                     bool bright, uint32_t seed) {
    std::mt19937 rng(seed);
    std::normal_distribution<float> nd(0.f, 1.f);
    const int s0 = (int)(start * SR), len = (int)(dur * SR);
    float lp = 0.f, lp2 = 0.f, prev = 0.f;
    for (int i = 0; i < len && s0 + i < (int)buf.size(); ++i) {
        float w = nd(rng);
        float v;
        if (bright) { v = w - prev; prev = w; }          // high-pass-ish
        else { lp += 0.03f * (w - lp); lp2 += 0.03f * (lp - lp2); v = lp2 * 10.f; } // low-pass
        float env = std::min(1.f, i / (float)(0.003 * SR));
        buf[s0 + i] += (float)(amp * env * v);
    }
}

static std::vector<HeardEvent> analyse(const std::vector<float>& sig, AnalyzerSettings st = {}) {
    Analyzer a;
    a.prepare(SR);
    a.setSettings(st);
    std::vector<HeardEvent> out;
    const int B = 256;
    for (int64_t pos = 0; pos < (int64_t)sig.size(); pos += B) {
        int n = (int)std::min<int64_t>(B, sig.size() - pos);
        a.process(sig.data() + pos, n, pos);
        for (int i = 0; i < a.numEvents(); ++i) out.push_back(a.event(i));
        a.clearEvents();
    }
    return out;
}

static std::vector<HeardEvent> starts(const std::vector<HeardEvent>& ev) {
    std::vector<HeardEvent> s;
    for (auto& e : ev) if (e.type == HeardEvent::Start) s.push_back(e);
    return s;
}

// ---------- MIDI capture ----------
struct Midi { int64_t t; bool on; int ch, pitch, vel; };
struct Capture : MidiSink {
    std::vector<Midi> ev;
    int64_t base = 0;
    Capture() { ev.reserve(100000); bends.reserve(100000); }
    void noteOn(int o, int ch, int p, int v) override { ev.push_back({base + o, true, ch, p, v}); }
    void noteOff(int o, int ch, int p) override { ev.push_back({base + o, false, ch, p, 0}); }
    struct Bend { int64_t t; int ch, v; };
    std::vector<Bend> bends;
    void pitchBend(int o, int ch, int v) override { bends.push_back({base + o, ch, v}); }
};

static Capture runEngine(Engine& e, std::vector<float> sig, int B = 256,
                         Transport tr = {}, bool countAllocs = false) {
    Capture cap;
    sig.resize(sig.size() + (size_t)(SR * 10.0), 0.f); // let every answer finish
    for (int64_t pos = 0; pos < (int64_t)sig.size(); pos += B) {
        int n = (int)std::min<int64_t>(B, sig.size() - pos);
        cap.base = pos;
        if (tr.valid) tr.ppqAtBlockStart = pos / (SR * 60.0 / tr.bpm);
        if (countAllocs) g_countAllocs = true;
        e.process(sig.data() + pos, n, tr, cap);
        g_countAllocs = false;
    }
    // keep going in silence until the last answer is over (answers can be long)
    std::vector<float> zeros((size_t)B, 0.f);
    for (int64_t pos = (int64_t)sig.size(), lim = pos + (int64_t)(SR * 180.0); e.answering() && pos < lim; pos += B) {
        cap.base = pos;
        if (tr.valid) tr.ppqAtBlockStart = pos / (SR * 60.0 / tr.bpm);
        e.process(zeros.data(), B, tr, cap);
    }
    return cap;
}

static std::vector<Midi> ons(const Capture& c) {
    std::vector<Midi> r;
    for (auto& m : c.ev) if (m.on) r.push_back(m);
    return r;
}

static bool balanced(const Capture& c, std::string& why) {
    int sounding[16][128] = {};
    int64_t lastT = -1;
    for (auto& m : c.ev) {
        if (m.t < lastT) { why = "events out of order"; return false; }
        lastT = m.t;
        if (m.on) {
            if (sounding[m.ch - 1][m.pitch]) { why = "note-on while already sounding"; return false; }
            sounding[m.ch - 1][m.pitch] = 1;
        } else {
            sounding[m.ch - 1][m.pitch] = 0;
        }
    }
    for (int c2 = 0; c2 < 16; ++c2)
        for (int p = 0; p < 128; ++p)
            if (sounding[c2][p]) { why = "stuck note " + std::to_string(p); return false; }
    return true;
}

// a simple melody
static std::vector<Note> melody(double t0, int count, double step, double dur,
                                const std::vector<int>& pitches, double amp = 0.3) {
    std::vector<Note> v;
    for (int i = 0; i < count; ++i)
        v.push_back({t0 + i * step, dur, midiToHz(pitches[i % pitches.size()]), amp});
    return v;
}

// =====================================================================
static void testPitchAccuracy() {
    std::printf("[pitch accuracy & latency]\n");
    const double freqs[] = {82.41, 110.0, 196.0, 329.63, 440.0, 880.0, 1318.5};
    double worstLat = 0.0;
    for (double hz : freqs) {
        std::vector<float> sig((size_t)(SR * 0.8), 0.f);
        addTone(sig, {0.2, 0.35, hz, 0.3});
        auto s = starts(analyse(sig));
        const double truth = 69.0 + 12.0 * std::log2(hz / 440.0);
        CHECK(s.size() == 1, "%.1f Hz: %zu starts", hz, s.size());
        if (s.empty()) continue;
        CHECK(s[0].pitched, "%.1f Hz not pitched", hz);
        CHECK(std::fabs(s[0].pitch - truth) < 0.3, "%.1f Hz: got %.2f want %.2f", hz, s[0].pitch, truth);
        const double onErr = (s[0].time / SR - 0.2) * 1000.0;
        const double lat = (s[0].commitTime / SR - 0.2) * 1000.0;
        CHECK(std::fabs(onErr) < 12.0, "%.1f Hz: onset error %.1f ms", hz, onErr);
        worstLat = std::max(worstLat, lat);
        std::printf("  %7.1f Hz -> %.2f (truth %.2f) onset %+.1f ms, sure after %.1f ms\n", hz,
                    s[0].pitch, truth, onErr, lat);
    }
    CHECK(worstLat < 60.0, "worst commit latency %.1f ms", worstLat);
}

static void testMelodyAndRepeats() {
    std::printf("[melody, repeated plucks, legato]\n");
    {
        std::vector<int> pitches = {60, 62, 64, 67, 69, 67, 64, 62};
        std::vector<float> sig((size_t)(SR * 2.5), 0.f);
        for (auto& n : melody(0.1, 8, 0.25, 0.2, pitches)) addTone(sig, n);
        auto s = starts(analyse(sig));
        CHECK(s.size() == 8, "melody: %zu starts", s.size());
        int good = 0;
        for (size_t i = 0; i < s.size() && i < 8; ++i)
            if (std::fabs(s[i].pitch - pitches[i]) < 0.4) ++good;
        CHECK(good == 8, "melody: %d/8 pitches right", good);
    }
    {
        // same note plucked 6 times, no silence between
        std::vector<float> sig((size_t)(SR * 2.0), 0.f);
        for (int i = 0; i < 6; ++i) addTone(sig, {0.1 + i * 0.25, 0.25, 196.0, 0.3}, true);
        auto s = starts(analyse(sig));
        CHECK(s.size() == 6, "repeated plucks: %zu starts", s.size());
    }
    {
        // legato: continuous phase, pitch jumps without amplitude dip
        std::vector<float> sig((size_t)(SR * 1.2), 0.f);
        double ph = 0.0;
        for (int i = (int)(0.1 * SR); i < (int)(1.0 * SR); ++i) {
            double hz = i < (int)(0.55 * SR) ? 220.0 : 293.66;
            double env = std::min(1.0, (i - 0.1 * SR) / (0.005 * SR));
            double v = 0;
            for (int k = 1; k <= 6; ++k) v += std::sin(k * ph) / k;
            sig[i] = (float)(0.2 * env * v);
            ph += 2.0 * M_PI * hz / SR;
        }
        auto s = starts(analyse(sig));
        CHECK(s.size() == 2, "legato: %zu starts", s.size());
        if (s.size() == 2) CHECK(std::fabs(s[1].pitch - 62.0) < 0.4, "legato 2nd pitch %.2f", s[1].pitch);
    }
}

static void testExpressive() {
    std::printf("[fast re-plucks, vibrato]\n");
    {
        std::vector<float> sig((size_t)(SR * 2.0), 0.f);
        for (int i = 0; i < 8; ++i) addTone(sig, {0.1 + i * 0.15, 0.15, 146.83, 0.3}, true);
        auto s = starts(analyse(sig));
        CHECK(s.size() == 8, "re-plucks every 150 ms: %zu starts", s.size());
    }
    {
        std::vector<float> sig((size_t)(SR * 2.0), 0.f);
        double ph = 0.0;
        for (int i = (int)(0.1 * SR); i < (int)(1.6 * SR); ++i) {
            double t = i / SR;
            double hz = 261.63 * std::pow(2.0, 0.4 / 12.0 * std::sin(2 * M_PI * 5.5 * t));
            double env = std::min(1.0, (i - 0.1 * SR) / (0.005 * SR));
            double v = 0;
            for (int k = 1; k <= 6; ++k) v += std::sin(k * ph) / k;
            sig[i] = (float)(0.2 * env * v);
            ph += 2.0 * M_PI * hz / SR;
        }
        auto s = starts(analyse(sig));
        CHECK(s.size() == 1, "vibrato +-0.4 st: %zu starts", s.size());
    }
}

static uint32_t g_seed = 9;
static void testRobustness() {
    std::printf("[quiet playing, background noise, 48/96 kHz]\n");
    std::vector<int> pitches = {55, 59, 62, 66, 64, 60, 57, 52};
    for (double amp : {0.3, 0.02}) {
        std::vector<float> sig((size_t)(SR * 2.5), 0.f);
        addNoise(sig, 0.0, 2.5, amp * 0.03, true, g_seed);   // ~ -30 dB below the notes
        for (auto& n : melody(0.1, 8, 0.25, 0.2, pitches, amp)) addTone(sig, n);
        AnalyzerSettings st;
        st.gateDb = amp > 0.1 ? -32.f : -55.f;   // gate set just above the room noise
        auto s = starts(analyse(sig, st));
        int good = 0;
        for (size_t i = 0; i < s.size() && i < 8; ++i)
            if (s[i].pitched && std::fabs(s[i].pitch - pitches[i]) < 0.4) ++good;
        CHECK(s.size() == 8 && good == 8, "amp %.2f + noise: %zu starts, %d right", amp, s.size(), good);
    }
    for (double sr : {48000.0, 96000.0}) {
        Analyzer a; a.prepare(sr);
        std::vector<float> sig((size_t)(sr * 1.0), 0.f);
        double ph = 0;
        for (int i = (int)(0.2 * sr); i < (int)(0.6 * sr); ++i) {
            double v = 0; for (int k = 1; k <= 6; ++k) v += std::sin(k * ph) / k;
            sig[i] = (float)(0.2 * std::min(1.0, (i - 0.2 * sr) / (0.005 * sr)) * v);
            ph += 2 * M_PI * 220.0 / sr;
        }
        std::vector<HeardEvent> ev;
        for (int64_t p = 0; p < (int64_t)sig.size(); p += 512) {
            a.process(sig.data() + p, (int)std::min<int64_t>(512, sig.size() - p), p);
            for (int i = 0; i < a.numEvents(); ++i) if (a.event(i).type == HeardEvent::Start) ev.push_back(a.event(i));
            a.clearEvents();
        }
        CHECK(ev.size() == 1 && std::fabs(ev[0].pitch - 57.f) < 0.3, "%.0f Hz: %zu starts", sr, ev.size());
    }
}

static void testNoiseAndSilence() {
    std::printf("[noise / brightness, silence]\n");
    std::vector<float> sig((size_t)(SR * 1.5), 0.f);
    addNoise(sig, 0.2, 0.3, 0.15, false, 1);
    addNoise(sig, 0.9, 0.3, 0.15, true, 2);
    auto s = starts(analyse(sig));
    CHECK(s.size() == 2, "noise: %zu starts", s.size());
    if (s.size() == 2) {
        CHECK(!s[0].pitched && !s[1].pitched, "noise flagged pitched");
        CHECK(s[1].pitch > s[0].pitch + 12.f, "bright %.1f should be well above dark %.1f",
              s[1].pitch, s[0].pitch);
        std::printf("  dark noise -> %.1f (centroid %.0f Hz), bright -> %.1f (%.0f Hz)\n",
                    s[0].pitch, s[0].centroidHz, s[1].pitch, s[1].centroidHz);
    }
    std::vector<float> quiet((size_t)(SR * 1.0), 0.f);
    addNoise(quiet, 0.0, 1.0, 0.0003, true, 3); // ~ -70 dB
    CHECK(starts(analyse(quiet)).empty(), "events on near-silence");
}

static Engine makeEngine(Params p) {
    Engine e;
    e.prepare(SR);
    e.setParams(p);
    e.setSeed(1234);
    return e;
}

static void testReflex() {
    std::printf("[reactivity: reflex]\n");
    Params p;
    p.patience = 0.05f; p.interruption = 1.f; p.length = 1.f;
    Engine e = makeEngine(p);
    std::vector<int> pitches = {60, 64, 67, 72, 67, 64};
    std::vector<float> sig((size_t)(SR * 3.0), 0.f);
    auto mel = melody(0.2, 6, 0.4, 0.3, pitches);
    for (auto& n : mel) addTone(sig, n);
    auto cap = runEngine(e, sig);
    auto o = ons(cap);
    CHECK(o.size() == 6, "reflex: %zu answer notes for 6 heard", o.size());
    double worst = 0;
    for (auto& n : mel) {
        double best = 1e9;
        for (auto& m : o) {
            double d = m.t / SR - n.start;
            if (d >= 0 && d < best) best = d;
        }
        worst = std::max(worst, best);
    }
    std::printf("  worst delay heard->answered: %.1f ms\n", worst * 1000.0);
    CHECK(worst < 0.06, "reflex delay %.1f ms", worst * 1000.0);
    std::string why;
    CHECK(balanced(cap, why), "reflex: %s", why.c_str());
}

static void testListenMode() {
    std::printf("[reactivity: waits for the end of the phrase]\n");
    Params p;
    p.patience = 1.f; p.interruption = 0.f; p.length = 1.f;
    Engine e = makeEngine(p);
    std::vector<int> pitches = {57, 60, 62, 64, 62, 60, 57, 55};
    std::vector<float> sig((size_t)(SR * 8.0), 0.f);
    for (auto& n : melody(0.2, 8, 0.25, 0.2, pitches)) addTone(sig, n);
    // phrase ends at ~2.2 s
    auto cap = runEngine(e, sig);
    auto o = ons(cap);
    CHECK(!o.empty(), "listen: no answer");
    if (!o.empty()) {
        const double first = o[0].t / SR;
        std::printf("  phrase ends 2.22 s, answer starts %.2f s (wait %.2f s), %zu notes\n",
                    first, first - 2.22, o.size());
        CHECK(first > 2.22 + e.silenceWaitSeconds() - 0.1, "answered too early at %.2f", first);
        CHECK(first < 2.22 + e.silenceWaitSeconds() + 0.15, "answered too late at %.2f", first);
    }
    CHECK(o.size() == 8, "listen: %zu notes, expected 8 (length 1)", o.size());
    std::string why;
    CHECK(balanced(cap, why), "listen: %s", why.c_str());
}

static void testInterjection() {
    std::printf("[reactivity: answers mid-phrase]\n");
    Params p;
    p.patience = 0.5f; p.interruption = 1.f; p.length = 1.f;
    Engine e = makeEngine(p);
    std::vector<float> sig((size_t)(SR * 4.0), 0.f);
    std::vector<int> pitches = {60, 62, 63, 65, 67, 68, 70, 72, 70, 68, 67, 65};
    for (auto& n : melody(0.2, 12, 0.2, 0.15, pitches)) addTone(sig, n);
    auto cap = runEngine(e, sig);
    auto o = ons(cap);
    int during = 0;
    for (auto& m : o) if (m.t / SR < 2.6) ++during;
    std::printf("  needs %d notes, answered %d notes while you were playing\n", e.eventsNeeded(), during);
    CHECK(during > 0, "should talk while the phrase goes on");
}

static void testYield() {
    std::printf("[politeness: stops when you start again]\n");
    Params p;
    p.patience = 0.1f; p.interruption = 0.f; p.length = 2.f;
    Engine e = makeEngine(p);
    std::vector<float> sig((size_t)(SR * 6.0), 0.f);
    std::vector<int> pitches = {60, 64, 67, 64};
    for (auto& n : melody(0.2, 4, 0.3, 0.25, pitches)) addTone(sig, n);   // ends ~1.4 s
    // answer: 8 notes from ~1.5 s; player resumes at 1.9 s
    for (auto& n : melody(1.9, 4, 0.3, 0.25, pitches)) addTone(sig, n);   // ends ~3.1 s
    auto cap = runEngine(e, sig);
    auto o = ons(cap);
    int before = 0, overlap = 0;
    for (auto& m : o) {
        double t = m.t / SR;
        if (t < 1.9) ++before;
        else if (t > 1.95 && t < 3.1) ++overlap;
    }
    // sounding at 1.96 s?
    int sounding[128] = {};
    for (auto& m : cap.ev) {
        if (m.t / SR > 1.96) break;
        sounding[m.pitch] = m.on ? 1 : 0;
    }
    int still = 0;
    for (int v : sounding) still += v;
    std::printf("  %d notes before you resumed, %d while you played, %d still sounding\n", before,
                overlap, still);
    CHECK(before > 0, "should have started answering");
    CHECK(overlap == 0, "kept talking over you (%d notes)", overlap);
    CHECK(still == 0, "%d notes still sounding after you resumed", still);
    std::string why;
    CHECK(balanced(cap, why), "yield: %s", why.c_str());
}

static void testRangeScaleBalance() {
    std::printf("[range, scale lock, note balance]\n");
    Params p;
    p.patience = 0.3f; p.interruption = 0.5f; p.length = 2.f;
    p.rangeLow = 48; p.rangeHigh = 72; p.scaleLock = 1.f; p.contrast = 0.6f;
    p.fidelity = 0.3f;
    Engine e = makeEngine(p);
    // C major pentatonic: C D E G A
    std::vector<int> pitches = {60, 62, 64, 67, 69, 72, 69, 67, 64, 62, 60, 57};
    std::vector<float> sig((size_t)(SR * 12.0), 0.f);
    for (int r = 0; r < 3; ++r)
        for (auto& n : melody(0.2 + r * 3.5, 12, 0.18, 0.15, pitches)) addTone(sig, n);
    auto cap = runEngine(e, sig);
    auto o = ons(cap);
    int outRange = 0, outScale = 0;
    for (auto& m : o) {
        if (m.pitch < 48 || m.pitch > 72) ++outRange;
        int pc = m.pitch % 12;
        if (!(pc == 0 || pc == 2 || pc == 4 || pc == 7 || pc == 9)) ++outScale;
    }
    std::printf("  %zu answer notes, %d out of range, %d out of scale\n", o.size(), outRange, outScale);
    CHECK(!o.empty(), "no answer");
    CHECK(outRange == 0, "%d out of range", outRange);
    CHECK(outScale == 0, "%d out of scale", outScale);
    std::string why;
    CHECK(balanced(cap, why), "balance: %s", why.c_str());
}

static void testFidelity() {
    std::printf("[fidelity: quotes what you played]\n");
    Params p;
    p.fidelity = 1.f; p.contrast = 0.f; p.scaleLock = 0.f; p.memory = 1.f;
    Engine e = makeEngine(p);
    std::vector<int> motif = {62, 65, 69, 67, 64, 60};
    std::vector<float> sig((size_t)(SR * 6.0), 0.f);
    for (auto& n : melody(0.2, 24, 0.2, 0.15, motif)) addTone(sig, n);
    runEngine(e, sig);
    GenNote g[16];
    int k = e.generate(12, g, 16);
    // intervals of the motif (cyclic)
    std::vector<int> iv;
    for (size_t i = 0; i < motif.size(); ++i)
        iv.push_back(motif[(i + 1) % motif.size()] - motif[i]);
    int fit = 0;
    for (int i = 1; i < k; ++i) {
        int d = g[i].pitch - g[i - 1].pitch;
        for (int x : iv) if (d == x || d == x + 12 || d == x - 12) { ++fit; break; }
    }
    std::printf("  %d/%d answer intervals come from the motif\n", fit, k - 1);
    CHECK(k == 12, "generated %d", k);
    CHECK(fit == k - 1, "only %d/%d intervals from motif", fit, k - 1);
}

static void testGrid() {
    std::printf("[grid sync]\n");
    Params p;
    p.patience = 0.05f; p.interruption = 1.f; p.grid = 3;
    Engine e = makeEngine(p);
    std::vector<float> sig((size_t)(SR * 3.0), 0.f);
    for (auto& n : melody(0.13, 6, 0.37, 0.2, {60, 63, 67})) addTone(sig, n);
    Transport tr; tr.valid = true; tr.playing = true; tr.bpm = 120.0;
    auto cap = runEngine(e, sig, 256, tr);
    const double step = SR * 60.0 / 120.0 / 4.0;
    int off = 0;
    auto o = ons(cap);
    for (auto& m : o) {
        double r = std::fmod((double)m.t, step);
        if (std::min(r, step - r) > 1.0) ++off;
    }
    CHECK(!o.empty(), "grid: no notes");
    CHECK(off == 0, "grid: %d notes off the 1/16 grid", off);
}

static void testNoAllocAndFuzz(uint32_t seed = 7) {
    std::printf("[real-time safety, fuzz seed %u]\n", seed);
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> u(0.f, 1.f);
    for (int run = 0; run < 12; ++run) {
        Params p;
        p.patience = u(rng); p.interruption = u(rng); p.length = 0.25f + 1.75f * u(rng);
        p.memory = u(rng); p.fidelity = u(rng); p.contrast = u(rng); p.scaleLock = u(rng);
        p.rangeLow = 20 + (int)(u(rng) * 60); p.rangeHigh = p.rangeLow + (int)(u(rng) * 50);
        p.sensitivity = u(rng); p.grid = run % 5; p.channel = 1 + run % 16;
        p.bright = run % 3 == 1; p.randomness = u(rng); p.humanize = u(rng);
        p.velMode = run % 4; p.velAmount = 2.f * u(rng); p.velAuto = run % 3 != 0;
        p.scaleMode = run % 4; p.scaleRoot = run % 12; p.scaleType = run % 11; p.scaleCustom = (int)(u(rng) * 4095);
        p.groove = run % 3 ? u(rng) : 1.f;
        p.sustain = u(rng); p.bend = run % 2 ? u(rng) : 0.f; p.bendRange = run % 3 ? 2 : 12;
        if (run % 4 == 3) { p.lowCutHz = 40.f + 400.f * u(rng); p.highCutHz = p.lowCutHz * (2.f + 30.f * u(rng)); }
        Engine e = makeEngine(p);
        std::vector<float> sig((size_t)(SR * 6.0), 0.f);
        for (int i = 0; i < 40; ++i) {
            double t = u(rng) * 5.5;
            if (u(rng) < 0.6f) addTone(sig, {t, 0.05 + 0.4 * u(rng), 60.0 + 1500.0 * u(rng), 0.05 + 0.3 * u(rng)}, u(rng) < 0.5f);
            else addNoise(sig, t, 0.05 + 0.3 * u(rng), 0.1 * u(rng), u(rng) < 0.5f, run * 100 + i);
        }
        if (run == 5) for (int i = 1000; i < 1200; ++i) sig[i] = NAN;
        if (run == 6) for (auto& s : sig) s *= 8.f;  // clipping-level input
        Transport tr; tr.valid = run % 2 == 0; tr.playing = true; tr.bpm = 90 + run * 7;
        g_allocs = 0;
        int B = 32 << (run % 5);
        auto cap = runEngine(e, sig, B, tr, true);
        Capture& all = cap;
        std::string why;
        const bool ok = balanced(all, why);
        CHECK(ok, "fuzz run %d: %s", run, why.c_str());
        CHECK(cap.bends.empty() || cap.bends.back().v == 8192, "fuzz run %d: pitch bend left at %d", run, cap.bends.back().v);
        // (with Bends off, pitch bend still carries its own glides, and ends centred)
        if (!ok && std::getenv("LPFD_FUZZ_DEBUG")) {
            const int sp = std::atoi(why.c_str() + why.find_last_of(' ') + 1);
            for (auto& m : all.ev) if (m.pitch == sp) std::printf("    %10lld %s ch%d p%d v%d\n", (long long)m.t, m.on ? "ON " : "off", m.ch, m.pitch, m.vel);
            std::printf("    total samples %zu, events %zu\n", sig.size(), all.ev.size());
        }
#ifdef LPFD_ALLOC_CHECK
        CHECK(g_allocs == 0, "fuzz run %d: %ld allocations in process()", run, (long)g_allocs);
#endif
    }
}

// ---- v0.2: bright mode, harmony, randomness, humanize ----
static void addSine(std::vector<float>& buf, double start, double dur, double hz0, double hz1, double amp) {
    const int s0 = (int)(start * SR), len = (int)(dur * SR), ramp = (int)(0.003 * SR);
    double ph = 0.0;
    for (int i = 0; i < len && s0 + i < (int)buf.size(); ++i) {
        double env = std::min(1.0, std::min((double)i / ramp, (double)(len - i) / ramp));
        double hz = hz0 * std::pow(hz1 / hz0, (double)i / len);
        buf[s0 + i] += (float)(amp * env * std::sin(ph));
        ph += 2.0 * M_PI * hz / SR;
    }
}

static std::vector<HeardEvent> analyseBright(const std::vector<float>& sig) {
    AnalyzerSettings st; st.bright = true;
    return analyse(sig, st);
}

static void testBright() {
    std::printf("[bright mode: birds and voices]\n");
    for (double hz : {2500.0, 4200.0, 6000.0, 9000.0}) {
        std::vector<float> sig((size_t)(SR * 0.6), 0.f);
        addSine(sig, 0.1, 0.2, hz, hz, 0.2);
        auto s = starts(analyseBright(sig));
        const double truth = 69.0 + 12.0 * std::log2(hz / 440.0);
        CHECK(s.size() == 1 && s[0].pitched && std::fabs(s[0].pitch - truth) < 0.35,
              "whistle %.0f Hz: %zu starts, pitch %.2f (truth %.2f)", hz, s.size(),
              s.empty() ? 0.f : s[0].pitch, truth);
        if (!s.empty())
            std::printf("  whistle %5.0f Hz -> %.2f (truth %.2f), sure after %.1f ms\n", hz, s[0].pitch,
                        truth, (s[0].commitTime / SR - 0.1) * 1000.0);
    }
    {
        // trill: 14 notes of 30 ms, 12 ms apart, alternating 4.0 / 4.6 kHz
        std::vector<float> sig((size_t)(SR * 1.0), 0.f);
        for (int i = 0; i < 14; ++i) addSine(sig, 0.1 + i * 0.042, 0.030, i % 2 ? 4600.0 : 4000.0, i % 2 ? 4600.0 : 4000.0, 0.2);
        auto sb = starts(analyseBright(sig));
        auto si = starts(analyse(sig));
        std::printf("  trill of 14 notes: bright hears %zu, instrument mode hears %zu\n", sb.size(), si.size());
        CHECK(sb.size() >= 13, "trill: bright heard %zu of 14", sb.size());
    }
    {
        // rising chirp 2 -> 4 kHz in 200 ms: heard as a contour of several notes
        std::vector<float> sig((size_t)(SR * 0.6), 0.f);
        addSine(sig, 0.1, 0.2, 2000.0, 4000.0, 0.2);
        auto s = starts(analyseBright(sig));
        bool rising = s.size() >= 3;
        for (size_t i = 1; i < s.size(); ++i) rising = rising && s[i].pitch > s[i - 1].pitch;
        std::printf("  chirp 2->4 kHz: %zu notes\n", s.size());
        CHECK(rising, "chirp: %zu notes, should be >= 3 and rising", s.size());
    }
    {
        // sung syllables around 150-250 Hz, 90 ms each
        std::vector<int> pitches = {50, 52, 55, 57, 55, 52};
        std::vector<float> sig((size_t)(SR * 1.2), 0.f);
        for (auto& n : melody(0.1, 6, 0.13, 0.09, pitches, 0.25)) addTone(sig, n);
        auto s = starts(analyseBright(sig));
        int good = 0;
        for (size_t i = 0; i < s.size() && i < 6; ++i) if (std::fabs(s[i].pitch - pitches[i]) < 0.4) ++good;
        CHECK(s.size() == 6 && good == 6, "syllables: %zu starts, %d right", s.size(), good);
    }
}

struct NullSink : MidiSink {
    void noteOn(int, int, int, int) override {}
    void noteOff(int, int, int) override {}
};

static Harmony listen(const std::vector<float>& sig) {
    Params p; p.respond = false;
    Engine e = makeEngine(p);
    NullSink n;
    Transport tr;
    for (int64_t pos = 0; pos < (int64_t)sig.size(); pos += 256)
        e.process(sig.data() + pos, (int)std::min<int64_t>(256, sig.size() - pos), tr, n);
    e.updateHarmony();
    return e.harmony();
}

static std::string chordName(const Harmony& h) {
    return h.chordRoot < 0 ? "?" : std::string(Harmony::pcLetter(h.chordRoot)) + Harmony::chordSuffix(h.chord);
}
static std::string keyName(const Harmony& h) {
    return h.keyRoot < 0 ? "?" : std::string(Harmony::pcName(h.keyRoot)) + " " + Harmony::scaleName(h.scale);
}

static void testHarmony() {
    std::printf("[scale and chord detection]\n");
    struct C { const char* name; std::vector<int> notes; int root, type, alt; };
    std::vector<C> chords = {
        {"C (strummed)", {48, 52, 55, 60}, 0, Harmony::Maj, -1},
        {"Am (strummed)", {45, 52, 57, 60, 64}, 9, Harmony::Min, Harmony::Min7},
        {"G7 (strummed)", {43, 47, 50, 53, 55}, 7, Harmony::Dom7, -1},
        {"Fmaj7 (strummed)", {41, 48, 52, 57, 60}, 5, Harmony::Maj7, -1},
    };
    for (auto& c : chords) {
        std::vector<float> sig((size_t)(SR * 2.0), 0.f);
        for (int i = 0; i < (int)c.notes.size(); ++i)
            addTone(sig, {0.1 + i * 0.015, 1.6, midiToHz(c.notes[i]), 0.12}, true);
        Harmony h = listen(sig);
        std::printf("  %-18s -> %s\n", c.name, chordName(h).c_str());
        CHECK(h.chordRoot == c.root && (h.chord == c.type || h.chord == c.alt), "%s detected as %s", c.name,
              chordName(h).c_str());
    }
    {
        // chord change: C then G, the detection follows
        std::vector<float> sig((size_t)(SR * 3.2), 0.f);
        for (int i = 0; i < 4; ++i) addTone(sig, {0.1 + i * 0.015, 1.4, midiToHz(std::vector<int>{48, 52, 55, 60}[i]), 0.12}, true);
        for (int i = 0; i < 4; ++i) addTone(sig, {1.6 + i * 0.015, 1.4, midiToHz(std::vector<int>{43, 47, 50, 55}[i]), 0.12}, true);
        Harmony h = listen(sig);
        std::printf("  %-18s -> %s\n", "C then G", chordName(h).c_str());
        CHECK(h.chordRoot == 7 && h.chord == Harmony::Maj, "C then G detected as %s", chordName(h).c_str());
    }
    {
        // a melody over a held Dm7 pad: the pitch tracker can hear a 'missing fundamental' (Bb),
        // the spectrum knows better
        std::vector<float> sig((size_t)(SR * 3.05), 0.f);
        for (int n : {50, 57, 62, 65}) addTone(sig, {0.0, 3.0, midiToHz(n), 0.05});
        for (auto& n : melody(0.0, 12, 0.25, 0.2, {62, 65, 69, 72, 69, 67, 65, 64, 62, 60, 62, 65}, 0.15)) addTone(sig, n);
        Harmony h = listen(sig);
        std::printf("  %-18s -> %s\n", "melody over Dm7", chordName(h).c_str());
        CHECK(h.chordRoot == 2 && (h.chord == Harmony::Min || h.chord == Harmony::Min7),
              "melody over Dm7 pad detected as %s", chordName(h).c_str());
    }
    {
        // arpeggiated Am7, monophonic
        std::vector<float> sig((size_t)(SR * 2.5), 0.f);
        for (auto& n : melody(0.1, 8, 0.25, 0.22, {57, 60, 64, 67})) addTone(sig, n);
        Harmony h = listen(sig);
        std::printf("  %-18s -> %s\n", "Am7 (arpeggio)", chordName(h).c_str());
        CHECK(h.chordRoot == 9 && (h.chord == Harmony::Min7 || h.chord == Harmony::Min) ,
              "Am7 arpeggio detected as %s", chordName(h).c_str());
    }
    struct S { const char* name; std::vector<int> mel; uint16_t mask; };
    // D dorian melody (white keys centred on D) and A harmonic minor (with G#)
    std::vector<S> scales = {
        {"D dorian melody", {62, 64, 65, 67, 69, 71, 72, 74, 72, 69, 65, 62, 64, 62, 69, 62}, 0b101010110101},
        {"A harm. minor", {57, 59, 60, 62, 64, 65, 68, 69, 68, 64, 60, 57, 59, 68, 69, 57}, 0},
    };
    // A harmonic minor = pcs 9 11 0 2 4 5 8
    scales[1].mask = (1 << 9) | (1 << 11) | (1 << 0) | (1 << 2) | (1 << 4) | (1 << 5) | (1 << 8);
    for (auto& sc : scales) {
        std::vector<float> sig((size_t)(SR * 5.0), 0.f);
        for (auto& n : melody(0.1, 16, 0.25, 0.22, sc.mel)) addTone(sig, n);
        Harmony h = listen(sig);
        std::printf("  %-18s -> %s\n", sc.name, keyName(h).c_str());
        CHECK(h.scaleMask == sc.mask, "%s: mask %03x want %03x (%s)", sc.name, h.scaleMask, sc.mask, keyName(h).c_str());
    }
}

static void testRandomAndHumanize() {
    std::printf("[randomness and humanize]\n");
    std::vector<int> penta = {60, 62, 64, 67, 69, 72, 69, 67, 64, 62, 60, 57};
    std::vector<float> sig((size_t)(SR * 14.0), 0.f);
    for (int r = 0; r < 3; ++r)
        for (auto& n : melody(0.2 + r * 4.0, 12, 0.18, 0.15, penta)) addTone(sig, n);
    auto run = [&](float rnd, float hum) {
        Params p;
        p.patience = 0.3f; p.interruption = 0.f; p.length = 1.5f;
        p.scaleLock = 1.f; p.randomness = rnd; p.humanize = hum;
        Engine e = makeEngine(p);
        return runEngine(e, sig);
    };
    auto plain = ons(run(0.f, 0.f)), wild = ons(run(1.f, 0.f));
    int outScale = 0;
    for (auto& m : wild) {
        const int pc = m.pitch % 12;
        if (!(pc == 0 || pc == 2 || pc == 4 || pc == 7 || pc == 9)) ++outScale;
    }
    int same = 0;
    for (size_t i = 0; i < std::min(plain.size(), wild.size()); ++i) same += plain[i].pitch == wild[i].pitch;
    std::printf("  randomness 0: %zu notes, randomness 1: %zu notes (%d out of scale, %d/%zu identical)\n",
                plain.size(), wild.size(), outScale, same, std::min(plain.size(), wild.size()));
    CHECK(outScale == 0, "random notes out of the scale: %d", outScale);
    CHECK(same < (int)std::min(plain.size(), wild.size()) * 0.7, "randomness changed too little");

    // reflex delays: steady without humanize, varied (but still quick) with it
    auto delays = [&](float hum, double& mean, double& sd, double& vsd) {
        Params p; p.patience = 0.05f; p.interruption = 1.f; p.humanize = hum;
        Engine e = makeEngine(p);
        std::vector<float> s2((size_t)(SR * 6.0), 0.f);
        auto mel = melody(0.2, 12, 0.4, 0.3, {60, 64, 67, 72});
        for (auto& n : mel) addTone(s2, n);
        auto o = ons(runEngine(e, s2));
        std::vector<double> d;
        std::vector<double> v;
        for (auto& n : mel) {
            double best = 1e9;
            for (auto& m : o) { double x = m.t / SR - n.start; if (x >= 0 && x < best) best = x; }
            if (best < 1.0) d.push_back(best);
        }
        for (auto& m : o) v.push_back(m.vel);
        mean = 0; for (double x : d) mean += x; mean /= std::max<size_t>(1, d.size());
        sd = 0; for (double x : d) sd += (x - mean) * (x - mean); sd = std::sqrt(sd / std::max<size_t>(1, d.size()));
        double vm = 0; for (double x : v) vm += x; vm /= std::max<size_t>(1, v.size());
        vsd = 0; for (double x : v) vsd += (x - vm) * (x - vm); vsd = std::sqrt(vsd / std::max<size_t>(1, v.size()));
    };
    double m0, s0, v0, m1, s1, v1;
    delays(0.f, m0, s0, v0);
    delays(1.f, m1, s1, v1);
    std::printf("  reflex delay: machine %.0f +- %.1f ms, humanized %.0f +- %.1f ms; velocity spread %.1f -> %.1f\n",
                m0 * 1000, s0 * 1000, m1 * 1000, s1 * 1000, v0, v1);
    CHECK(s0 < 0.003, "machine delay should be steady (%.1f ms)", s0 * 1000);
    CHECK(s1 > 0.008 && m1 < 0.09, "humanized delay %.0f +- %.1f ms", m1 * 1000, s1 * 1000);
    CHECK(v1 > v0 + 2.0, "humanize should spread velocities (%.1f vs %.1f)", v1, v0);
}

// ---- v0.3: MIDI input ----
struct MIn { double t; bool on; int ch, pitch, vel; };

static std::vector<MIn> midiPhrase(double t0, const std::vector<int>& pitches, double step, double dur,
                                   int ch = 1, int vel = 90) {
    std::vector<MIn> v;
    for (size_t i = 0; i < pitches.size(); ++i) {
        v.push_back({t0 + i * step, true, ch, pitches[i], vel});
        v.push_back({t0 + i * step + dur, false, ch, pitches[i], 0});
    }
    return v;
}

// Runs the engine with MIDI input (and optional audio). feedback: the engine's own output
// is sent back to its input one block later (a MIDI loop).
static Capture runMidi(Engine& e, std::vector<MIn> in, double seconds, bool feedback = false,
                       const std::vector<float>* audio = nullptr, bool countAllocs = false, double hostBpm = 0.0) {
    std::sort(in.begin(), in.end(), [](const MIn& a, const MIn& b) { return a.t < b.t; });
    Capture cap;
    const int B = 256;
    const int64_t total = (int64_t)(seconds * SR);
    std::vector<float> zeros(B, 0.f);
    size_t next = 0;
    std::vector<Midi> loop;
    for (int64_t pos = 0; pos < total; pos += B) {
        while (next < in.size() && (int64_t)(in[next].t * SR) < pos + B) {
            const MIn& m = in[next++];
            e.addMidiInput((int)std::max<int64_t>(0, (int64_t)(m.t * SR) - pos), m.on, m.ch, m.pitch, m.vel);
        }
        for (auto& m : loop) e.addMidiInput((int)(m.t - (pos - B)), m.on, m.ch, m.pitch, m.vel);
        loop.clear();
        const size_t before = cap.ev.size();
        cap.base = pos;
        const float* a = audio && pos + B <= (int64_t)audio->size() ? audio->data() + pos : zeros.data();
        if (countAllocs) g_countAllocs = true;
        Transport tr;
        if (hostBpm > 0.0) { tr.valid = true; tr.playing = true; tr.bpm = hostBpm; tr.ppqAtBlockStart = (double)pos / SR * hostBpm / 60.0; }
        e.process(a, B, tr, cap);
        g_countAllocs = false;
        if (feedback) loop.assign(cap.ev.begin() + (long)before, cap.ev.end());
    }
    return cap;
}

static void testMidiInput() {
    std::printf("[MIDI input]\n");
    {
        Params p; p.source = 1; p.patience = 0.05f; p.interruption = 1.f;
        Engine e = makeEngine(p);
        auto in = midiPhrase(0.2, {60, 64, 67, 72, 67, 64}, 0.4, 0.3);
        auto cap = runMidi(e, in, 6.0);
        auto o = ons(cap);
        double worst = 0;
        for (auto& m : in) {
            if (!m.on) continue;
            double best = 1e9;
            for (auto& x : o) { double d = x.t / SR - m.t; if (d >= -1e-9 && d < best) best = d; }
            worst = std::max(worst, best);
        }
        std::printf("  reflex on MIDI: %zu answers for 6 notes, worst delay %.2f ms\n", o.size(), worst * 1000);
        CHECK(o.size() == 6, "MIDI reflex: %zu answers", o.size());
        CHECK(worst < 0.001, "MIDI reflex delay %.2f ms", worst * 1000);
        std::string why;
        CHECK(balanced(cap, why), "MIDI reflex: %s", why.c_str());
    }
    {
        // held chord + scale run
        Params p; p.source = 1; p.respond = false;
        Engine e = makeEngine(p);
        auto in = midiPhrase(0.1, {62, 64, 65, 67, 69, 71, 72, 74, 72, 69, 65, 62}, 0.2, 0.18);
        for (int n : {48, 52, 55, 58}) { in.push_back({3.0, true, 1, n, 80}); in.push_back({5.5, false, 1, n, 0}); }
        Capture dummy;
        runMidi(e, in, 4.5);
        e.updateHarmony();
        const Harmony& h = e.harmony();
        std::printf("  held C E G Bb -> %s, scale %s\n", chordName(h).c_str(), keyName(h).c_str());
        CHECK(h.chordRoot == 0 && h.chord == Harmony::Dom7, "held chord detected as %s", chordName(h).c_str());
        CHECK((h.scaleMask & 0xFFF) != 0, "no scale");
        CHECK(e.memorySize() == 13, "memory %d events (12 notes + 1 chord expected)", e.memorySize());
    }
    {
        // a MIDI loop must not make it talk to itself
        Params p; p.source = 1; p.patience = 0.2f; p.interruption = 1.f; p.length = 2.f;
        Engine e = makeEngine(p);
        auto in = midiPhrase(0.2, {60, 62, 64, 65, 67}, 0.25, 0.2);
        auto cap = runMidi(e, in, 10.0, true);
        std::printf("  MIDI loop: %d notes in memory for 5 played, %zu answer notes\n", e.memorySize(), ons(cap).size());
        CHECK(e.memorySize() == 5, "loop: memory grew to %d", e.memorySize());
        CHECK(ons(cap).size() < 40, "loop: %zu notes, it is answering itself", ons(cap).size());
    }
    {
        // input channel filter
        Params p; p.source = 1; p.midiInChannel = 2; p.respond = false;
        Engine e = makeEngine(p);
        auto in = midiPhrase(0.2, {60, 62, 64}, 0.25, 0.2, 1);
        auto in2 = midiPhrase(1.2, {67, 69}, 0.25, 0.2, 2);
        in.insert(in.end(), in2.begin(), in2.end());
        runMidi(e, in, 3.0);
        CHECK(e.memorySize() == 2, "channel filter: %d events (want 2)", e.memorySize());
    }
    {
        // audio only ignores MIDI; both hears both
        std::vector<float> sig((size_t)(SR * 4.0), 0.f);
        for (auto& n : melody(0.2, 4, 0.3, 0.25, {57, 60, 62, 64})) addTone(sig, n);
        auto in = midiPhrase(2.2, {72, 74, 76}, 0.3, 0.25);
        for (int src : {0, 2}) {
            Params p; p.source = src; p.respond = false;
            Engine e = makeEngine(p);
            runMidi(e, in, 4.0, false, &sig);
            CHECK(e.memorySize() == (src == 0 ? 4 : 7), "source %d: %d events", src, e.memorySize());
        }
    }
    {
        // MIDI only: listen-mode waits for the keys to be released
        Params p; p.source = 1; p.patience = 1.f; p.interruption = 0.f;
        Engine e = makeEngine(p);
        std::vector<MIn> in = midiPhrase(0.2, {60, 63, 67}, 0.3, 0.25);
        in.push_back({1.2, true, 1, 48, 70});
        in.push_back({3.0, false, 1, 48, 0});      // a long bass note held until 3 s
        auto o = ons(runMidi(e, in, 8.0));
        CHECK(!o.empty() && o[0].t / SR > 3.0 + e.silenceWaitSeconds() - 0.05,
              "answered at %.2f s while a key was held", o.empty() ? 0.0 : o[0].t / SR);
    }
    {
        // allocation-free with MIDI + fuzz
        std::mt19937 rng(11);
        std::uniform_real_distribution<float> u(0.f, 1.f);
        std::vector<MIn> in;
        for (int i = 0; i < 400; ++i) {
            double t = u(rng) * 9.0;
            int pch = 20 + (int)(u(rng) * 90);
            in.push_back({t, true, 1 + (int)(u(rng) * 3), pch, (int)(u(rng) * 127)});
            in.push_back({t + u(rng) * 0.5, false, 1 + (int)(u(rng) * 3), pch, 0});
        }
        Params p; p.source = 2; p.patience = 0.3f; p.interruption = 0.6f; p.randomness = 0.5f; p.humanize = 0.5f;
        Engine e = makeEngine(p);
        g_allocs = 0;
        auto cap = runMidi(e, in, 16.0, true, nullptr, true);
        std::string why;
        CHECK(balanced(cap, why), "MIDI fuzz: %s", why.c_str());
#ifdef LPFD_ALLOC_CHECK
        CHECK(g_allocs == 0, "MIDI fuzz: %ld allocations", (long)g_allocs);
#endif
    }
}

static void testTimelineAndPhase() {
    std::printf("[timeline and phase for the display]\n");
    Params p; p.patience = 0.6f; p.interruption = 0.f;
    Engine e = makeEngine(p);
    std::vector<float> sig((size_t)(SR * 6.0), 0.f);
    for (auto& n : melody(0.2, 5, 0.25, 0.2, {60, 62, 64, 65, 67})) addTone(sig, n);   // ends ~1.4 s
    Capture cap;
    bool sawWaiting = false, sawListening = false, sawAnswering = false;
    float maxProg = 0.f;
    for (int64_t pos = 0; pos + 256 <= (int64_t)sig.size(); pos += 256) {
        cap.base = pos;
        e.process(sig.data() + pos, 256, Transport{}, cap);
        sawListening |= e.phase() == Engine::Phase::Listening;
        if (e.phase() == Engine::Phase::Waiting) { sawWaiting = true; maxProg = std::max(maxProg, e.waitProgress()); }
        sawAnswering |= e.phase() == Engine::Phase::Answering;
    }
    CHECK(sawListening && sawWaiting && sawAnswering, "phases seen: listen %d wait %d answer %d", sawListening, sawWaiting, sawAnswering);
    CHECK(maxProg > 0.8f, "wait progress reached %.2f", maxProg);
    std::vector<TimelineEvent> tl(512);
    const int n = e.timeline().read(tl.data(), 512);
    int pOn = 0, aOn = 0, trig = 0;
    for (int i = 0; i < n; ++i) {
        pOn += tl[i].kind == TimelineEvent::PlayerOn;
        aOn += tl[i].kind == TimelineEvent::AnswerOn;
        if (tl[i].kind == TimelineEvent::Trigger) {
            ++trig;
            CHECK(tl[i].reason == TimelineEvent::Silence && tl[i].info > 0.5f, "trigger reason %d info %.2f", tl[i].reason, tl[i].info);
        }
    }
    std::printf("  timeline: %d heard, %d answered, %d triggers; sent counter %llu\n", pOn, aOn, trig,
                (unsigned long long)e.notesSent());
    CHECK(pOn == 5 && trig == 1 && aOn == (int)ons(cap).size() && e.notesSent() == (uint64_t)aOn, "timeline counts");
    // test note
    e.requestTestNote();
    Capture c2;
    std::vector<float> z(256, 0.f);
    c2.base = 0;
    e.process(z.data(), 256, Transport{}, c2);
    CHECK(!c2.ev.empty() && c2.ev[0].on && c2.ev[0].pitch == 60, "test note not sent");
    // ring wrap: many events, reader stays consistent
    Timeline t;
    for (int i = 0; i < 5000; ++i) { TimelineEvent x; x.time = i; x.kind = TimelineEvent::PlayerOn; t.push(x); }
    std::vector<TimelineEvent> r(3000);
    const int m = t.read(r.data(), 3000);
    bool inc = m > 0 && r[m - 1].time == 4999;
    for (int i = 1; i < m; ++i) inc = inc && r[i].time == r[i - 1].time + 1;
    CHECK(inc, "timeline wrap: %d events, consistent %d", m, inc);
}

// ---- v0.6: reactivity, detection band, expression ----
static std::vector<float> pluckPhrase(const std::vector<int>& pitches, const std::vector<double>& amps, double step,
                                      double t0 = 0.3) {
    std::vector<float> sig((size_t)(SR * (t0 + step * pitches.size() + 3.0)), 0.f);
    for (size_t i = 0; i < pitches.size(); ++i) {
        const double hz = midiToHz(pitches[i]);
        const int s0 = (int)((t0 + i * step) * SR);
        const int len = (int)((step + 0.03) * SR);     // rings until the next pluck
        for (int k = 0; k < len && s0 + k < (int)sig.size(); ++k) {
            double v = 0;
            for (int h = 1; h <= 8; ++h) v += std::sin(2 * M_PI * hz * h * k / SR) * std::exp(-k / SR * (1.5 + h * 0.8)) / h;
            const double att = std::min(1.0, k / (0.002 * SR)), rel = k > len - 0.02 * SR ? (len - k) / (0.02 * SR) : 1.0;
            sig[(size_t)(s0 + k)] += (float)(amps[i] * att * rel * v * 0.5);
        }
    }
    return sig;
}

static void testReactivityV6() {
    std::printf("[v0.6 reactivity: every note answered, re-plucks heard]\n");
    // same note re-plucked while it rings, at the same loudness
    {
        std::vector<int> p(8, 57);
        auto sig = pluckPhrase(p, std::vector<double>(8, 0.35), 0.22);
        auto s = starts(analyse(sig));
        std::printf("  8 re-plucks of A3 while ringing: %zu attacks heard\n", s.size());
        CHECK(s.size() == 8, "re-plucks: %zu attacks for 8", s.size());
    }
    // "every note" + cut in half-way: every note answered straight away
    for (float inter : {0.5f, 0.8f}) {
        Params pr; pr.patience = 0.05f; pr.interruption = inter; pr.humanize = 0.f; pr.randomness = 0.f;
        Engine e = makeEngine(pr);
        std::vector<int> mel = {52, 55, 57, 59, 62, 59, 57, 55, 52, 55, 57, 60};
        auto sig = pluckPhrase(mel, std::vector<double>(mel.size(), 0.35), 0.22);
        auto o = ons(runEngine(e, sig));
        int quick = 0;
        double worst = 0;
        for (size_t i = 0; i < mel.size(); ++i) {
            const double t = 0.3 + i * 0.22;
            double best = 1e9;
            for (auto& m : o) { const double d = m.t / SR - t; if (d >= 0 && d < best) best = d; }
            if (best < 0.06) { ++quick; worst = std::max(worst, best); }
        }
        std::printf("  cut in %.0f %%: %d/%zu notes answered within 60 ms (worst %.0f ms)\n", inter * 100, quick, mel.size(), worst * 1000);
        CHECK(quick == (int)mel.size(), "cut in %.0f %%: only %d/%zu answered at once", inter * 100, quick, mel.size());
    }
    // a phrase ending on a long ringing note: answers before the note has died away
    {
        Params pr; pr.patience = 0.6f; pr.interruption = 0.3f; pr.sustain = 0.f;   // needs 6 notes, hears 5
        Engine e = makeEngine(pr);
        std::vector<float> sig((size_t)(SR * 8.0), 0.f);
        for (auto& n : melody(0.2, 4, 0.25, 0.2, {60, 62, 64, 65})) addTone(sig, n);
        addTone(sig, {1.2, 4.0, midiToHz(67), 0.3});          // held 4 s
        auto o = ons(runEngine(e, sig));
        const double first = o.empty() ? 99.0 : o[0].t / SR;
        std::printf("  last note held from 1.2 s to 5.2 s: answer at %.2f s\n", first);
        CHECK(first > 1.25 && first < 2.6, "held note: answered at %.2f s", first);
    }
}

static void testBandV6() {
    std::printf("[v0.6 detection band]\n");
    {
        std::vector<float> sig((size_t)(SR * 1.0), 0.f);
        addTone(sig, {0.2, 0.4, 98.0, 0.3});                  // G2
        AnalyzerSettings st; st.lowHz = 150.f; st.highHz = 2000.f;
        auto s = starts(analyse(sig, st));
        bool heardG2 = false;
        for (auto& e : s) if (e.pitched && std::fabs(e.pitch - 43.f) < 0.5f) heardG2 = true;
        std::printf("  G2 (98 Hz) with low cut 150 Hz: %s\n", heardG2 ? "heard as G2" : "not heard as G2");
        CHECK(!heardG2, "G2 heard below the low cut");
        st.lowHz = 60.f;
        s = starts(analyse(sig, st));
        CHECK(s.size() == 1 && s[0].pitched && std::fabs(s[0].pitch - 43.f) < 0.3f, "G2 not heard with low cut 60 Hz");
    }
    {
        std::vector<float> sig((size_t)(SR * 1.0), 0.f);
        addSine(sig, 0.2, 0.3, 4000.0, 4000.0, 0.3);
        AnalyzerSettings st; st.bright = true; st.highHz = 2500.f;
        auto s = starts(analyse(sig, st));
        bool at4k = false;
        for (auto& e : s) if (e.pitched && std::fabs(e.pitch - 107.4f) < 1.f) at4k = true;
        CHECK(!at4k, "4 kHz whistle pitched above the high cut");
        st.highHz = 10000.f;
        s = starts(analyse(sig, st));
        CHECK(s.size() == 1 && s[0].pitched && std::fabs(s[0].pitch - 107.4f) < 0.4f, "4 kHz whistle missed with high cut 10 kHz");
    }
}

static void testExpressionV6() {
    std::printf("[v0.6 expression: dynamics, held notes, bends]\n");
    // velocity: soft and loud notes in turn (audio), answers follow note by note
    auto spread = [](int mode, float amount, bool midi) {
        Params pr; pr.patience = 0.05f; pr.interruption = 1.f; pr.velMode = mode; pr.velAmount = amount;
        pr.humanize = 0.f; pr.contrast = 0.f; pr.groove = 0.f; pr.length = 1.f;
        if (midi) pr.source = 1;
        Engine e = makeEngine(pr);
        std::vector<int> mel = {60, 62, 64, 65, 67, 65, 64, 62, 60, 62, 64, 65};
        Capture cap;
        if (midi) {
            std::vector<MIn> in;
            for (size_t i = 0; i < mel.size(); ++i) {
                in.push_back({0.2 + i * 0.35, true, 1, mel[i], i % 2 ? 110 : 30});
                in.push_back({0.2 + i * 0.35 + 0.25, false, 1, mel[i], 0});
            }
            cap = runMidi(e, in, 6.0);
        } else {
            std::vector<float> sig((size_t)(SR * 6.0), 0.f);
            for (size_t i = 0; i < mel.size(); ++i) addTone(sig, {0.2 + i * 0.35, 0.25, midiToHz(mel[i]), i % 2 ? 0.4 : 0.04});
            cap = runEngine(e, sig);
        }
        // the answer to each of your notes, matched to it: loud after loud?
        auto o = ons(cap);
        int lo = 127, hi = 0, agree = 0, total = 0;
        for (size_t i = 3; i < mel.size(); ++i) {
            const double t = 0.2 + i * 0.35;
            for (auto& m : o)
                if (m.t / SR >= t && m.t / SR < t + 0.1) {
                    lo = std::min(lo, m.vel); hi = std::max(hi, m.vel);
                    ++total;
                    if ((m.vel > 64) == (i % 2 == 1)) ++agree;
                    break;
                }
        }
        return std::array<int, 4>{lo, hi, agree, total};
    };
    for (bool midi : {false, true}) {
        const auto f = spread(0, 1.f, midi), x = spread(0, 2.f, midi), z = spread(0, 0.f, midi), op = spread(2, 1.f, midi), fx = spread(3, 1.f, midi);
        std::printf("  %s soft/loud: follows %d..%d (%d/%d on the beat), x2 %d..%d, amount 0 %d..%d, opposite %d/%d, fixed %d..%d\n",
                    midi ? "MIDI" : "audio", f[0], f[1], f[2], f[3], x[0], x[1], z[0], z[1], op[3] - op[2], op[3], fx[0], fx[1]);
        CHECK(f[3] >= 6 && f[2] == f[3], "%s velocity follow: %d/%d answers match your accents", midi ? "MIDI" : "audio", f[2], f[3]);
        CHECK(f[1] - f[0] > 50, "%s velocity follow: only %d..%d", midi ? "MIDI" : "audio", f[0], f[1]);
        CHECK(x[1] - x[0] >= f[1] - f[0], "%s amount 200 %% not wider", midi ? "MIDI" : "audio");
        CHECK(z[1] - z[0] < 20 && f[1] - f[0] > 3 * (z[1] - z[0]), "%s amount 0 not flat: %d..%d", midi ? "MIDI" : "audio", z[0], z[1]);
        CHECK(op[2] == 0 && op[3] >= 6, "%s opposite: %d/%d still follow", midi ? "MIDI" : "audio", op[2], op[3]);
        CHECK(fx[0] == fx[1] && std::abs(fx[0] - 101) <= 1, "%s fixed: %d..%d", midi ? "MIDI" : "audio", fx[0], fx[1]);
    }
    // held notes: short notes first, then one held 1.5 s
    for (float sus : {1.f, 0.f}) {
        Params pr; pr.patience = 0.05f; pr.interruption = 1.f; pr.sustain = sus; pr.humanize = 0.f; pr.randomness = 0.f;
        Engine e = makeEngine(pr);
        std::vector<float> sig((size_t)(SR * 6.0), 0.f);
        for (auto& n : melody(0.2, 6, 0.2, 0.1, {60, 62, 64, 62, 60, 62})) addTone(sig, n);
        addTone(sig, {1.6, 1.5, midiToHz(64), 0.3});       // held until 3.1 s
        auto cap = runEngine(e, sig);
        // the answer started just after 1.6 s: when does it end?
        int pitch = -1;
        int64_t onT = 0, offT = 0;
        for (auto& m : cap.ev)
            if (m.on && m.t / SR > 1.6 && m.t / SR < 1.7 && pitch < 0) { pitch = m.pitch; onT = m.t; }
            else if (!m.on && pitch >= 0 && m.pitch == pitch && m.t > onT && offT == 0) offT = m.t;
        std::printf("  sustain %.0f %%: answer to the held note lasts %.2f s (yours 1.5 s)\n", sus * 100, (offT - onT) / SR);
        if (sus > 0.5f) CHECK(std::fabs((offT - onT) / SR - 1.5) < 0.12, "held: answer lasted %.2f s", (offT - onT) / SR);
        else CHECK((offT - onT) / SR < 0.6, "not held: answer lasted %.2f s", (offT - onT) / SR);
        std::string why;
        CHECK(balanced(cap, why), "held notes: %s", why.c_str());
    }

    // bends: MIDI pitch wheel and an audio bend, followed with pitch bend
    {
        Params pr; pr.source = 1; pr.patience = 0.05f; pr.interruption = 1.f; pr.bend = 1.f; pr.bendRange = 2; pr.sustain = 1.f;
        Engine e = makeEngine(pr);
        Capture cap;
        const int B = 256;
        std::vector<float> z(B, 0.f);
        int maxBend = 8192;
        for (int64_t pos = 0; pos < (int64_t)(SR * 3.0); pos += B) {
            const double t = pos / SR;
            if (pos == (int64_t)(0.2 * SR) / B * B) e.addMidiInput(0, true, 1, 60, 100);
            if (t > 0.5 && t < 1.0) e.addMidiPitchBend(0, 1, 8192 + (int)((t - 0.5) / 0.5 * 4096));   // up to +1 st
            if (pos == (int64_t)(1.2 * SR) / B * B) e.addMidiInput(0, false, 1, 60, 0);
            cap.base = pos;
            e.process(z.data(), B, Transport{}, cap);
        }
        for (auto& b : cap.bends) maxBend = std::max(maxBend, b.v);
        std::printf("  MIDI bend to +1 st: answer bent to %+.2f st, back to %d at the end\n", (maxBend - 8192) / 8192.0 * 2,
                    cap.bends.empty() ? -1 : cap.bends.back().v);
        CHECK(std::abs(maxBend - (8192 + 4096)) < 400, "MIDI bend followed to %d", maxBend);
        CHECK(!cap.bends.empty() && cap.bends.back().v == 8192, "bend not reset");
    }
    {
        Params pr; pr.patience = 0.05f; pr.interruption = 1.f; pr.bend = 1.f; pr.bendRange = 2; pr.sustain = 1.f;
        Engine e = makeEngine(pr);
        std::vector<float> sig((size_t)(SR * 2.0), 0.f);
        // A3 held 1 s, bent up a semitone and back... a guitar bend (half a semitone, slow)
        const int s0 = (int)(0.2 * SR), len = (int)(1.0 * SR);
        double ph = 0;
        for (int i = 0; i < len; ++i) {
            const double tt = (double)i / SR;
            const double st = tt < 0.3 ? 0.0 : std::min(0.6, (tt - 0.3) * 2.0);
            const double hz = 220.0 * std::pow(2.0, st / 12.0);
            double v = 0;
            for (int h = 1; h <= 6; ++h) v += std::sin(h * ph) / h;
            sig[(size_t)(s0 + i)] = (float)(0.3 * std::min(1.0, i / (0.005 * SR)) * v * 0.6);
            ph += 2 * M_PI * hz / SR;
        }
        auto cap = runEngine(e, sig);
        int maxBend = 8192;
        for (auto& b : cap.bends) maxBend = std::max(maxBend, b.v);
        const double st = (maxBend - 8192) / 8192.0 * 2;
        std::printf("  audio bend +0.6 st: answer bent to %+.2f st\n", st);
        CHECK(std::fabs(st - 0.6) < 0.15, "audio bend followed to %+.2f st", st);
        CHECK(!cap.bends.empty() && cap.bends.back().v == 8192, "audio bend not reset");
    }
}

// ---- v0.7: MIDI note-offs on the timeline, scale choice, rhythm ----
static void testTimelineMidiV7() {
    std::printf("[v0.7 MIDI notes close on the timeline (legato, chords)]\n");
    Params pr; pr.source = 1; pr.respond = false;
    Engine e = makeEngine(pr);
    std::vector<MIn> in;
    // legato: each note released 50 ms after the next one starts
    for (int i = 0; i < 6; ++i) {
        in.push_back({0.2 + i * 0.3, true, 1, 60 + i, 90});
        in.push_back({0.2 + (i + 1) * 0.3 + 0.05, false, 1, 60 + i, 0});
    }
    // a chord, released together
    for (int p : {48, 52, 55}) { in.push_back({2.5, true, 1, p, 80}); in.push_back({3.2, false, 1, p, 0}); }
    runMidi(e, in, 4.0);
    std::vector<TimelineEvent> tl(Timeline::kSize);
    tl.resize((size_t)e.timeline().read(tl.data(), (int)tl.size()));
    int open[128] = {}, ons = 0, offs = 0, velOk = 0;
    for (auto& ev : tl) {
        if (ev.kind == TimelineEvent::PlayerOn) { ++open[ev.pitch]; ++ons; if (ev.vel == 90 || ev.vel == 80) ++velOk; }
        if (ev.kind == TimelineEvent::PlayerOff) { --open[ev.pitch]; ++offs; }
    }
    int stillOpen = 0;
    for (int p = 0; p < 128; ++p) stillOpen += open[p];
    std::printf("  9 notes (legato + chord): %d on, %d off, %d left open, velocities shown %d/9\n", ons, offs, stillOpen, velOk);
    CHECK(ons == 9 && offs == 9 && stillOpen == 0, "MIDI timeline: %d on / %d off / %d open", ons, offs, stillOpen);
    CHECK(velOk == 9, "MIDI timeline velocities: %d/9", velOk);
}

static void testScaleV7() {
    std::printf("[v0.7 scale: auto, free, fixed, custom]\n");
    auto pcs = [](int mode, int root, int type, int custom, float rnd) {
        Params pr; pr.source = 1; pr.patience = 0.05f; pr.interruption = 1.f; pr.scaleMode = mode; pr.scaleRoot = root;
        pr.scaleType = type; pr.scaleCustom = custom; pr.scaleLock = 1.f; pr.randomness = rnd; pr.groove = 0.f;
        Engine e = makeEngine(pr);
        std::vector<MIn> in;
        const int cmaj[] = {60, 62, 64, 65, 67, 69, 71, 72};
        for (int r = 0; r < 4; ++r)
            for (int i = 0; i < 8; ++i) {
                const double t = 0.2 + (r * 8 + i) * 0.25;
                in.push_back({t, true, 1, cmaj[(i * 3 + r) % 8], 90});
                in.push_back({t + 0.2, false, 1, cmaj[(i * 3 + r) % 8], 0});
            }
        auto o = ons(runMidi(e, in, 10.0));
        uint16_t m = 0;
        for (auto& n : o) m |= (uint16_t)(1 << (n.pitch % 12));
        return std::make_pair(m, (int)o.size());
    };
    auto in = [](uint16_t m, uint16_t allowed) { return (m & ~allowed) == 0; };
    const uint16_t cMaj = 0xAB5, ebMaj = (uint16_t)(((0xAB5 << 3) | (0xAB5 >> 9)) & 0xFFF);
    auto a = pcs(0, 0, 0, 0, 0.5f), fx = pcs(2, 3, 0, 0, 0.5f), cu = pcs(3, 0, 0, 0x091, 0.5f), fr = pcs(1, 0, 0, 0, 0.8f);
    auto bits = [](uint16_t m) { int c = 0; for (int i = 0; i < 12; ++i) c += m >> i & 1; return c; };
    std::printf("  playing C major: auto %d pcs (in C major: %s), fixed Eb major %d pcs (%s), custom C-E-G %d pcs (%s), free %d pcs\n",
                bits(a.first), in(a.first, cMaj) ? "yes" : "no", bits(fx.first), in(fx.first, ebMaj) ? "yes" : "no",
                bits(cu.first), in(cu.first, 0x091) ? "yes" : "no", bits(fr.first));
    CHECK(a.second > 10 && in(a.first, cMaj), "auto scale: notes outside C major");
    CHECK(fx.second > 10 && in(fx.first, ebMaj), "fixed Eb major: notes outside");
    CHECK(cu.second > 10 && in(cu.first, 0x091), "custom C-E-G: notes outside");
    CHECK(!in(fr.first, cMaj), "free: never left C major with randomness 80 %%");
}

// a rhythmic phrase on MIDI: the same one-bar pattern repeated, at `bpm`, with accents
static std::vector<MIn> rhythmPhrase(double t0, double bpm, int bars, const std::vector<double>& beats,
                                     const std::vector<int>& pitches, double jitter = 0.0, uint32_t seed = 1) {
    std::vector<MIn> in;
    std::mt19937 rng(seed);
    std::normal_distribution<double> j(0.0, jitter > 0 ? jitter : 1e-9);
    const double P = 60.0 / bpm;
    for (int b = 0; b < bars; ++b)
        for (size_t i = 0; i < beats.size(); ++i) {
            const double t = t0 + (b * 4 + beats[i]) * P + (jitter > 0 ? j(rng) : 0.0);
            const int vel = std::fmod(beats[i], 1.0) == 0.0 ? 110 : 60;
            in.push_back({t, true, 1, pitches[i % pitches.size()], vel});
            in.push_back({t + 0.4 * P, false, 1, pitches[i % pitches.size()], 0});
        }
    return in;
}

static void testRhythmV7() {
    std::printf("[v0.7 rhythm: your pulse, answers on it, playing along]\n");
    const std::vector<double> pat = {0.0, 1.0, 1.5, 2.0, 3.0, 3.5};       // x . x x x . x x (in 8ths)
    const std::vector<int> pitches = {57, 60, 62, 64, 60, 62};
    // the pulse it hears
    {
        Params pr; pr.source = 1; pr.channel = 2; pr.respond = false;
        Engine e = makeEngine(pr);
        runMidi(e, rhythmPhrase(0.2, 100.0, 3, pat, pitches, 0.008), 7.5);
        std::printf("  3 bars at 100 BPM (8ths, accents on beats): pulse %.1f BPM, %d per beat, sure %.2f\n",
                    e.pulse().bpm(), e.pulse().division(), e.pulse().confidence());
        if (std::getenv("LPFD_RHYTHM_DEBUG")) {
            const double nb = e.pulse().nextBeat((int64_t)(7.0 * SR)) / SR;
            std::printf("    next beat after 7 s: %.4f (true grid %.4f), swing %.3f\n", nb, 0.2 + std::ceil((7.0 - 0.2) / 0.6) * 0.6, e.pulse().swing());
        }
        CHECK(std::fabs(e.pulse().bpm() - 100.0) < 3.0 && e.pulse().division() == 2 && e.pulse().valid(),
              "pulse: %.1f BPM / %d", e.pulse().bpm(), e.pulse().division());
    }
    // call and response on the pulse: the answer keeps your pattern, on your grid
    for (float groove : {1.f, 0.f}) {
        Params pr; pr.source = 1; pr.channel = 2; pr.patience = 0.5f; pr.interruption = 0.f; pr.groove = groove; pr.fidelity = 1.f;
        pr.contrast = 0.f; pr.randomness = 0.f; pr.humanize = 0.f; pr.length = 1.f;
        Engine e = makeEngine(pr);
        auto in = rhythmPhrase(0.2, 100.0, 2, pat, pitches, 0.008);
        auto o = ons(runMidi(e, in, 12.0));
        const double P = 0.6, start = 0.2;
        int onGrid = 0;
        double worst = 0.0;
        for (auto& n : o) {
            const double x = (n.t / SR - start) / (P / 2);
            const double d = std::fabs(x - std::round(x)) * P / 2;
            worst = std::max(worst, d);
            if (d < 0.015) ++onGrid;
        }
        // its rhythm, beat by beat, against yours
        std::vector<double> yours, its;
        for (double b : pat) yours.push_back(std::fmod(b, 4.0));
        if (!o.empty()) {
            const double t0 = o[0].t / SR;
            for (auto& n : o) if (n.t / SR - t0 < 4 * P - 0.05) its.push_back(std::round((n.t / SR - t0) / (P / 2)) / 2.0);
        }
        bool same = its.size() == yours.size();
        for (size_t i = 0; same && i < its.size(); ++i) same = std::fabs(its[i] - yours[i]) < 0.01;
        std::printf("  groove %.0f %%: %zu answer notes, %d on your 8th-note grid (worst %.0f ms), first bar %s your pattern\n",
                    groove * 100, o.size(), onGrid, worst * 1000, same ? "repeats" : "differs from");
        if (std::getenv("LPFD_RHYTHM_DEBUG")) for (auto& n : o) std::printf("    %.4f  (%.1f 8ths) p%d\n", n.t / SR, (n.t / SR - start) / (P / 2), n.pitch);
        if (groove > 0.5f) {
            CHECK(!o.empty() && onGrid == (int)o.size(), "groove: %d/%zu on grid", onGrid, o.size());
            CHECK(same, "groove: pattern not kept");
        }
    }
    // playing along: patience at its left end
    {
        Params pr; pr.source = 1; pr.channel = 2; pr.patience = 0.f; pr.groove = 1.f; pr.fidelity = 1.f; pr.contrast = 0.f;
        pr.randomness = 0.f; pr.humanize = 0.f;
        Engine e = makeEngine(pr);
        auto in = rhythmPhrase(0.2, 100.0, 6, pat, pitches, 0.008);
        auto cap = runMidi(e, in, 18.0);
        auto o = ons(cap);
        const double P = 0.6;
        int during = 0, onGrid = 0, canon = 0, after = 0;
        o.erase(std::remove_if(o.begin(), o.end(), [](const Midi& n) { return n.t / SR < 0.2 + 8 * 0.6 - 0.05; }), o.end());
        for (auto& n : o) {
            const double t = n.t / SR;
            if (t < 0.2 + 24 * P) ++during; else if (t > 0.2 + 30 * P) ++after;
            const double x = (t - 0.2) / (P / 2);
            if (std::fabs(x - std::round(x)) * P / 2 < 0.015) ++onGrid;
            // a bar after one of yours, same place
            for (auto& m : in) if (m.on && std::fabs(t - (m.t + 4 * P)) < 0.02) { ++canon; break; }
        }
        std::printf("  playing along (patience 0, groove 100 %%): %d notes while you play, %d on the grid, %d one bar after yours, %d long after you stop\n",
                    during, onGrid, canon, after);
        CHECK(during >= 14, "play along: only %d notes", during);
        CHECK(onGrid == (int)o.size(), "play along: %d/%zu on grid", onGrid, o.size());
        CHECK(canon >= during * 8 / 10, "play along: %d/%d a bar after yours", canon, during);
        CHECK(after == 0, "play along: %d notes after you stopped", after);
        std::string why;
        CHECK(balanced(cap, why), "play along: %s", why.c_str());
        // contrast: it plays in your gaps
        pr.contrast = 1.f;
        Engine e2 = makeEngine(pr);
        auto o2 = ons(runMidi(e2, in, 18.0));
        o2.erase(std::remove_if(o2.begin(), o2.end(), [](const Midi& n) { return n.t / SR < 0.2 + 8 * 0.6 - 0.05; }), o2.end());
        int clash = 0;
        for (auto& n : o2) for (auto& m : in) if (m.on && std::fabs(n.t / SR - m.t) < 0.03) { ++clash; break; }
        if (std::getenv("LPFD_RHYTHM_DEBUG")) {
            for (auto& n : o) { const double x = (n.t / SR - 0.2) / 0.3; std::printf("    along %.4f (%.2f 8ths)\n", n.t / SR, x); }
            for (auto& n : o2) { const double x = (n.t / SR - 0.2) / 0.3; std::printf("    fill %.4f (%.2f 8ths)\n", n.t / SR, x); }
        }
        std::printf("  playing along with Contrast 100 %%: %zu notes, %d at the same time as yours\n", o2.size(), clash);
        CHECK(o2.size() >= 10 && clash <= (int)o2.size() / 10, "play along fill: %d/%zu clash", clash, o2.size());
    }
    // drums: sounds without pitch (audio clicks on a pulse) get rhythmic answers on one or two notes
    {
        Params pr; pr.patience = 0.5f; pr.interruption = 0.f; pr.groove = 1.f; pr.fidelity = 1.f; pr.contrast = 0.f;
        pr.randomness = 0.f; pr.humanize = 0.f;
        Engine e = makeEngine(pr);
        std::vector<float> sig((size_t)(SR * 12.0), 0.f);
        std::mt19937 rng(4);
        std::normal_distribution<float> nd(0.f, 1.f);
        for (int b = 0; b < 2; ++b)
            for (double beat : pat) {
                const int s0 = (int)((0.2 + (b * 4 + beat) * 0.6) * SR);
                const float a = std::fmod(beat, 1.0) == 0.0 ? 0.5f : 0.2f;
                for (int i = 0; i < (int)(0.06 * SR); ++i) sig[(size_t)(s0 + i)] += a * nd(rng) * std::exp(-i / (0.012f * (float)SR));
            }
        auto o = ons(runEngine(e, sig));
        int pcs[128] = {}, distinct = 0, onGrid = 0;
        for (auto& n : o) {
            if (!pcs[n.pitch]++) ++distinct;
            const double x = (n.t / SR - 0.2) / 0.3;
            if (std::fabs(x - std::round(x)) * 0.3 < 0.02) ++onGrid;
        }
        std::printf("  drum hits: pulse %.1f BPM, %zu answer notes on %d pitches, %d on the grid\n", e.pulse().bpm(), o.size(), distinct, onGrid);
        CHECK(o.size() >= 6 && distinct <= 2 && onGrid == (int)o.size(), "drums: %zu notes, %d pitches, %d on grid", o.size(), distinct, onGrid);
    }
}

// ---- v0.8: listening (ringing notes, legato voice), phrases, glides, chords, echo ----
// plucked notes that keep ringing under the next ones (a guitar played openly)
static std::vector<float> ringingGuitar(const std::vector<int>& pitches, double step, double t0, double* end) {
    std::vector<float> sig((size_t)(SR * (t0 + step * pitches.size() + 4.0)), 0.f);
    for (size_t i = 0; i < pitches.size(); ++i) {
        const double hz = midiToHz(pitches[i]);
        const int s0 = (int)((t0 + i * step) * SR), len = (int)(step * 2.5 * SR);
        for (int k = 0; k < len && s0 + k < (int)sig.size(); ++k) {
            double v = 0;
            for (int h = 1; h <= 10; ++h) v += std::sin(2 * M_PI * hz * h * k / SR + h) * std::exp(-k / SR * (1.2 + h * 0.6)) / h;
            sig[(size_t)(s0 + k)] += (float)(0.35 * std::min(1.0, k / (0.002 * SR)) * v);
        }
    }
    if (end) *end = t0 + step * pitches.size();
    return sig;
}

// a sung line: one continuous voice, 70 ms glides between notes, vibrato
static std::vector<float> sungLine(const std::vector<std::pair<int, double>>& notes, double t0) {
    double total = t0;
    for (auto& n : notes) total += n.second;
    std::vector<float> sig((size_t)(SR * (total + 3.0)), 0.f);
    double ph = 0.0, cur = notes[0].first;
    int64_t pos = (int64_t)(t0 * SR);
    for (auto& n : notes) {
        const int len = (int)(n.second * SR);
        for (int i = 0; i < len; ++i, ++pos) {
            const double tt = i / SR, g = std::min(1.0, tt / 0.07);
            const double pm = cur + (n.first - cur) * g + 0.25 * std::sin(2 * M_PI * 5.5 * pos / SR) * std::min(1.0, tt / 0.25);
            ph += 2 * M_PI * midiToHz(pm) / SR;
            sig[(size_t)pos] += (float)(0.25 * (std::sin(ph) + 0.5 * std::sin(2 * ph) + 0.35 * std::sin(3 * ph) + 0.15 * std::sin(4 * ph)));
        }
        cur = n.first;
    }
    const int64_t a = (int64_t)(t0 * SR);
    for (int i = 0; i < 2000; ++i) { sig[(size_t)(a + i)] *= i / 2000.f; sig[(size_t)(pos - 1 - i)] *= i / 2000.f; }
    return sig;
}

// v0.8.1: a held chord (piano, or a detuned synth pad) is one attack, not a stream of them
static void testHeldChordsV81() {
    std::printf("[v0.8.1 held chords: one attack each, no stream of notes]\n");
    const int chords[4][5] = {{48, 55, 60, 64, -1}, {45, 52, 57, 60, -1}, {43, 50, 55, 59, 65}, {41, 48, 53, 57, -1}};
    for (int kind = 0; kind < 2; ++kind) {
        std::vector<float> sig((size_t)(SR * 19.0), 0.f);
        for (int c = 0; c < 4; ++c) {
            const size_t i0 = (size_t)((0.3 + 4.5 * c) * SR);
            for (size_t i = 0; i < (size_t)(4.0 * SR); ++i) {
                const double t = i / SR;
                double y = 0.0;
                for (int k = 0; k < 5 && chords[c][k] > 0; ++k) {
                    const double f = 440.0 * std::pow(2.0, (chords[c][k] - 69) / 12.0);
                    if (kind == 0) {   // piano-like: partials decaying, the high ones faster
                        for (int h = 1; h <= 7; ++h) y += std::sin(2 * M_PI * f * h * t) / std::pow(h, 1.3) * std::exp(-t * (0.8 + 0.4 * h));
                    } else {           // pad: two saws detuned by +-0.1 semitone, so the notes beat
                        for (double dt : {-0.1, 0.1}) {
                            const double fd = f * std::pow(2.0, dt / 12.0);
                            y += 0.3 * (2.0 * std::fmod(fd * t, 1.0) - 1.0);
                        }
                    }
                }
                const double env = kind == 0 ? 1.0 : std::min(1.0, t / 0.05) * std::min(1.0, (4.0 - t) / 0.1);
                sig[i0 + i] += (float)(0.06 * y * env);
            }
        }
        const size_t n = starts(analyse(sig)).size();
        std::printf("  %s: 4 chords held 4 s -> %zu attacks heard\n", kind == 0 ? "piano" : "detuned pad", n);
        CHECK(n >= 4 && n <= 6, "%s: %zu attacks for 4 held chords", kind == 0 ? "piano" : "detuned pad", n);
    }
}

static int popcount16(uint16_t m) { int c = 0; for (; m; m &= m - 1) ++c; return c; }
// v0.9: chords heard note by note
static std::vector<float> chordTones(const std::vector<std::vector<int>>& chords, int timbre, double every, double dur, uint32_t seed) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> u(0.0, 1.0);
    std::vector<float> sig((size_t)(SR * (every * chords.size() + dur + 0.5)), 0.f);
    for (size_t c = 0; c < chords.size(); ++c)
        for (size_t k = 0; k < chords[c].size(); ++k) {
            const double t0 = 0.3 + every * c + (timbre == 1 ? 0.012 * k : 0.0);   // guitar: strummed
            const double f = midiToHz(chords[c][k]), amp = 0.7 + 0.3 * u(rng), pick = 0.13 + 0.1 * u(rng);
            double ph[25];
            for (double& x : ph) x = u(rng) * 6.28;
            const size_t i0 = (size_t)(t0 * SR);
            for (size_t i = 0; i < (size_t)(dur * SR) && i0 + i < sig.size(); ++i) {
                const double t = i / SR;
                double y = 0.0;
                for (int h = 1; h <= 24; ++h) {
                    if (timbre == 0) {   // piano-like: slightly stretched partials, the high ones die first
                        if (h > 13) break;
                        const double fh = f * h * std::sqrt(1.0 + 0.0004 * h * h);
                        y += std::sin(2 * M_PI * fh * t + ph[h]) / std::pow(h, 1.1) * std::exp(-t * (0.6 + 0.35 * h));
                    } else {             // plucked string: the pick position shapes the partials
                        y += std::fabs(std::sin(M_PI * h * pick)) / h * std::sin(2 * M_PI * f * h * t + ph[h]) * std::exp(-t * (1.0 + 0.5 * h));
                    }
                }
                sig[i0 + i] += (float)(0.04 * amp * y);
            }
        }
    return sig;
}

static void testPolyphonyV9() {
    std::printf("[v0.9 chords heard note by note]\n");
    const std::vector<std::vector<int>> voicings = {{48, 52, 55}, {45, 52, 57, 60, 64}, {43, 47, 50, 55, 59}, {50, 57, 62, 65}, {41, 48, 53, 57, 60},
                                                    {40, 47, 52, 56, 59, 64}, {57, 60, 64}, {60, 64, 67, 71}, {52, 55, 59, 62}, {55, 59, 62, 65},
                                                    {62, 65, 69, 72}, {48, 55, 64}, {53, 57, 60, 64}, {43, 47, 50, 53, 55}};
    for (int timbre = 0; timbre < 2; ++timbre) {
        for (int legato = 0; legato < 2; ++legato) {
            // apart (each chord dies away), or one into the next (the last one still rings)
            const double every = legato ? 1.0 : 1.4, dur = legato ? 2.2 : 1.1;
            auto ev = analyse(chordTones(voicings, timbre, every, dur, 7 + timbre));
            double rec = 0, prec = 0;
            int found = 0;
            for (size_t c = 0; c < voicings.size(); ++c) {
                const int64_t t = (int64_t)((0.3 + every * c) * SR);
                const HeardEvent* ch = nullptr;
                for (auto& e : ev) if (e.type == HeardEvent::Chord && std::llabs(e.time - t) < (int64_t)(0.08 * SR)) { ch = &e; break; }
                if (std::getenv("LPFD_POLY_DEBUG")) {
                    std::printf("    %zu:", c); for (int m : voicings[c]) std::printf(" %d", m); std::printf(" ->");
                    if (ch) for (int i = 0; i < ch->numNotes; ++i) std::printf(" %.1f", ch->notes[i]);
                    int st = 0; for (auto& e : ev) st += e.type == HeardEvent::Start && e.time > t - (int64_t)(0.1 * SR) && e.time < t + (int64_t)(every * SR) - (int64_t)(0.1 * SR);
                    std::printf("  (%d attacks)\n", st);
                }
                if (!ch) continue;
                ++found;
                uint16_t truth = 0, got = 0;
                for (int m : voicings[c]) truth |= (uint16_t)(1 << (m % 12));
                for (int i = 0; i < ch->numNotes; ++i) got |= (uint16_t)(1 << (((int)std::lround(ch->notes[i]) % 12 + 12) % 12));
                rec += (double)popcount16(truth & got) / popcount16(truth);
                prec += (double)popcount16(truth & got) / std::max(1, popcount16(got));
            }
            rec /= voicings.size(); prec /= voicings.size();
            std::printf("  %s chords %s: %d/%zu heard as chords, %.0f %% of their notes found, %.0f %% of the notes found right\n",
                        timbre ? "strummed" : "piano", legato ? "ringing into each other" : "apart", found, voicings.size(), 100 * rec, 100 * prec);
            CHECK(rec >= 0.9 && prec >= 0.88, "%s chords %s: recall %.2f precision %.2f", timbre ? "strummed" : "piano",
                  legato ? "legato" : "apart", rec, prec);
        }
    }
    // single notes, and a melody whose notes ring into each other: no chords
    {
        std::vector<std::vector<int>> singles;
        for (int m : {40, 45, 48, 52, 55, 57, 60, 62, 64, 67, 69, 72, 76, 79}) singles.push_back({m});
        int chords = 0, n = 0;
        for (int timbre = 0; timbre < 2; ++timbre) {
            for (auto& e : analyse(chordTones(singles, timbre, 1.2, 1.0, 3))) chords += e.type == HeardEvent::Chord;
            for (auto& e : analyse(chordTones(singles, timbre, 0.3, 1.0, 4))) chords += e.type == HeardEvent::Chord;   // ringing melody
            n += 2 * (int)singles.size();
        }
        std::printf("  single notes and ringing melodies: %d chords heard in %d notes\n", chords, n);
        CHECK(chords * 15 <= n, "single notes: %d chords in %d notes", chords, n);
    }
    // the engine: chords by ear go to the timeline note by note, and are answered with chords
    {
        Params p; p.source = 0; p.patience = 0.6f; p.interruption = 0.f; p.groove = 0.f; p.channel = 1;
        Engine e = makeEngine(p);
        const std::vector<std::vector<int>> prog = {{48, 52, 55, 60}, {45, 52, 57, 60, 64}, {41, 48, 53, 57}, {43, 47, 50, 55, 59}};
        auto sig = chordTones(prog, 0, 1.0, 1.0, 11);
        auto cap = runEngine(e, sig);
        std::vector<TimelineEvent> tl(2048);
        tl.resize((size_t)e.timeline().read(tl.data(), (int)tl.size()));
        int youOn = 0;
        for (auto& t : tl) youOn += t.kind == TimelineEvent::PlayerOn;
        int cur = 0, together = 0;
        for (auto& m : cap.ev) { cur += m.on ? 1 : -1; together = std::max(together, cur); }
        std::printf("  4 piano chords: %u heard as chords, %d notes on the timeline, answered with up to %d notes together\n",
                    e.chordsHeard(), youOn, together);
        CHECK(e.chordsHeard() == 4 && youOn >= 12 && together >= 3, "engine chords: %u chords, %d notes, %d together", e.chordsHeard(), youOn, together);
        std::string why;
        CHECK(balanced(cap, why), "engine chords: %s", why.c_str());
    }
}

// v0.11: answers on the song's grid (Auto picks the subdivision; Humanize keeps them alive)
static void testQuantizeV11() {
    std::printf("[v0.11 on the song's grid]\n");
    const double bpm = 120.0, beat = 60.0 / bpm;
    // your phrase: given positions (in beats), notes ending just before the next
    auto phrase = [&](double startBeat, const std::vector<double>& beats, const std::vector<int>& pitches) {
        std::vector<MIn> in;
        for (size_t i = 0; i < beats.size(); ++i) {
            const double on = (startBeat + beats[i]) * beat;
            const double next = i + 1 < beats.size() ? (startBeat + beats[i + 1]) * beat : on + 0.4;
            in.push_back({on, true, 1, pitches[i % pitches.size()], 90});
            in.push_back({std::max(on + 0.05, next - 0.03), false, 1, pitches[i % pitches.size()], 0});
        }
        return in;
    };
    // the answers' onsets, in beats
    auto onsets = [&](const Capture& c) {
        std::vector<double> b;
        for (auto& m : c.ev) if (m.on && m.ch == 2) b.push_back((double)m.t / SR / beat);
        return b;
    };
    auto dist = [](double x, double div) { const double r = x / div; return std::fabs(r - std::round(r)) * div; };
    auto run = [&](int grid, float humanize, const std::vector<double>& rhythm, int phrases) {
        Params p; p.source = 1; p.channel = 2; p.patience = 0.35f; p.interruption = 0.f; p.groove = 0.f;
        p.grid = grid; p.humanize = humanize; p.randomness = 0.2f;
        Engine e = makeEngine(p);
        std::vector<MIn> in;
        const std::vector<int> pitches = {60, 62, 64, 67, 65, 64, 62, 60};
        for (int k = 0; k < phrases; ++k) {
            auto ph = phrase(8.0 * k + 1.0, rhythm, pitches);
            in.insert(in.end(), ph.begin(), ph.end());
        }
        auto cap = runMidi(e, in, 8.0 * beat * phrases + 4.0, false, nullptr, false, bpm);
        struct R { std::vector<double> on; float tri, swing; } r{onsets(cap), e.learntTriplets(), e.learntSwing()};
        return r;
    };
    const std::vector<double> eighths = {0, 0.5, 1, 1.5, 2, 2.5, 3};
    const std::vector<double> triplets = {0, 1.0 / 3, 2.0 / 3, 1, 4.0 / 3, 5.0 / 3, 2, 7.0 / 3};
    const std::vector<double> swung = {0, 0.62, 1, 1.62, 2, 2.62, 3};
    {   // a fixed grid: every answer on an eighth
        auto r = run(2, 0.f, eighths, 6);
        double worst = 0; for (double x : r.on) worst = std::max(worst, dist(x, 0.5));
        std::printf("  1/8 grid: %zu notes, furthest %.3f beats from an eighth\n", r.on.size(), worst);
        CHECK(r.on.size() >= 10 && worst < 0.003, "1/8 grid: %zu notes, worst %.4f", r.on.size(), worst);
    }
    {   // Auto, straight eighths: on eighths (or quarters), no triplets
        auto r = run(4, 0.f, eighths, 6);
        int onE = 0; for (double x : r.on) onE += dist(x, 0.5) < 0.003;
        if (std::getenv("LPFD_Q_DEBUG")) { for (double x : r.on) std::printf(" %.3f", x); std::printf("\n"); }
        std::printf("  Auto, you play eighths: %d/%zu answers on eighths, triplet feel %.2f\n", onE, r.on.size(), r.tri);
        CHECK(r.on.size() >= 10 && onE * 10 >= (int)r.on.size() * 9 && r.tri < 0.3f, "Auto eighths: %d/%zu, tri %.2f", onE, r.on.size(), r.tri);
    }
    {   // Auto, triplets: it hears them and answers in triplets
        auto r = run(4, 0.f, triplets, 6);
        int onT = 0, onGrid = 0;
        for (double x : r.on) { onT += dist(x, 1.0 / 3.0) < 0.003 && dist(x, 1.0) > 0.003; onGrid += dist(x, 1.0 / 6.0) < 0.003 || dist(x, 0.25) < 0.003; }
        std::printf("  Auto, you play triplets: triplet feel %.2f, %d/%zu answers on triplets, %d on a grid\n", r.tri, onT, r.on.size(), onGrid);
        CHECK(r.tri > 0.6f && onT * 3 >= (int)r.on.size() && onGrid == (int)r.on.size(), "Auto triplets: tri %.2f, %d/%zu", r.tri, onT, r.on.size());
    }
    {   // your swing: its off-beat eighths come late like yours
        auto r = run(2, 0.f, swung, 6);
        double lateSum = 0; int off = 0;
        for (double x : r.on) { const double fr = x - std::floor(x); if (fr > 0.4 && fr < 0.75) { lateSum += fr - 0.5; ++off; } }
        std::printf("  swing: yours %.2f beats late, its off-beats %.2f late (%d of them)\n", r.swing, off ? lateSum / off : 0.0, off);
        CHECK(std::fabs(r.swing - 0.12f) < 0.03f && off > 0 && std::fabs(lateSum / off - 0.12) < 0.03, "swing: %.2f / %.2f", r.swing, off ? lateSum / off : 0.0);
    }
    {   // Humanize: near the grid, never on it to the sample, and later on off-beats than on beats
        auto r = run(2, 1.f, eighths, 8);
        double devOn = 0, devOff = 0, worst = 0; int nOn = 0, nOff = 0;
        for (double x : r.on) {
            const double q = std::round(x * 2.0) / 2.0, d = x - q;
            worst = std::max(worst, std::fabs(d));
            if (q - std::floor(q) < 0.25) { devOn += d; ++nOn; } else { devOff += d; ++nOff; }
        }
        devOn /= std::max(1, nOn); devOff /= std::max(1, nOff);
        std::printf("  Humanize at 100 %%: within %.3f beats of the grid; on beats %+.3f, off-beats %+.3f\n", worst, devOn, devOff);
        CHECK(worst < 0.06 && worst > 0.002 && devOff > devOn, "humanize: worst %.3f, on %.3f off %.3f", worst, devOn, devOff);
    }
}

static void testListeningV8() {
    std::printf("[v0.8 listening: notes ringing under the next, sung legato]\n");
    {
        const std::vector<int> mel = {57, 60, 64, 62, 60, 57, 64, 67, 69, 67, 64, 62};
        auto sig = ringingGuitar(mel, 0.25, 0.3, nullptr);
        auto s = starts(analyse(sig));
        int right = 0;
        for (size_t i = 0; i < mel.size(); ++i)
            for (auto& e : s)
                if (std::fabs(e.time / SR - (0.3 + i * 0.25)) < 0.03 && e.pitched && std::lround(e.pitch) == mel[i]) { ++right; break; }
        std::printf("  12 plucked notes ringing into each other: %zu heard, %d with the right pitch\n", s.size(), right);
        if (std::getenv("LPFD_V8_DEBUG")) { for (auto& e : s) std::printf("    %.3f %s%.1f\n", e.time / SR, e.pitched ? "" : "~", e.pitch); }
        CHECK(s.size() <= mel.size() + 1 && right == (int)mel.size(), "ringing guitar: %zu heard, %d right", s.size(), right);
    }
    {
        const std::vector<std::pair<int, double>> line = {{62, .45}, {64, .3}, {65, .6}, {64, .3}, {62, .9}, {60, .4}, {62, .8}};
        auto sig = sungLine(line, 0.4);
        auto s = starts(analyse(sig));
        int right = 0, legato = 0;
        for (auto& e : s) { legato += e.legato; }
        double t = 0.4;
        for (auto& n : line) {
            for (auto& e : s) if (std::fabs(e.time / SR - t) < 0.12 && std::lround(e.pitch) == n.first) { ++right; break; }
            t += n.second;
        }
        std::printf("  sung line of 7 notes (glides, vibrato): %zu notes heard, %d right, %d reached legato\n", s.size(), right, legato);
        CHECK(s.size() == line.size() && right == (int)line.size() && legato == (int)line.size() - 1,
              "sung line: %zu heard, %d right, %d legato", s.size(), right, legato);
    }
}

static void testPhrasesV8() {
    std::printf("[v0.8 phrases: articulation, endings, glides, chords, arpeggio]\n");
    // articulation: a legato call gets legato answers, a detached call detached answers
    auto joined = [](float durRatio, float& endsStable, int& total) {
        Params p; p.source = 1; p.patience = 0.6f; p.interruption = 0.f; p.humanize = 0.5f; p.randomness = 0.1f; p.groove = 0.f;
        p.channel = 2; p.scaleLock = 1.f;
        Engine e = makeEngine(p);
        std::vector<MIn> in;
        const std::vector<std::vector<int>> calls = {{60, 62, 64, 65, 67, 65, 64, 62}, {64, 65, 67, 69, 67, 65, 64}, {67, 65, 64, 62, 64, 62, 60},
                                                     {60, 64, 67, 72, 71, 67, 64}, {65, 64, 62, 60, 62, 64, 62}};
        double t = 0.3;
        for (auto& c : calls) {
            for (int pch : c) { in.push_back({t, true, 1, pch, 90}); in.push_back({t + 0.3 * durRatio, false, 1, pch, 0}); t += 0.3; }
            t += 4.5;
        }
        auto cap = runMidi(e, in, t + 2.0);
        // answer notes (channel 2), in order: share joined to the next one; last of each answer: stable?
        std::vector<std::pair<int64_t, int64_t>> notes;
        std::vector<int> pitches;
        for (size_t i = 0; i < cap.ev.size(); ++i) {
            if (!cap.ev[i].on) continue;
            int64_t off = -1;
            for (size_t j = i + 1; j < cap.ev.size(); ++j) if (!cap.ev[j].on && cap.ev[j].pitch == cap.ev[i].pitch) { off = cap.ev[j].t; break; }
            notes.push_back({cap.ev[i].t, off}); pitches.push_back(cap.ev[i].pitch);
        }
        int j = 0, n = 0, stable = 0, answers = 0;
        for (size_t i = 0; i + 1 < notes.size(); ++i) {
            const bool sameAnswer = notes[i + 1].first - notes[i].first < (int64_t)(1.5 * SR);
            if (!sameAnswer) {
                ++answers;
                const int pc = pitches[i] % 12;
                stable += pc == 0 || pc == 4 || pc == 7 || pc == 9 || pc == 5 || pc == 2;   // a chord tone of the moment, broadly
                continue;
            }
            ++n;
            if (notes[i].second >= notes[i + 1].first) ++j;
        }
        endsStable = answers ? (float)stable / answers : 0.f;
        total = (int)notes.size();
        return n ? (float)j / n : 0.f;
    };
    float st1 = 0, st2 = 0;
    int n1 = 0, n2 = 0;
    const float leg = joined(1.05f, st1, n1), det = joined(0.35f, st2, n2);
    std::printf("  you play legato: %.0f %% of its notes joined (%d notes); detached: %.0f %% (%d notes)\n", leg * 100, n1, det * 100, n2);
    CHECK(leg > 0.7f && det < 0.3f, "articulation: legato %.2f, detached %.2f", leg, det);

    // glides: a sung (legato) line is answered with pitch bend slides, ending straight
    {
        Params p; p.patience = 0.6f; p.interruption = 0.f; p.humanize = 0.4f; p.bendRange = 12; p.groove = 0.f; p.fidelity = 0.8f;
        Engine e = makeEngine(p);
        auto sig = sungLine({{62, .45}, {64, .3}, {65, .6}, {64, .3}, {62, .9}}, 0.4);
        auto cap = runEngine(e, sig);
        int moved = 0;
        for (auto& b : cap.bends) moved += b.v != 8192;
        std::printf("  sung line answered with %zu notes and %d pitch bend steps\n", ons(cap).size(), moved);
        CHECK(moved > 10 && !cap.bends.empty() && cap.bends.back().v == 8192, "glides: %d bend steps", moved);
        std::string why;
        CHECK(balanced(cap, why), "glides: %s", why.c_str());
    }
    // chords: with Chords up, notes sound together; you play chords: it answers chords
    auto maxTogether = [](const Capture& cap) {
        int cur = 0, best = 0;
        for (auto& m : cap.ev) { cur += m.on ? 1 : -1; best = std::max(best, cur); }
        return best;
    };
    {
        Params p; p.source = 1; p.patience = 0.6f; p.interruption = 0.f; p.groove = 0.f; p.channel = 2; p.chords = 0.8f;
        Engine e = makeEngine(p);
        std::vector<MIn> in;
        double t = 0.3;
        for (int r = 0; r < 2; ++r)
            for (auto& ch : std::vector<std::vector<int>>{{57, 60, 64}, {53, 57, 60}, {48, 52, 55, 60}, {55, 59, 62}}) {
                for (int pch : ch) { in.push_back({t, true, 1, pch, 85}); in.push_back({t + 0.8, false, 1, pch, 0}); }
                t += 0.9;
            }
        auto cap = runMidi(e, in, t + 14.0);
        const int together = maxTogether(cap);
        if (std::getenv("LPFD_V8_DEBUG")) for (auto& m : cap.ev) if (m.pitch == 67) std::printf("    %.3f %s ch%d p%d v%d\n", m.t / SR, m.on ? "on " : "off", m.ch, m.pitch, m.vel);
        std::printf("  you play chords, Chords 80 %%: up to %d of its notes sound together\n", together);
        CHECK(together >= 3, "chords: only %d together", together);
        std::string why;
        CHECK(balanced(cap, why), "chords: %s", why.c_str());
        // arpeggio: the notes of its chords come one after the other
        p.arpeggio = 1.f;
        Engine e2 = makeEngine(p);
        auto cap2 = runMidi(e2, in, t + 14.0);
        auto o = ons(cap2);
        int gaps = 0, simult = 0;
        for (size_t i = 1; i < o.size(); ++i) { const double d = (o[i].t - o[i - 1].t) / SR; if (d < 0.005) ++simult; else if (d < 0.5) ++gaps; }
        std::printf("  with Arpeggio 100 %%: %zu notes, %d struck together, %d one after the other\n", o.size(), simult, gaps);
        CHECK(simult * 10 <= (int)o.size() && gaps > 5, "arpeggio: %d together of %zu", simult, o.size());
    }
}

static void testEchoV8() {
    std::printf("[v0.8 its own notes coming back]\n");
    // MIDI loop on another channel, later than before (a send that changes the channel, big buffers)
    {
        Params p; p.source = 1; p.patience = 0.05f; p.interruption = 1.f; p.channel = 2;
        Engine e = makeEngine(p);
        Capture cap;
        const int B = 256;
        std::vector<float> z(B, 0.f);
        std::vector<std::pair<int64_t, Midi>> later;
        auto in = midiPhrase(0.2, {60, 64, 67, 72, 67, 64}, 0.5, 0.3);
        size_t next = 0;
        for (int64_t pos = 0; pos < (int64_t)(SR * 6); pos += B) {
            while (next < in.size() && (int64_t)(in[next].t * SR) < pos + B) {
                const MIn& m = in[next++];
                e.addMidiInput((int)std::max<int64_t>(0, (int64_t)(m.t * SR) - pos), m.on, m.ch, m.pitch, m.vel);
            }
            for (auto it = later.begin(); it != later.end();)
                if (it->first < pos + B) { e.addMidiInput((int)std::max<int64_t>(0, it->first - pos), it->second.on, 5, it->second.pitch, it->second.vel); it = later.erase(it); }
                else ++it;
            const size_t before = cap.ev.size();
            cap.base = pos;
            e.process(z.data(), B, Transport{}, cap);
            for (size_t i = before; i < cap.ev.size(); ++i) later.push_back({cap.ev[i].t + (int64_t)(0.15 * SR), cap.ev[i]});   // back 150 ms later, channel 5
        }
        std::vector<TimelineEvent> tl(Timeline::kSize);
        tl.resize((size_t)e.timeline().read(tl.data(), (int)tl.size()));
        int you = 0;
        for (auto& t : tl) you += t.kind == TimelineEvent::PlayerOn;
        std::printf("  6 notes played, its answers come back on channel 5 after 150 ms: %d notes in You, %u recognised as its own\n", you, e.selfHeardCount());
        CHECK(you == 6 && e.selfHeardCount() >= 6, "MIDI echo: %d in You, %u own", you, e.selfHeardCount());
    }
    // audio: its synth reaching the mic
    {
        Params p; p.patience = 0.6f; p.interruption = 0.f; p.groove = 0.f;
        Engine e = makeEngine(p);
        std::vector<float> sig((size_t)(SR * 12.0), 0.f);
        for (auto& n : melody(0.3, 6, 0.3, 0.25, {57, 60, 64, 62, 60, 57})) addTone(sig, n);
        Capture cap;
        const int B = 256;
        for (int64_t pos = 0; pos + B <= (int64_t)sig.size(); pos += B) {
            const size_t before = cap.ev.size();
            cap.base = pos;
            e.process(sig.data() + pos, B, Transport{}, cap);
            for (size_t i = before; i < cap.ev.size(); ++i)
                if (cap.ev[i].on) addTone(sig, {cap.ev[i].t / SR + 0.02, 0.2, midiToHz(cap.ev[i].pitch), 0.25});   // heard 20 ms later
        }
        std::printf("  its synth heard by the mic: %u of its notes recognised as its own, %zu notes in memory for 6 played\n",
                    e.selfHeardCount(), (size_t)e.memorySize());
        CHECK(e.selfHeardCount() >= 3 && e.memorySize() <= 6, "audio echo: %u own, %zu in memory", e.selfHeardCount(), (size_t)e.memorySize());
    }
}

int main() {
    if (std::getenv("LPFD_ONLY_POLY")) { testPolyphonyV9(); std::printf("\n%d passed, %d failed\n", g_pass, g_fail); return g_fail ? 1 : 0; }
    // quiet playing over other noise draws: LPFD_ROBUST_SEEDS=150
    if (const char* sd = std::getenv("LPFD_ROBUST_SEEDS")) { int bad = 0; for (g_seed = 1; g_seed <= (uint32_t)std::atoi(sd); ++g_seed) { int f0 = g_fail; testRobustness(); bad += g_fail > f0; } std::printf("ROB bad %d\n", bad); return 0; }
    std::setvbuf(stdout, nullptr, _IONBF, 0);   // a crash then shows where it happened
    if (const char* n = std::getenv("LPFD_FUZZ_SEEDS")) {   // extra fuzzing: LPFD_FUZZ_SEEDS=200
        for (uint32_t sd = 1; sd <= (uint32_t)std::atoi(n); ++sd) testNoAllocAndFuzz(sd);
        std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
        return g_fail ? 1 : 0;
    }
    testPitchAccuracy();
    testMelodyAndRepeats();
    testExpressive();
    testRobustness();
    testNoiseAndSilence();
    testReflex();
    testListenMode();
    testInterjection();
    testYield();
    testRangeScaleBalance();
    testFidelity();
    testGrid();
    testBright();
    testHarmony();
    testRandomAndHumanize();
    testMidiInput();
    testTimelineAndPhase();
    testReactivityV6();
    testBandV6();
    testExpressionV6();
    testTimelineMidiV7();
    testScaleV7();
    testRhythmV7();
    testListeningV8();
    testHeldChordsV81();
    testPolyphonyV9();
    testQuantizeV11();
    testPhrasesV8();
    testEchoV8();
    testNoAllocAndFuzz();
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
