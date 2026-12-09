#include <cstdlib>
#include <cstdio>
#include "engine.h"
#include <algorithm>
#include <climits>
#include <cmath>

namespace lpfd {

void Engine::prepare(double sampleRate) {
    sr_ = sampleRate;
    analyzer_.prepare(sampleRate);
    pulse_.prepare(sampleRate);
    reset();
}

void Engine::reset() {
    analyzer_.reset();
    memory_.clear();
    recent_.clear();
    lastStartTime_ = -1;
    now_ = 0;
    newEvents_ = 0;
    answering_ = false;
    for (auto& s : pool_) s.used = false;
    std::fill(soundId_, soundId_ + 128, 0u);
    harmony_ = Harmony();
    timeline_.clear();
    phase_ = Phase::Silence; notesSent_ = 0; testNoteRequested_ = false;
    midiQn_ = 0; heldCount_ = 0;
    std::fill(held_, held_ + 128, false);
    std::fill(echoHeld_, echoHeld_ + 128, false);
    std::fill(lastEmitOn_, lastEmitOn_ + 128, (int64_t)-1000000);
    midiLastActive_ = -1000000; lastMidiStart_ = -1000000; lastMidiEventPitch_ = -1;
    std::fill(midiKeyHist_, midiKeyHist_ + 12, 0.f);
    std::fill(midiChordC_, midiChordC_ + 12, 0.f);
    lastAttack_ = -1000000;
    velLo_ = velHi_ = -1.f;
    midiBendSemis_ = 0.f; bendSmooth_ = 0.f; lastBendOut_ = 8192;
    lastAttackDb_ = -120.f;
    feelOffset_ = feelSwing_ = feelTriplets_ = 0.f; feelCount_ = 0;
    glideUntil_ = -1; polyHeard_ = 1.f; lastStrike_ = 0; earChordN_ = 0; earStartShown_ = -1; lastChordN_ = 0; lastChordAt_ = -1;
    selfStart_ = false;
    pulse_.reset();
    onsets_.clear();
    lastPlayAlongBeat_ = -1000000000;
    playAlongShown_ = false;
}

void Engine::setParams(const Params& p) {
    p_ = p;
    p_.patience = std::clamp(p_.patience, 0.f, 1.f);
    p_.interruption = std::clamp(p_.interruption, 0.f, 1.f);
    p_.length = std::clamp(p_.length, 0.1f, 4.f);
    p_.memory = std::clamp(p_.memory, 0.f, 1.f);
    p_.fidelity = std::clamp(p_.fidelity, 0.f, 1.f);
    p_.contrast = std::clamp(p_.contrast, 0.f, 1.f);
    p_.scaleLock = std::clamp(p_.scaleLock, 0.f, 1.f);
    p_.rangeLow = std::clamp(p_.rangeLow, 0, 127);
    p_.rangeHigh = std::clamp(p_.rangeHigh, 0, 127);
    p_.channel = std::clamp(p_.channel, 1, 16);
    p_.grid = std::clamp(p_.grid, 0, 4);
    p_.randomness = std::clamp(p_.randomness, 0.f, 1.f);
    p_.humanize = std::clamp(p_.humanize, 0.f, 1.f);
    p_.source = std::clamp(p_.source, 0, 2);
    p_.midiInChannel = std::clamp(p_.midiInChannel, 0, 16);
    p_.velMode = std::clamp(p_.velMode, 0, 3);
    p_.velAmount = std::clamp(p_.velAmount, 0.f, 2.f);
    p_.velFixed = std::clamp(p_.velFixed, 1, 127);
    p_.velLowDb = std::clamp(p_.velLowDb, -70.f, -3.f);
    p_.velHighDb = std::clamp(p_.velHighDb, p_.velLowDb + 3.f, 0.f);
    p_.scaleMode = std::clamp(p_.scaleMode, 0, 3);
    p_.scaleRoot = ((p_.scaleRoot % 12) + 12) % 12;
    p_.scaleType = std::clamp(p_.scaleType, 0, Harmony::NumScales - 1);
    p_.scaleCustom &= 0xFFF;
    p_.groove = std::clamp(p_.groove, 0.f, 1.f);
    p_.sustain = std::clamp(p_.sustain, 0.f, 1.f);
    p_.bend = std::clamp(p_.bend, 0.f, 1.f);
    p_.bendRange = std::clamp(p_.bendRange, 1, 96);
}

float Engine::rnd() {
    uint32_t x = rng_;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    rng_ = x;
    return (x >> 8) * (1.f / 16777216.f);
}

int Engine::eventsNeeded() const {
    if (p_.patience >= 0.98f) return INT_MAX;
    return 1 + (int)std::lround(p_.patience * p_.patience * 15.f);
}

double Engine::silenceWaitSeconds() const {
    return 0.08 + 1.92 * std::pow((double)p_.patience, 1.5);
}

int Engine::foldToRange(int p) const {
    const int lo = std::min(p_.rangeLow, p_.rangeHigh);
    const int hi = std::max(p_.rangeLow, p_.rangeHigh);
    if (hi - lo < 12) return std::clamp(p, lo, hi);
    while (p > hi) p -= 12;
    while (p < lo) p += 12;
    return p;
}

// ------------------------------------------------------------------ harmony
static const uint16_t kScaleMasks[Harmony::NumScales] = {
    0b101010110101, // major        0 2 4 5 7 9 11
    0b010110101101, // minor        0 2 3 5 7 8 10
    0b011010101101, // dorian       0 2 3 5 7 9 10
    0b011010110101, // mixolydian   0 2 4 5 7 9 10
    0b010110101011, // phrygian     0 1 3 5 7 8 10
    0b101011010101, // lydian       0 2 4 6 7 9 11
    0b100110101101, // harm. minor  0 2 3 5 7 8 11
    0b001010010101, // maj penta    0 2 4 7 9
    0b010010101001, // min penta    0 3 5 7 10
    0b010011101001, // blues        0 3 5 6 7 10
    0b010101010101, // whole tone   0 2 4 6 8 10
};
static const uint16_t kChordMasks[Harmony::NumChords] = {
    (1 << 0) | (1 << 4) | (1 << 7),             // maj
    (1 << 0) | (1 << 3) | (1 << 7),             // min
    (1 << 0) | (1 << 4) | (1 << 7) | (1 << 10), // 7
    (1 << 0) | (1 << 4) | (1 << 7) | (1 << 11), // maj7
    (1 << 0) | (1 << 3) | (1 << 7) | (1 << 10), // m7
    (1 << 0) | (1 << 3) | (1 << 6),             // dim
    (1 << 0) | (1 << 5) | (1 << 7),             // sus4
    (1 << 0) | (1 << 7),                        // 5
};

static uint16_t rotateMask(uint16_t m, int root) {
    uint32_t x = ((uint32_t)m << root) | ((uint32_t)m >> (12 - root));
    return (uint16_t)(x & 0xFFF);
}
static int popcount12(uint16_t m) { int c = 0; for (int i = 0; i < 12; ++i) c += (m >> i) & 1; return c; }

const char* Harmony::scaleName(int s) {
    static const char* n[] = {"major", "minor", "dorian", "mixolydian", "phrygian", "lydian",
                              "harmonic minor", "major pentatonic", "minor pentatonic", "blues", "whole tone"};
    return s >= 0 && s < NumScales ? n[s] : "";
}
const char* Harmony::chordSuffix(int c) {
    static const char* n[] = {"", "m", "7", "maj7", "m7", "dim", "sus4", "5"};
    return c >= 0 && c < NumChords ? n[c] : "";
}
const char* Harmony::pcName(int pc) {
    static const char* n[] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    return pc >= 0 && pc < 12 ? n[pc] : "";
}
const char* Harmony::pcLetter(int pc) {
    static const char* n[] = {"C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B"};
    return pc >= 0 && pc < 12 ? n[pc] : "";
}

// remove the faint floor (leakage, stray harmonics) so that only real notes vote
static void floor12(float* v, float f) {
    for (int i = 0; i < 12; ++i) v[i] = std::max(0.f, v[i] - f);
    float s = 0.f;
    for (int i = 0; i < 12; ++i) s += v[i];
    if (s > 1e-9f) for (int i = 0; i < 12; ++i) v[i] /= s;
}

static void normalise12(float* v) {
    float s = 0.f;
    for (int i = 0; i < 12; ++i) s += v[i];
    if (s > 1e-9f) for (int i = 0; i < 12; ++i) v[i] /= s;
}

void Engine::updateHarmony() {
    // --- key: long-term audio chroma + notes in memory
    float audioK[12], notesK[12] = {}, keyV[12] = {};
    const float wA = analyzer_.chroma(true, audioK);
    float wN = 0.f;
    const int64_t cnt = memory_.count();
    const int64_t window = (int64_t)std::lround(8.0 * std::pow(2.0, p_.memory * 9.0));
    // a note whose pitch class is absent from the audio spectrum is probably a pitch-tracker
    // error on polyphonic sound (a 'missing fundamental'): it counts less
    const bool chromaKOk = p_.source != 1 && wA > 0.01f;
    for (int64_t s = std::max(memory_.first(), cnt - std::max<int64_t>(window, 32)); s < cnt; ++s) {
        const MemEvent& e = memory_.at(s);
        if (!e.pitched) continue;
        const int pc = (((int)std::lround(e.pitch)) % 12 + 12) % 12;
        float w = e.velocity * (e.dur > 0.f ? std::min(e.dur, 1.f) : 0.25f) + 0.01f;
        if (chromaKOk && !e.midi) w *= std::clamp(audioK[pc] * 12.f, 0.1f, 1.f);
        notesK[pc] += w; wN += 1.f;
    }
    normalise12(notesK);
    const bool useAudio = p_.source != 1, useMidi = p_.source != 0;
    float midiK[12];
    float wM = 0.f;
    for (int i = 0; i < 12; ++i) { midiK[i] = midiKeyHist_[i]; wM += midiK[i]; }
    normalise12(midiK);
    // (the MIDI histories also hold the chords heard by ear, note by note)
    const bool haveA = useAudio && wA > 20.f, haveN = wN >= 1.f, haveM = wM > 1.f;
    {
        const int k = (int)haveA + (int)haveN + (int)haveM;
        for (int i = 0; i < 12; ++i)
            keyV[i] = k ? ((haveA ? audioK[i] : 0.f) + (haveN ? notesK[i] : 0.f) + (haveM ? midiK[i] : 0.f)) / k : 0.f;
    }
    if (haveM) wN += wM;   // MIDI notes are certain: they count as evidence
    floor12(keyV, 0.03f);
    harmony_.keyRoot = -1; harmony_.scaleMask = 0; harmony_.keyConfidence = 0.f;
    if ((haveA || haveN || haveM) && !(wN >= 6.f || wA > 100.f)) {
        // not enough heard yet to name a scale: stay on the notes actually played
        for (int i = 0; i < 12; ++i) if (keyV[i] > 0.05f) harmony_.scaleMask |= (uint16_t)(1 << i);
    } else if (haveA || haveN || haveM) {
        float best = -1e9f;
        for (int sc = 0; sc < Harmony::NumScales; ++sc)
            for (int root = 0; root < 12; ++root) {
                const uint16_t m = rotateMask(kScaleMasks[sc], root);
                float in = 0.f;
                for (int i = 0; i < 12; ++i) if (m >> i & 1) in += keyV[i];
                const float score = in - 1.2f * (1.f - in) - 0.02f * popcount12(m) +
                                    0.25f * keyV[root] + 0.08f * keyV[(root + 7) % 12];
                if (score > best) {
                    best = score;
                    harmony_.keyRoot = root; harmony_.scale = sc; harmony_.scaleMask = m;
                    harmony_.keyConfidence = std::clamp(2.f * in - 1.f, 0.f, 1.f);
                }
            }
    }

    // --- chord: short-term audio chroma + the last notes, weighted by how recent they are
    float audioC[12], notesC[12] = {}, chordV[12] = {};
    const float wC = analyzer_.chroma(false, audioC);
    const bool chromaCOk = p_.source != 1 && wC > 0.01f;   // shape of the chroma survives its decay
    float wR = 0.f;
    for (int64_t s = recent_.first(); s < recent_.count(); ++s) {
        const MemEvent& e = recent_.at(s);
        if (!e.pitched || (e.chord && !e.midi)) continue;   // (a chord by ear: all its notes count, above)
        const float age = (float)((now_ - e.time) / sr_);
        float w = e.velocity * std::exp(-std::max(0.f, age) / 1.5f) *
                  (e.dur > 0.f ? std::min(e.dur, 1.f) : 0.3f);
        if (chromaCOk && !e.midi) w *= std::clamp(audioC[(((int)std::lround(e.pitch)) % 12 + 12) % 12] * 12.f, 0.1f, 1.f);
        notesC[(((int)std::lround(e.pitch)) % 12 + 12) % 12] += w;
        wR += w;
    }
    normalise12(notesC);
    const bool haveC = useAudio && wC > 5.f, haveR = wR > 0.05f;
    float midiC[12], heldC[12] = {};
    float wMC = 0.f, wH = 0.f;
    for (int i = 0; i < 12; ++i) { midiC[i] = midiChordC_[i]; wMC += midiC[i]; }
    normalise12(midiC);
    if (useMidi)
        for (int p = 0; p < 128; ++p)
            if (held_[p]) { heldC[p % 12] += 0.3f + heldVel_[p]; wH += 1.f; }
    normalise12(heldC);
    const bool haveMC = wMC > 0.2f, haveH = wH > 0.f;
    {
        const int k = (int)haveC + (int)haveR + (int)haveMC;
        for (int i = 0; i < 12; ++i) {
            const float rest = k ? ((haveC ? audioC[i] : 0.f) + (haveR ? notesC[i] : 0.f) + (haveMC ? midiC[i] : 0.f)) / k : 0.f;
            // notes held on the keyboard are the chord, the rest only colours it
            chordV[i] = haveH ? 0.75f * heldC[i] + 0.25f * rest : rest;
        }
    }
    floor12(chordV, 0.04f);
    harmony_.chordRoot = -1; harmony_.chordMask = 0; harmony_.chordConfidence = 0.f;
    if (haveC || haveR || haveMC || haveH) {
        float best = -1e9f;
        for (int ch = 0; ch < Harmony::NumChords; ++ch)
            for (int root = 0; root < 12; ++root) {
                const uint16_t m = rotateMask(kChordMasks[ch], root);
                float in = 0.f;
                for (int i = 0; i < 12; ++i) if (m >> i & 1) in += chordV[i];
                const float score = in - (1.f - in) - 0.04f * popcount12(m) + 0.3f * chordV[root];
                if (score > best) {
                    best = score;
                    harmony_.chordRoot = root; harmony_.chord = ch; harmony_.chordMask = m;
                    harmony_.chordConfidence = std::clamp(2.f * in - 1.f, 0.f, 1.f);
                }
            }
    }
}

uint16_t Engine::answerScaleMask() const {
    switch (p_.scaleMode) {
        case 1: return 0;                                                       // free
        case 2: return rotateMask(kScaleMasks[p_.scaleType], p_.scaleRoot);     // fixed
        case 3: return (uint16_t)(p_.scaleCustom ? p_.scaleCustom : 0xFFF);     // custom
        default: return harmony_.scaleMask;                                     // what it heard
    }
}

float Engine::playerMeanVel() const {
    if (recent_.empty()) return 0.6f;
    float s = 0.f;
    for (int64_t i = recent_.first(); i < recent_.count(); ++i) s += recent_.at(i).velocity;
    return s / (float)recent_.size();
}

// velocity of an answer note, 0..1. `imitated`: the note it is quoting; `followed`: yours at the
// same place in your last notes; `mean`: your current level; `accent`: added on strong beats.
float Engine::answerVel(float imitated, float followed, float mean, float accent) {
    float v;
    switch (p_.velMode) {
        case 1: v = imitated; break;
        case 2: v = 1.05f - followed; break;
        case 3: v = p_.velFixed / 127.f; break;
        default: v = followed; break;
    }
    if (p_.velMode != 3) {
        const float c = p_.velMode == 2 ? 1.05f - mean : mean;
        v = c + (v - c) * p_.velAmount + accent;
    }
    v += p_.humanize * 0.06f * rndSigned();
    return std::clamp(v, 0.02f, 1.f);
}

int Engine::snapToMask(int p, uint16_t mask, int dir) {
    if (!mask) return p;
    const int s = dir >= 0 ? 1 : -1;
    for (int d = 0; d <= 6; ++d) {
        const int a = p + d * s, b = p - d * s;
        if (mask >> (((a % 12) + 12) % 12) & 1) return a;
        if (mask >> (((b % 12) + 12) % 12) & 1) return b;
    }
    return p;
}

// An invented note near `prev`: a chord tone (leap) or a scale step.
int Engine::randomTone(int prev, bool chordTone) {
    const uint16_t sm = p_.scaleMode == 1 ? (uint16_t)0xFFF : answerScaleMask();
    uint16_t mask = sm;
    if (chordTone && harmony_.chordMask && p_.scaleMode == 0) {
        const uint16_t both = sm ? (uint16_t)(harmony_.chordMask & sm) : harmony_.chordMask;   // chord tones in the scale
        if (both) mask = both;
    }
    if (!mask) return prev;
    int cand[16];
    int nc = 0;
    const int span = chordTone ? 9 : 4;
    for (int d = -span; d <= span && nc < 16; ++d) {
        if (d == 0 && rnd() < 0.7f) continue;     // prefer moving
        const int q = prev + d;
        if (mask >> (((q % 12) + 12) % 12) & 1) cand[nc++] = q;
    }
    if (!nc) return snapToMask(prev, mask, 1);
    return cand[std::min(nc - 1, (int)(rnd() * nc))];
}

int Engine::generate(int n, GenNote* out, int cap) {
    if (memory_.empty()) return 0;
    cap = std::clamp(cap, 1, kMaxAnswer);
    n = std::clamp(n, 1, cap);
    updateHarmony();
    const int64_t cnt = memory_.count();
    const int64_t window = (int64_t)std::lround(8.0 * std::pow(2.0, p_.memory * 9.0));
    const int64_t base = std::max(memory_.first(), cnt - window);
    const uint16_t scaleMask = answerScaleMask();
    const bool inventOk = scaleMask != 0 || p_.scaleMode == 1;   // free: invents chromatically
    const float r = p_.randomness, h = p_.humanize;

    // context = what was just played
    int8_t ctxI[16], ctxR[16];
    int ctxLen = 0;
    float meanPitch = 0.f, meanIoi = 0.f;
    int nIoi = 0;
    for (int64_t s = recent_.first(); s < recent_.count(); ++s) {
        const MemEvent& e = recent_.at(s);
        ctxI[ctxLen] = e.interval; ctxR[ctxLen] = e.ioiClass; ++ctxLen;
        meanPitch += e.pitch;
        if (s > recent_.first() && e.ioi < 3.f) { meanIoi += e.ioi; ++nIoi; }
    }
    int prev;
    if (ctxLen > 0) {
        meanPitch /= ctxLen;
        prev = (int)std::lround(recent_.last().pitch);
    } else {
        meanPitch = memory_.last().pitch;
        prev = (int)std::lround(meanPitch);
    }
    meanIoi = nIoi ? meanIoi / nIoi : 0.3f;
    const float meanVel = playerMeanVel();

    const float c = p_.contrast;
    const float center = 0.5f * (p_.rangeLow + p_.rangeHigh);
    if (rnd() < c * 0.8f) prev += meanPitch < center ? 12 : -12;
    prev = foldToRange(prev);
    const float target = meanIoi < 0.2f ? 2.f : (meanIoi > 0.6f ? 0.5f : 1.f);
    const float factor = 1.f + (target - 1.f) * c;

    const int maxOrder = (int)std::lround(p_.fidelity * 4.f);
    float t = 0.f;
    int k = 0;
    for (int i = 0; i < n && k < cap; ++i) {
        int ord = maxOrder;
        if (rnd() < (1.f - p_.fidelity) * 0.25f) ord = 0;
        int64_t pick = -1;
        for (int order = std::min(ord, ctxLen); order >= 1 && pick < 0; --order) {
            int matches = 0;
            for (int64_t s = base + order; s < cnt; ++s) {
                bool ok = true;
                for (int j = 1; j <= order && ok; ++j) {
                    const MemEvent& e = memory_.at(s - j);
                    ok = e.interval == ctxI[ctxLen - j] &&
                         std::abs(e.ioiClass - ctxR[ctxLen - j]) <= 1;
                }
                if (ok) {
                    ++matches;
                    if (rnd() * matches < 1.f) pick = s;
                }
            }
        }
        if (pick < 0) pick = base + std::min<int64_t>(cnt - base - 1, (int64_t)(rnd() * (cnt - base)));
        const MemEvent& e = memory_.at(pick);

        int interval = e.interval;
        if (rnd() < c * 0.6f) interval = -interval;

        // rhythm (with occasional random displacement)
        if (i > 0) {
            float ioi = e.ioi * factor;
            if (rnd() < r * 0.25f) {
                const float m[] = {0.5f, 1.5f, 2.f};
                ioi *= m[std::min(2, (int)(rnd() * 3.f))];
            }
            t += std::clamp(ioi, 0.03f, 2.f);
        }

        // pitch: learnt, then maybe invented, then maybe pulled into the scale
        int pitch = foldToRange(prev + interval);
        const bool edge = i == 0 || i == n - 1;
        if (inventOk && rnd() < r * 0.5f)
            pitch = foldToRange(randomTone(prev, edge || rnd() < 0.4f));
        if (scaleMask && rnd() < p_.scaleLock)
            pitch = foldToRange(snapToMask(pitch, scaleMask, interval));
        if (edge && harmony_.chordMask && p_.scaleMode == 0 && rnd() < r * 0.6f)   // land on a chord tone
            pitch = foldToRange(snapToMask(pitch, harmony_.chordMask, interval));

        // a breath: skip a note now and then (keeps its time slot)
        const bool rest = i > 0 && i < n - 1 && rnd() < r * 0.12f;

        float dur = e.dur > 0.f ? e.dur : std::min(e.ioi, 0.3f);
        dur *= factor;
        dur *= 1.f + h * 0.3f * rndSigned();
        if (i == n - 1) dur *= 1.f + 0.8f * h;                     // let the last note ring
        dur = std::clamp(dur, 0.03f, 4.f);

        // your last notes, in order: answer note i takes the accent of your note at the same place
        float followed = meanVel;
        if (!recent_.empty()) {
            const int64_t idx = std::clamp<int64_t>(recent_.count() - n + i, recent_.first(), recent_.count() - 1);
            followed = recent_.at(idx).velocity;
        }
        const float vel = answerVel(e.velocity, followed, meanVel, 0.f);
        const int midiVel = std::clamp((int)std::lround(1.f + vel * 126.f), 1, 127);

        float when = t;
        if (i > 0) when = std::max(0.f, t + h * 0.025f * 0.5f * (rndSigned() + rndSigned()));

        if (!rest) {
            // ornament: a quick neighbour note just before
            if (scaleMask && when > 0.08f && k + 1 < cap && rnd() < r * 0.12f) {
                const int dir = rnd() < 0.5f ? 1 : -1;
                int g = snapToMask(pitch + dir, scaleMask, dir);
                if (g == pitch) g = snapToMask(pitch + 2 * dir, scaleMask, dir);
                if (g != pitch) {
                    out[k].time = when - 0.06f;
                    out[k].dur = 0.05f;
                    out[k].pitch = std::clamp(foldToRange(g), 0, 127);
                    out[k].velocity = std::max(1, midiVel * 3 / 4);
                    ++k;
                }
            }
            out[k].time = when;
            out[k].dur = dur;
            out[k].pitch = std::clamp(pitch, 0, 127);
            out[k].velocity = midiVel;
            ++k;
            prev = pitch;
        }

        if (ctxLen == 16) {
            for (int q = 1; q < 16; ++q) { ctxI[q - 1] = ctxI[q]; ctxR[q - 1] = ctxR[q]; }
            --ctxLen;
        }
        ctxI[ctxLen] = (int8_t)std::clamp(interval, -24, 24);
        ctxR[ctxLen] = e.ioiClass;
        ++ctxLen;
    }
    return k;
}

int64_t Engine::snapToGrid(int64_t t, const Transport& tr, int64_t blockStart) const {
    if (p_.grid == 0 || !tr.valid || !tr.playing || tr.bpm <= 0.0) return t;
    const double spb = sr_ * 60.0 / tr.bpm;
    const double step = p_.grid == 1 ? 1.0 : (p_.grid == 2 ? 0.5 : 0.25);   // (Auto: quantize() places the notes)
    const double ppq = tr.ppqAtBlockStart + (double)(t - blockStart) / spb;
    const double next = std::ceil(ppq / step - 1e-6) * step;
    return blockStart + (int64_t)std::llround((next - tr.ppqAtBlockStart) * spb);
}

void Engine::learnFeel(int64_t time, const Transport& tr, int64_t blockStart) {
    if (!tr.valid || !tr.playing || tr.bpm <= 0.0) return;
    const double spb = sr_ * 60.0 / tr.bpm;
    const double ppq = tr.ppqAtBlockStart + (double)(time - blockStart) / spb;
    const double fr = ppq - std::floor(ppq);
    // nearest sixteenth and nearest triplet eighth/sixteenth: which grid you are on
    const double e16 = fr * 4.0 - std::round(fr * 4.0), e6 = fr * 6.0 - std::round(fr * 6.0);
    const float d16 = (float)std::fabs(e16 / 4.0), d6 = (float)std::fabs(e6 / 6.0);
    if (d16 > 0.1f && d6 > 0.1f) return;                     // far from any grid: not a timing cue
    const float a = feelCount_ < 20 ? 1.f / (float)(feelCount_ + 1) : 0.05f;
    ++feelCount_;
    // triplets only when they clearly fit better than sixteenths (both fit the beat and its half)
    const double near8 = std::fabs(fr - 0.5), near0 = std::min(fr, 1.0 - fr);
    if (near0 > 0.06 && near8 > 0.06) feelTriplets_ += a * ((d6 < 0.5f * d16 ? 1.f : 0.f) - feelTriplets_);
    // swing: an off-beat eighth played late (between the straight eighth and the triplet)
    if (fr > 0.44 && fr < 0.72) feelSwing_ += a * ((float)std::max(0.0, fr - 0.5) - feelSwing_);
    // ahead or behind: the signed distance to the nearest sixteenth, on notes that sit near one
    else if (d16 < 0.06f) feelOffset_ += a * ((float)(e16 / 4.0) - feelOffset_);
}

void Engine::quantize(GenNote* notes, int k, int64_t t, const Transport& tr, int64_t blockStart) {
    if (p_.grid == 0 || k <= 0 || !tr.valid || !tr.playing || tr.bpm <= 0.0) return;
    const double spb = sr_ * 60.0 / tr.bpm, bps = tr.bpm / 60.0;
    const double ppqT = tr.ppqAtBlockStart + (double)(t - blockStart) / spb;   // the answer's start
    // the divisions it may use (in beats), and what each costs: the simpler, the likelier
    double divs[5];
    float cost[5];
    int nd = 0;
    if (p_.grid == 4) {
        const float tri = std::clamp(feelTriplets_, 0.f, 1.f);
        const double d[5] = {1.0, 0.5, 0.25, 1.0 / 3.0, 1.0 / 6.0};
        const float c[5] = {0.f, 0.012f, 0.03f, 0.04f - 0.03f * tri, 0.07f - 0.045f * tri};
        for (int i = 0; i < 5; ++i) { divs[nd] = d[i]; cost[nd] = c[i]; ++nd; }
    } else {
        divs[0] = p_.grid == 1 ? 1.0 : (p_.grid == 2 ? 0.5 : 0.25);
        cost[0] = 0.f; nd = 1;
    }
    // where each note falls, in beats from the bar line before the answer
    double pos[kMaxAnswer];
    for (int i = 0; i < k; ++i) pos[i] = ppqT + notes[i].time * bps;
    double q[kMaxAnswer], dv[kMaxAnswer];
    // beat by beat, the division whose points are closest to its notes (two melody notes never
    // on one point). The phrase may also start a little later (up to a beat) if that puts it
    // on simpler points: its own timing is free, only its rhythm matters.
    auto place = [&](double sh, bool write) {
        double total = 0.0;
        int i = 0;
        while (i < k) {
            const double beat = std::floor(pos[i] + sh + 1e-9);
            int j = i;
            while (j < k && pos[j] + sh < beat + 1.0 - 1e-9) ++j;    // notes [i, j) start in this beat
            int best = 0; double bestCost = 1e9;
            for (int d = 0; d < nd; ++d) {
                double c = cost[d], last = -1e9;
                for (int m = i; m < j; ++m) {
                    const double x = pos[m] + sh, p = beat + std::round((x - beat) / divs[d]) * divs[d];
                    c += std::fabs(p - x);
                    if (!notes[m].harmony) {
                        if (p <= last + 1e-9) c += 0.5;
                        last = p;
                    }
                    if (m == 0 && p < ppqT - 1e-9) c += 1.0;            // never before now
                }
                if (c < bestCost) { bestCost = c; best = d; }
            }
            total += bestCost;
            if (write)
                for (int m = i; m < j; ++m) { q[m] = beat + std::round((pos[m] + sh - beat) / divs[best]) * divs[best]; dv[m] = divs[best]; }
            i = j;
        }
        return total + 0.03 * sh;   // (sooner is better)
    };
    double bestSh = 0.0, bestTotal = 1e18;
    for (int s24 = 0; s24 < 24; ++s24) {
        const double tot = place(s24 / 24.0, false);
        if (tot < bestTotal - 1e-9) { bestTotal = tot; bestSh = s24 / 24.0; }
    }
    place(bestSh, true);
    for (int m = 0; m < k; ++m) pos[m] += bestSh;   // (the moves below are measured from here)
    // a melody note never lands with or before the one before it (it moves to the next point
    // of the finest grid); chord notes keep their place against the melody note they sound
    // with (a strum or an arpeggio stays one)
    double lastMel = -1e9;
    for (int m = 0; m < k; ++m) {
        if (notes[m].harmony) continue;
        while (q[m] <= lastMel + 1e-9) q[m] += dv[m];
        lastMel = q[m];
    }
    for (int m = 0; m < k; ++m) {
        if (!notes[m].harmony) continue;
        int near = -1;
        for (int n2 = 0; n2 < k; ++n2)
            if (!notes[n2].harmony && (near < 0 || std::fabs(pos[n2] - pos[m]) < std::fabs(pos[near] - pos[m]))) near = n2;
        if (near >= 0 && std::fabs(pos[near] - pos[m]) < 0.2) q[m] = q[near] + (pos[m] - pos[near]);
    }
    // it never starts before now: everything moves to the first grid point after the trigger
    const double shift = (q[0] < ppqT - 1e-9) ? std::ceil(ppqT - q[0] - 1e-9) : 0.0;   // (whole beats: the grid stays the grid)
    const double moved = bestSh;
    // its feel: your swing on off-beat eighths, then, with Humanize, a little behind on
    // off-beats, a touch ahead on strong beats, and your own lean; a slow drift, not a jitter
    const float h = p_.humanize;
    const double swing = std::clamp((double)feelSwing_, 0.0, 1.0 / 6.0);
    double drift = 0.0;
    for (int m = 0; m < k; ++m) {
        double p = q[m] + shift;
        const double fr = p - std::floor(p);
        const bool offEighth = std::fabs(fr - 0.5) < 1e-6, onBeat = fr < 1e-6;
        if (offEighth) p += swing;
        if (h > 0.f) {
            if (!notes[m].harmony) drift = 0.7 * drift + 0.3 * rndSigned() * 0.02;
            double lean = 0.6 * feelOffset_ + drift;
            if (offEighth || std::fabs(fr - 0.25) < 1e-6 || std::fabs(fr - 0.75) < 1e-6) lean += 0.018;
            else if (onBeat) lean -= 0.006;
            p += h * lean;
        }
        const double dt = (p - (pos[m] - moved)) / bps;   // seconds moved
        notes[m].time = std::max(0.f, (float)(notes[m].time + dt));
        // a melody note shortened so that it ends before the next one starts (legato kept)
    }
    for (int m = 0; m < k; ++m) {
        if (notes[m].harmony) continue;
        for (int n2 = m + 1; n2 < k; ++n2)
            if (!notes[n2].harmony) {
                const float gap = notes[n2].time - notes[m].time;
                if (gap > 0.f && notes[m].dur > gap + 0.03f) notes[m].dur = gap + 0.015f;
                break;
            }
    }
}

void Engine::schedule(int64_t t, uint32_t id, int pitch, int vel, bool on, bool tied, int64_t onTime, int64_t plannedOff) {
    for (auto& s : pool_) {
        if (!s.used) {
            s.used = true; s.time = t; s.id = id;
            s.pitch = (uint8_t)pitch; s.vel = (uint8_t)vel; s.on = on;
            s.tied = tied; s.onTime = onTime; s.plannedOff = plannedOff;
            s.bend = -1;
            return;
        }
    }
}

// ---------------------------------------------------------------- rhythm
// An answer on the pulse of your playing: your last beats (as many as you played, times Length)
// are taken slot by slot from the grid of your pulse, varied a little (less with more Groove and
// Fidelity), or turned into their complement (Contrast: it plays in your gaps), then played from
// the next beat. Pitches: yours (Fidelity) or its own phrase over your rhythm.
int Engine::generateGroove(int64_t t, int heard, GenNote* out, int cap) {
    if (onsets_.empty()) return generate(std::max(1, heard), out, cap);
    const double P = pulse_.period(), sl = pulse_.slot();
    const int div = pulse_.division();
    const float g = p_.groove, fid = p_.fidelity, h = p_.humanize;
    const int64_t last = onsets_.last().time;
    const int64_t i0 = std::max(onsets_.first(), onsets_.count() - std::max(heard, 1));
    const double phraseBeats = (double)(last - onsets_.at(i0).time) / P + 1.0;
    const int L = std::clamp((int)std::lround(phraseBeats * p_.length), 1, std::max(1, 32 / div));
    const int nSlots = L * div;
    const int64_t we = pulse_.nextBeat(last + (int64_t)(0.35 * sl));
    const int64_t ws = we - (int64_t)std::llround(L * P);

    int64_t src[32];
    bool fill[32] = {};
    double dev[32] = {};
    for (int i = 0; i < 32; ++i) src[i] = -1;
    int occ = 0;
    for (int64_t i = onsets_.count() - 1; i >= onsets_.first(); --i) {
        const MemEvent& o = onsets_.at(i);
        if ((double)o.time < (double)ws - sl * 0.5) break;
        if ((double)o.time >= (double)we - sl * 0.5) continue;
        const int64_t idx = pulse_.slotIndex(ws, o.time);
        if (idx < 0 || idx >= nSlots) continue;
        if (src[idx] < 0) ++occ;
        src[idx] = i;                             // going back: the earliest attack in a slot wins
        dev[idx] = (double)(o.time - pulse_.slotTime(ws, idx));
    }
    if (!occ) return generate(std::max(1, heard), out, cap);

    const float var = ((1.f - fid) * 0.4f + p_.randomness * 0.4f) * (1.f - 0.6f * g);
    if (rnd() < p_.contrast * 0.8f) {
        // it plays in your gaps, about as many notes as you played
        int freeIdx[32], nf = 0;
        for (int i = 0; i < nSlots; ++i) if (src[i] < 0) freeIdx[nf++] = i;
        int want = std::min(occ, nf);
        int64_t nearest = -1;
        for (int i = 0; i < nSlots; ++i) if (src[i] >= 0) { nearest = src[i]; break; }
        for (int i = 0; i < nSlots; ++i) src[i] = -1;
        while (want > 0 && nf > 0) {
            float tot = 0.f;
            for (int j = 0; j < nf; ++j) tot += freeIdx[j] % div ? 2.f : 1.f;   // offbeats first
            float r = rnd() * tot;
            int pick = nf - 1;
            for (int j = 0; j < nf; ++j) { r -= freeIdx[j] % div ? 2.f : 1.f; if (r <= 0.f) { pick = j; break; } }
            src[freeIdx[pick]] = nearest; fill[freeIdx[pick]] = true; dev[freeIdx[pick]] = 0.0;
            freeIdx[pick] = freeIdx[--nf];
            --want;
        }
    } else if (var > 0.f) {
        bool firstSeen = false;
        for (int i = 0; i < nSlots; ++i) {
            if (src[i] < 0) continue;
            if (!firstSeen) { firstSeen = true; continue; }        // the first note stays
            const float r = rnd();
            if (r < var * 0.25f) src[i] = -1;
            else if (r < var * 0.5f) {
                const int j = i + (rnd() < 0.5f ? -1 : 1);
                if (j > 0 && j < nSlots && src[j] < 0) { src[j] = src[i]; dev[j] = 0.0; src[i] = -1; if (j > i) ++i; }
            }
        }
        int64_t prevSrc = -1;
        const int step = std::max(1, div / 2);
        for (int i = 0; i < nSlots; ++i) {
            if (src[i] >= 0) { prevSrc = src[i]; continue; }
            if (prevSrc >= 0 && i % step == 0 && rnd() < var * 0.12f) { src[i] = prevSrc; fill[i] = true; }
        }
    }

    int idxs[32], kN = 0;
    for (int i = 0; i < nSlots && kN < cap; ++i) if (src[i] >= 0) idxs[kN++] = i;
    if (!kN) return 0;
    GenNote mel[kMaxAnswer];
    const int km = generate(kN, mel, kMaxAnswer);
    int pitched = 0;
    for (int j = 0; j < kN; ++j) if (onsets_.at(src[idxs[j]]).pitched) ++pitched;
    const bool drums = pitched * 10 < kN * 4;              // mostly sounds without pitch
    const uint16_t mask = answerScaleMask();
    const float meanV = playerMeanVel();
    const int base = km ? mel[0].pitch : foldToRange(60);
    const int64_t st = pulse_.nextBeat(t + (int64_t)(0.02 * sr_));

    int k = 0;
    for (int j = 0; j < kN; ++j) {
        const int i = idxs[j];
        const MemEvent& o = onsets_.at(src[i]);
        int pitch;
        if (drums)
            pitch = o.velocity >= meanV ? base : foldToRange(mask ? snapToMask(base + 7, mask, 1) : base + 7);
        else if (!fill[i] && o.pitched && rnd() < fid) {
            pitch = (int)std::lround(o.pitch);
            if (mask && rnd() < p_.scaleLock) pitch = snapToMask(pitch, mask, 1);
            pitch = foldToRange(pitch);
        } else
            pitch = km ? mel[j % km].pitch : base;
        int64_t on = pulse_.slotTime(st, i) + (int64_t)(dev[i] * (1.0 - g)) + (int64_t)(h * 0.012 * rndSigned() * sr_);
        on = std::max(on, t);
        double dur = fill[i] || o.dur <= 0.f ? 0.8 * sl / sr_ : (double)o.dur;
        if (j + 1 < kN) dur = std::min(dur, 0.95 * (double)(pulse_.slotTime(st, idxs[j + 1]) - pulse_.slotTime(st, i)) / sr_);
        const float accent = i % div == 0 ? 0.06f * g : 0.f;
        const float v = answerVel(fill[i] ? meanV * 0.9f : o.velocity, fill[i] ? meanV * 0.9f : o.velocity, meanV, accent);
        out[k].time = (float)((double)(on - t) / sr_);
        out[k].dur = (float)std::clamp(dur, 0.03, 4.0);
        out[k].pitch = std::clamp(pitch, 0, 127);
        out[k].velocity = std::clamp((int)std::lround(1.f + v * 126.f), 1, 127);
        ++k;
    }
    return k;
}

// Playing along: on each beat it plays the beat you played a bar ago (two beats at slow tempos),
// in unison with your rhythm or, with Contrast, in its gaps.
void Engine::playAlongBeat(int64_t beat, int64_t now) {

    const double P = pulse_.period(), sl = pulse_.slot();
    const int div = pulse_.division();
    const float g = p_.groove, fid = p_.fidelity;
    const int C = P > 0.8 * sr_ ? 2 : 4;
    const int64_t ss = beat - (int64_t)std::llround(C * P);
    int64_t srcSeq[8];
    bool has[8] = {};
    double dev[8] = {};
    int occ = 0;
    for (int64_t i = onsets_.count() - 1; i >= onsets_.first(); --i) {
        const MemEvent& o = onsets_.at(i);
        if ((double)o.time < (double)ss - sl * 0.5) break;
        if ((double)o.time >= (double)ss + P - sl * 0.5) continue;
        const int64_t idx = pulse_.slotIndex(ss, o.time);
        if (idx < 0 || idx >= div) continue;
        if (!has[idx]) ++occ;
        has[idx] = true; srcSeq[idx] = i;
        dev[idx] = (double)(o.time - pulse_.slotTime(ss, idx));
    }
    // still playing? (nothing at all in the last bar: it stops with you)
    if (onsets_.empty() || (double)(now - onsets_.last().time) > (C + 0.5) * P) { playAlongShown_ = false; return; }
    bool fillMode = rnd() < p_.contrast;
    bool play[8] = {};
    bool fill[8] = {};
    int anySrc = -1;
    for (int i = 0; i < div; ++i) if (has[i]) { anySrc = i; break; }
    if (anySrc < 0 && !fillMode) return;
    if (anySrc < 0) {
        // you rested on that beat (but played in that bar): it fills it
        bool barPlayed = false;
        for (int64_t i = onsets_.count() - 1; i >= onsets_.first() && !barPlayed; --i) {
            const int64_t ot = onsets_.at(i).time;
            if (ot < ss) break;
            barPlayed = (double)ot < (double)ss + C * P;
        }
        if (!barPlayed) return;
        play[0] = true; fill[0] = true;
    } else if (fillMode) {
        // in your gaps only (a beat you fill completely, it leaves to you)
        for (int i = 0; i < div; ++i) if (!has[i]) { play[i] = true; fill[i] = true; }
    } else {
        for (int i = 0; i < div; ++i) play[i] = has[i];
    }
    int idxs[8], kN = 0;
    for (int i = 0; i < div; ++i) if (play[i]) idxs[kN++] = i;
    if (!kN) return;
    GenNote mel[kMaxAnswer];
    const int km = generate(kN, mel, kMaxAnswer);
    const uint16_t mask = answerScaleMask();
    const float meanV = playerMeanVel();
    const MemEvent& lastO = onsets_.last();
    int freeSlots = 0;
    for (auto& s : pool_) if (!s.used) ++freeSlots;
    for (int j = 0; j < kN && freeSlots >= 2; ++j, freeSlots -= 2) {
        const int i = idxs[j];
        const MemEvent& o = has[i] ? onsets_.at(srcSeq[i]) : lastO;
        int pitch;
        if (!o.pitched) pitch = o.velocity >= meanV ? (km ? mel[0].pitch : foldToRange(60)) : (km ? mel[j % km].pitch : foldToRange(67));
        else if (!fill[i] && rnd() < fid) {
            pitch = (int)std::lround(o.pitch);
            if (mask && rnd() < p_.scaleLock) pitch = snapToMask(pitch, mask, 1);
            pitch = foldToRange(pitch);
        } else pitch = km ? mel[j % km].pitch : foldToRange((int)std::lround(o.pitch));
        int64_t on = pulse_.slotTime(beat, i) + (fill[i] ? 0 : (int64_t)(dev[i] * (1.0 - g)));
        on = std::max(on, now);
        double dur = fill[i] || o.dur <= 0.f ? 0.8 * sl : (double)o.dur * sr_;
        const int64_t nextT = j + 1 < kN ? pulse_.slotTime(beat, idxs[j + 1]) : beat + (int64_t)P;
        dur = std::clamp(std::min(dur, 0.95 * (double)(nextT - on)), 0.03 * sr_, 4.0 * sr_);
        const float v = answerVel(fill[i] ? meanV * 0.9f : o.velocity, fill[i] ? meanV * 0.9f : o.velocity, meanV,
                                  i == 0 ? 0.06f * g : 0.f);
        uint32_t id = nextId_++;
        if (id == 0) id = nextId_++;
        schedule(on, id, std::clamp(pitch, 0, 127), std::clamp((int)std::lround(1.f + v * 126.f), 1, 127), true);
        schedule(on + (int64_t)dur, id, std::clamp(pitch, 0, 127), 0, false);
        answerEnd_ = std::max(answerEnd_, on + (int64_t)dur);
        answering_ = true;
    }
    if (!playAlongShown_) {
        playAlongShown_ = true;
        TimelineEvent ev;
        ev.time = beat; ev.kind = TimelineEvent::Trigger; ev.reason = TimelineEvent::PlayAlong;
        ev.info = (float)pulse_.bpm();
        timeline_.push(ev);
    }
}

// the chord heard while your last note (or strum) sounded, kept with it
void Engine::noteChordOfLastEvent() {
    if (onsets_.empty()) return;
    MemEvent& last = onsets_.last();
    if (last.chordRoot >= 0) return;
    updateHarmony();
    if (harmony_.chordRoot >= 0 && harmony_.chordConfidence > 0.3f) {
        last.chordRoot = (int8_t)harmony_.chordRoot;
        last.chordMask = harmony_.chordMask;
    }
}

// ---------------------------------------------------------------- phrases
// How a musician answers: it takes a motif (from what you just played, or a similar idea it
// remembers), develops it (repeats, moves it along the scale, turns it upside down, stretches its
// rhythm), and ends the phrase somewhere stable, with a longer last note. Articulation (legato or
// detached), rubato and dynamics come from your own phrase, shaped over the whole phrase rather
// than jittered note by note.
namespace {
struct PNote { float pitch; float ioi; float dur; float vel; bool pitched; bool glide = false; };

// scale degrees: position of a pitch among the notes of `mask` (chromatic if mask is 0)
int toDeg(int p, uint16_t mask) {
    if (!mask) return p;
    int n = 0;
    for (int i = 0; i < 12; ++i) n += mask >> i & 1;
    const int oct = (int)std::floor(p / 12.0);
    int pc = p - oct * 12, idx = 0, best = 99, bestIdx = 0;
    for (int i = 0; i < 12; ++i)
        if (mask >> i & 1) {
            if (std::abs(i - pc) < best) { best = std::abs(i - pc); bestIdx = idx; }
            ++idx;
        }
    return oct * n + bestIdx;
}
int fromDeg(int d, uint16_t mask) {
    if (!mask) return d;
    int n = 0;
    int pcs[12];
    for (int i = 0; i < 12; ++i) if (mask >> i & 1) pcs[n++] = i;
    const int oct = (int)std::floor((double)d / n);
    return oct * 12 + pcs[d - oct * n];
}
float median(float* v, int n) {
    if (n <= 0) return 0.f;
    std::sort(v, v + n);
    return n % 2 ? v[n / 2] : 0.5f * (v[n / 2 - 1] + v[n / 2]);
}
} // namespace

int Engine::generatePhrase(int heard, GenNote* out, int cap) {
    constexpr int kMax = 32;
    if (onsets_.size() < 2) return generate(std::max(1, heard), out, cap);
    noteChordOfLastEvent();
    updateHarmony();
    {
        // you play chords (strummed: heard as sounds without a clear single pitch): answer chords
        const int n = (int)std::min<int64_t>(std::clamp(heard, 2, 32), onsets_.size());
        int withChord = 0, pitchedN = 0, chordN = 0;
        for (int i = 0; i < n; ++i) {
            const MemEvent& e = onsets_.at(onsets_.count() - n + i);
            withChord += e.chordRoot >= 0; pitchedN += e.pitched && !e.chord; chordN += e.chord;
        }
        // (chords heard note by note, or strums heard as one sound with a colour)
        if (chordN * 2 >= n || (polyHeard_ >= 2.2f && withChord * 2 >= n && pitchedN * 2 < n)) return generateChordPhrase(n, out, cap);
    }
    const uint16_t realMask = answerScaleMask();
    uint16_t mask = realMask;
    // only a few notes heard so far (D, E, F...): moving "one step" in such a scale would leap.
    // Steps are taken in the 7-note scale that holds those notes (the closest major mode).
    {
        int n = 0;
        for (int i = 0; i < 12; ++i) n += mask >> i & 1;
        if (mask && n < 5) {
            int bestR = 0, bestHit = -1;
            for (int r = 0; r < 12; ++r) {
                const uint16_t m7 = rotateMask(0xAB5, r);
                int hit = 0;
                for (int i = 0; i < 12; ++i) hit += (mask >> i & 1) && (m7 >> i & 1);
                if (hit > bestHit || (hit == bestHit && harmony_.keyRoot == r)) { bestHit = hit; bestR = r; }
            }
            mask = rotateMask(0xAB5, bestR);
        }
    }
    const float h = p_.humanize, dev = std::clamp(1.f - p_.fidelity + 0.3f * p_.randomness, 0.f, 1.f);

    // --- the call: what you played since its last answer
    const int callN = (int)std::min<int64_t>(std::clamp(heard, 2, kMax), onsets_.size());
    PNote call[kMax];
    for (int i = 0; i < callN; ++i) {
        const MemEvent& e = onsets_.at(onsets_.count() - callN + i);
        call[i] = {e.pitch, i ? std::min(e.ioi, 2.f) : 0.f, e.dur, e.velocity, e.pitched, i > 0 && e.glide};
    }
    // your articulation (sounding length / time to the next note), your pace, your last note
    float ratios[kMax], iois[kMax];
    int nr = 0, ni = 0;
    for (int i = 1; i < callN; ++i) {
        iois[ni++] = call[i].ioi;
        if (call[i - 1].dur > 0.f && call[i].ioi > 0.02f) ratios[nr++] = std::min(call[i - 1].dur / call[i].ioi, 1.2f);
    }
    const float artic = nr ? std::clamp(median(ratios, nr), 0.15f, 1.05f) : 0.85f;
    const float pace = ni ? std::clamp(median(iois, ni), 0.04f, 1.5f) : 0.25f;
    const float lastLen = call[callN - 1].dur > 0.f ? call[callN - 1].dur : pace * 2.f;
    int pitchedN = 0;
    for (int i = 0; i < callN; ++i) pitchedN += call[i].pitched;
    const bool tonal = pitchedN * 2 >= callN;

    // --- the motif: your phrase (or a part of it), or, now and then, a related idea from memory
    PNote motif[kMax];
    int mN = 0;
    if (callN > 1 && rnd() < dev * 0.4f && memory_.size() > callN + 8) {
        // an older moment that started the same way (same first interval)
        const int i1 = (int)std::lround(call[1].pitch - call[0].pitch);
        const int64_t end = memory_.count() - callN - 1;
        int64_t pick = -1;
        int matches = 0;
        for (int64_t s = memory_.first() + 1; s < end; ++s)
            if (memory_.at(s).interval == i1 && ++matches && rnd() * matches < 1.f) pick = s - 1;
        if (pick >= 0) {
            const int want = std::clamp(callN, 3, 8);
            for (int64_t s = pick; s < memory_.count() && mN < want; ++s) {
                const MemEvent& e = memory_.at(s);
                if (mN && e.ioi > 1.5f * pace + 0.4f) break;          // that idea ended there
                motif[mN] = {e.pitch, mN ? e.ioi : 0.f, e.dur, e.velocity, e.pitched, mN > 0 && e.glide};
                ++mN;
            }
            // keep it in your register: start where your phrase started
            const float shift = std::round((call[0].pitch - motif[0].pitch) / 12.f) * 12.f;
            for (int i = 0; i < mN; ++i) motif[i].pitch += shift;
        }
    }
    if (mN < 2) {
        mN = 0;
        int from = 0, len = callN;
        if (callN > 8) {                                       // a long phrase: its head or its tail
            len = 4 + (int)(rnd() * 3.f);
            from = rnd() < 0.5f ? 0 : callN - len;
        }
        for (int i = 0; i < len; ++i) motif[mN++] = call[from + i];
        motif[0].ioi = 0.f;
        motif[0].glide = false;
    }

    // --- develop it, segment after segment, up to the answer length
    const int target = std::clamp((int)std::lround(callN * p_.length), 2, std::min(cap, kMax));
    PNote ans[kMax];
    int aN = 0;
    auto degOf = [&](float p) { return toDeg((int)std::lround(p), mask); };
    auto pitchOf = [&](int d) { return (float)fromDeg(d, mask); };
    int step = rnd() < 0.5f ? 1 : -1;                          // direction of a sequence
    int prevOp = -1;
    bool firstSeg = true;
    PNote seg[kMax];
    int sN = 0;
    while (aN < target) {
        // which transformation: the more development, the further from your motif
        int op;
        const float r = rnd();
        if (firstSeg) op = r < (1.f - dev) * 0.7f ? 0 : r < 0.75f ? 1 : r < 0.75f + 0.25f * (0.4f + p_.contrast) ? 2 : 3;
        else op = r < 0.45f ? 1 : r < 0.7f ? 4 : r < 0.85f ? 2 : 3;
        if (op == prevOp && op != 1) op = 1;
        prevOp = op;
        const PNote* src = firstSeg ? motif : seg;
        int srcN = firstSeg ? mN : sN;
        if (op == 4) {                                          // a fragment: the end of the last idea
            const int fl = std::min(srcN, 2 + (int)(rnd() * 2.f));
            src = src + (srcN - fl);
            srcN = fl;
        }
        PNote nxt[kMax];
        int nN = 0;
        const int d0 = degOf(src[0].pitch);
        const int shift = op == 0 ? 0 : (op == 1 || op == 4) ? step * (1 + (rnd() < dev * 0.5f ? 1 : 0)) : 0;
        const float rhythm = op == 3 ? (rnd() < 0.5f ? 1.5f : 0.75f) : 1.f;
        for (int i = 0; i < srcN && nN < kMax; ++i) {
            PNote n = src[i];
            if (n.pitched || !tonal) {
                int d = degOf(n.pitch);
                if (op == 2) d = 2 * d0 - d;                        // upside down, around its first note
                d += shift;
                n.pitch = mask ? pitchOf(d) : (float)d;
            }
            n.ioi *= rhythm;
            // small variations of single notes
            if (i > 0 && i < srcN - 1 && n.pitched && rnd() < dev * 0.12f) n.pitch = pitchOf(degOf(n.pitch) + (rnd() < 0.5f ? 1 : -1));
            nxt[nN++] = n;
        }
        // a short breath between ideas, sometimes (a new idea starts with an attack)
        if (!firstSeg && aN > 0) nxt[0].ioi = pace * (rnd() < 0.4f + 0.3f * h ? 1.6f + rnd() : 1.f);
        if (nN > 0 && (!firstSeg || aN == 0)) nxt[0].glide = false;
        for (int i = 0; i < nN && aN < target; ++i) ans[aN++] = nxt[i];
        for (int i = 0; i < nN; ++i) seg[i] = nxt[i];
        sN = nN;
        firstSeg = false;
    }

#ifdef LPFD_PHRASE_DEBUG
    std::printf("call:"); for (int i = 0; i < callN; ++i) std::printf(" %.1f", call[i].pitch);
    std::printf(" | motif:"); for (int i = 0; i < mN; ++i) std::printf(" %.1f", motif[i].pitch);
    std::printf(" | mask %03x | dev:", (unsigned)mask); for (int i = 0; i < aN; ++i) std::printf(" %.0f", ans[i].pitch); std::printf("\n");
#endif
    // --- the ending: a stable note (a chord tone, else the key's tonic triad), held
    if (tonal && aN > 0) {
        uint16_t stable = harmony_.chordMask;
        if (!stable && harmony_.keyRoot >= 0)
            stable = (uint16_t)((1 << harmony_.keyRoot) | (1 << ((harmony_.keyRoot + 7) % 12)) |
                                (1 << ((harmony_.keyRoot + (harmony_.scale == Harmony::Major || harmony_.scale == Harmony::Lydian ||
                                                             harmony_.scale == Harmony::Mixolydian || harmony_.scale == Harmony::MajorPenta ? 4 : 3)) % 12)));
        // left open now and then (a question back), more with Contrast
        const bool open = rnd() < 0.15f + 0.3f * p_.contrast;
        if (stable && !open) {
            const int p = (int)std::lround(ans[aN - 1].pitch);
            const int prev = aN > 1 ? (int)std::lround(ans[aN - 2].pitch) : p;
            int best = p, bestD = 99;
            for (int d = -4; d <= 4; ++d) {
                const int q = p + d;
                if (!(stable >> (((q % 12) + 12) % 12) & 1)) continue;
                if (realMask && !(realMask >> (((q % 12) + 12) % 12) & 1)) continue;
                // prefer arriving by step, from above (a falling resolution)
                const int cost = std::abs(d) * 2 + (q > prev ? 1 : 0) + (q == prev ? 3 : 0);
                if (cost < bestD) { bestD = cost; best = q; }
            }
            ans[aN - 1].pitch = (float)best;
        }
    }
    // a leap is followed by a step back (melodies fill the gap they open)
    for (int i = 2; i < aN; ++i) {
        const float leap = ans[i - 1].pitch - ans[i - 2].pitch;
        const float next = ans[i].pitch - ans[i - 1].pitch;
        if (std::fabs(leap) > 5.f && next * leap > 0.f && ans[i].pitched && i < aN - 1)
            ans[i].pitch = pitchOf(degOf(ans[i - 1].pitch) + (leap > 0 ? -1 : 1));
    }

    // --- register: move the whole phrase (keep its shape), contrast may take it an octave away
    float mean = 0.f;
    for (int i = 0; i < aN; ++i) mean += ans[i].pitch;
    mean /= std::max(1, aN);
    const float center = 0.5f * (p_.rangeLow + p_.rangeHigh);
    float oct = 0.f;
    if (rnd() < p_.contrast * 0.8f) oct = mean < center ? 12.f : -12.f;
    while (mean + oct > p_.rangeHigh - 3) oct -= 12.f;
    while (mean + oct < p_.rangeLow + 3) oct += 12.f;

    // --- time, articulation, dynamics: shaped over the phrase
    int peak = 0;
    for (int i = 1; i < aN; ++i) if (ans[i].pitch > ans[peak].pitch) peak = i;
    const float meanV = playerMeanVel();
    float t = 0.f;
    int k = 0;
    for (int i = 0; i < aN && k < cap; ++i) {
        float ioi = i ? std::max(0.03f, ans[i].ioi) : 0.f;
        // rubato: pushes a little toward the peak, broadens at the end
        if (i > 0 && i <= peak) ioi *= 1.f - 0.06f * h;
        if (i == aN - 1) ioi *= 1.f + 0.25f * h;
        if (i == aN - 2) ioi *= 1.f + 0.1f * h;
        t += ioi;
        const float jitter = i ? h * 0.006f * (rndSigned() + rndSigned()) : 0.f;
        const float nextIoi = i + 1 < aN ? std::max(0.03f, ans[i + 1].ioi) : 0.f;
        float dur;
        if (i + 1 < aN) {
            dur = nextIoi * artic;
            if (artic > 0.85f) dur = nextIoi + 0.015f;              // legato: a slight overlap
        } else {
            dur = std::max(lastLen, pace * 2.f) * (1.f + 0.4f * h); // the last note rings
        }
        // dynamics: from your phrase, rising to the peak, easing off at the end
        float shape = 0.f;
        if (i <= peak && peak > 0) shape = 0.08f * h * (float)i / (float)peak;
        else if (i > peak) shape = 0.08f * h * (1.f - 2.f * (float)(i - peak) / (float)std::max(1, aN - 1 - peak));
        const float v = answerVel(ans[i].vel, ans[i].vel, meanV, shape);
        int pitch = (int)std::lround(ans[i].pitch + oct);
        if (pitch > p_.rangeHigh || pitch < p_.rangeLow) pitch = foldToRange(pitch);
        if (realMask && ans[i].pitched && rnd() < p_.scaleLock) {
            pitch = snapToMask(pitch, realMask, 1);
            if (pitch > p_.rangeHigh) pitch = snapToMask(pitch - 12, realMask, -1);
            if (pitch < p_.rangeLow) pitch = snapToMask(pitch + 12, realMask, 1);
        }
        out[k].time = std::max(0.f, t + jitter);
        out[k].dur = std::clamp(dur, 0.03f, 4.f);
        out[k].pitch = std::clamp(pitch, 0, 127);
        out[k].velocity = std::clamp((int)std::lround(1.f + v * 126.f), 1, 127);
        out[k].glide = i > 0 && ans[i].glide && ans[i].pitched;
        out[k].harmony = false;
        ++k;
    }

    // --- chords: a second voice, a held bass note, voicings when you play chords
    const float cA = p_.chords;
    if (cA > 0.f && tonal && k > 0) {
        const int melN = k;
        const bool chordy = polyHeard_ >= 2.2f;              // you play chords (strummed or struck)
        const bool strum = chordy && p_.source != 1;          // by ear: a guitar, strummed low to high
        const float phraseEnd = out[melN - 1].time + out[melN - 1].dur;
        int melMin = 127;
        for (int i = 0; i < melN; ++i) melMin = std::min(melMin, out[i].pitch);
        const int root = harmony_.chordRoot >= 0 ? harmony_.chordRoot : harmony_.keyRoot;
        // a held bass note under the whole phrase
        if (root >= 0 && cA >= 0.5f && k < cap) {
            int b = melMin - 7;
            while (((b % 12) + 12) % 12 != root) --b;
            while (b < std::max(p_.rangeLow, 28)) b += 12;
            if (b < melMin - 4) {
                out[k] = GenNote{};
                out[k].time = 0.f; out[k].dur = std::min(phraseEnd, 8.f);
                out[k].pitch = b; out[k].velocity = std::max(1, (int)(0.55f * meanV * 127.f));
                out[k].harmony = true;
                ++k;
            }
        }
        for (int i = 0; i < melN && k < cap - 3; ++i) {
            const bool strong = i == 0 || i == melN - 1 || i == peak || out[i].dur >= 0.35f;
            if (!strong || out[i].glide) continue;
            if (rnd() > (chordy ? 0.4f + 0.6f * cA : 0.9f * cA)) continue;
            const int m = out[i].pitch;
            // which notes: the chord you play, or, under a single voice, a third or sixth below
            uint16_t set;
            int voices;
            if (chordy && harmony_.chordMask) { set = harmony_.chordMask; voices = cA > 0.7f ? 3 : 2; }
            else {
                set = 0;
                const uint16_t sm = mask ? mask : (uint16_t)0xFFF;
                for (int d : {3, 4, 8, 9}) {                  // thirds and sixths below, in the scale
                    const int pc = ((m - d) % 12 + 12) % 12;
                    if (sm >> pc & 1) set |= (uint16_t)(1 << pc);
                }
                // on a chord tone, stay in the chord if that leaves something
                if (harmony_.chordMask && (harmony_.chordMask >> (m % 12) & 1) && (set & harmony_.chordMask)) set &= harmony_.chordMask;
                voices = cA > 0.6f ? 2 : 1;
            }
            set &= (uint16_t)~(1 << (m % 12));
            int picked = 0;
            int vp[3];
            for (int q = m - 2; q >= std::max(m - 12, p_.rangeLow) && picked < voices; --q)
                if (set >> ((q % 12 + 12) % 12) & 1) vp[picked++] = q;
            // broken: the voices follow the melody note, falling; else struck with it (or strummed into it)
            const float arpStep = p_.arpeggio * std::min(out[i].dur, 0.6f) / (float)(picked + 1);
            for (int v = 0; v < picked && k < cap; ++v) {
                const int idx = picked - 1 - v;                 // lowest first
                out[k] = GenNote{};
                if (arpStep > 0.02f) {
                    const float d = arpStep * (float)(picked - idx);  // just under the melody first
                    out[k].time = out[i].time + d;
                    out[k].dur = std::max(0.05f, out[i].dur - d + 0.1f);
                } else {
                    out[k].time = std::max(0.f, out[i].time - (strum ? 0.018f * (float)(picked - v) : 0.f));
                    out[k].dur = out[i].dur + (strum ? 0.018f * (float)(picked - v) : 0.f);
                }
                out[k].pitch = std::clamp(vp[idx], 0, 127);
                out[k].velocity = std::max(1, out[i].velocity * 3 / 4);
                out[k].harmony = true;
                ++k;
            }
        }
    }
    return k;
}

// You play chords: it answers with chords, in your rhythm, on your progression developed
// (repeated, started elsewhere, reversed, moved along the scale), ending on the home chord.
// Voicings move as little as possible from one chord to the next; strummed low to high.
int Engine::generateChordPhrase(int callN, GenNote* out, int cap) {
    struct Ev { float ioi, dur, vel; int root; uint16_t mask; };
    Ev call[32];
    int n = 0;
    for (int i = 0; i < callN && n < 32; ++i) {
        const MemEvent& e = onsets_.at(onsets_.count() - callN + i);
        call[n++] = {i ? std::min(e.ioi, 2.f) : 0.f, e.dur, e.velocity, e.chordRoot, e.chordMask};
    }
    // fill events heard without a chord with the previous one
    for (int i = 0; i < n; ++i)
        if (call[i].root < 0) { call[i].root = i ? call[i - 1].root : harmony_.chordRoot; call[i].mask = i ? call[i - 1].mask : harmony_.chordMask; }
    if (call[0].root < 0) return generate(n, out, cap);
    const uint16_t scale = answerScaleMask();
    const float dev = std::clamp(1.f - p_.fidelity + 0.3f * p_.randomness, 0.f, 1.f);
    const float h = p_.humanize;
    // the progression, developed
    Ev ans[32];
    for (int i = 0; i < n; ++i) ans[i] = call[i];
    const float r = rnd();
    if (r < dev * 0.35f && n > 2) {                       // starts from its second chord
        for (int i = 0; i < n; ++i) { ans[i].root = call[(i + 1) % n].root; ans[i].mask = call[(i + 1) % n].mask; }
    } else if (r < dev * 0.6f && n > 2) {                 // the chords in reverse order
        for (int i = 0; i < n; ++i) { ans[i].root = call[n - 1 - i].root; ans[i].mask = call[n - 1 - i].mask; }
    } else if (r < dev * 0.8f && scale) {                 // moved one step along the scale
        const int dir = rnd() < 0.5f ? 1 : -1;
        for (int i = 0; i < n; ++i) {
            int nr = ans[i].root;
            for (int d = 1; d <= 2; ++d) { const int q = ((ans[i].root + dir * d) % 12 + 12) % 12; if (scale >> q & 1) { nr = q; break; } }
            // keep the chord in the scale: its third and fifth from the scale
            uint16_t m = (uint16_t)(1 << nr);
            for (int iv : {3, 4}) if (scale >> ((nr + iv) % 12) & 1) { m |= (uint16_t)(1 << ((nr + iv) % 12)); break; }
            for (int iv : {7, 6, 8}) if (scale >> ((nr + iv) % 12) & 1) { m |= (uint16_t)(1 << ((nr + iv) % 12)); break; }
            ans[i].root = nr; ans[i].mask = m;
        }
    }
    // the ending: home (the key's tonic chord), unless left open
    if (harmony_.keyRoot >= 0 && rnd() > 0.15f + 0.3f * p_.contrast) {
        const int kr = harmony_.keyRoot;
        const bool minor = scale && !(scale >> ((kr + 4) % 12) & 1);
        ans[n - 1].root = kr;
        ans[n - 1].mask = (uint16_t)((1 << kr) | (1 << ((kr + (minor ? 3 : 4)) % 12)) | (1 << ((kr + 7) % 12)));
    }
    const int voices = p_.chords >= 0.7f ? 4 : 3;
    const bool bass = p_.chords >= 0.4f;
    const float pace = 0.5f;
    int prev[4] = {0, 0, 0, 0};
    bool havePrev = false;
    float t = 0.f;
    int k = 0;
    for (int i = 0; i < n && k + voices + 1 < cap; ++i) {
        if (i) t += std::max(0.05f, ans[i].ioi) * (i == n - 1 ? 1.f + 0.2f * h : 1.f);
        const float next = i + 1 < n ? std::max(0.05f, ans[i + 1].ioi) : 0.f;
        const float dur = i + 1 < n ? next + 0.02f : std::max(1.2f, 2.f * pace) * (1.f + 0.4f * h);
        // all chord tones from 52 to 76; pick `voices` adjacent ones closest to the previous voicing
        int cand[16], nc = 0;
        for (int q = 52; q <= 76 && nc < 16; ++q) if (ans[i].mask >> (q % 12) & 1) cand[nc++] = q;
        if (nc < voices) continue;
        int bestS = 0;
        long bestCost = -1;
        for (int st = 0; st + voices <= nc; ++st) {
            long cost = 0;
            if (havePrev) for (int v = 0; v < voices; ++v) cost += std::abs(cand[st + v] - prev[v]);
            else cost = std::abs(cand[st] + cand[st + voices - 1] - 2 * 62);   // first chord: around the middle
            bool hasRoot = false;
            for (int v = 0; v < voices; ++v) hasRoot |= cand[st + v] % 12 == ans[i].root;
            if (!hasRoot) cost += 12;                                         // the chord must be heard as itself
            if (bestCost < 0 || cost < bestCost) { bestCost = cost; bestS = st; }
        }
        for (int v = 0; v < voices; ++v) prev[v] = cand[bestS + v];
        havePrev = true;
        const float vel = answerVel(ans[i].vel, ans[i].vel, playerMeanVel(), 0.f);
        // strummed (16 ms between strings) .. broken over the chord's length, up then down in turn
        const int total = voices + (bass ? 1 : 0);
        const float span = i + 1 < n ? next : std::min(dur, 1.2f);
        const float spread = std::max(0.016f, p_.arpeggio * 0.9f * span / (float)total);
        const bool down = p_.arpeggio > 0.3f && (i % 2 == 1);
        int idx = 0;
        if (bass) {
            int b = 40;
            while (b % 12 != ans[i].root) ++b;
            out[k] = GenNote{};
            out[k].time = t; out[k].dur = dur; out[k].pitch = b;
            out[k].velocity = std::clamp((int)std::lround(1.f + vel * 0.85f * 126.f), 1, 127);
            out[k].harmony = true;
            ++k; ++idx;
        }
        for (int v = 0; v < voices; ++v, ++idx) {
            out[k] = GenNote{};
            const int slot = down ? (bass ? 1 : 0) + (voices - 1 - v) : idx;
            out[k].time = t + spread * (float)slot + h * 0.004f * rndSigned() * (1.f + 3.f * p_.arpeggio);
            out[k].dur = std::max(0.05f, dur - spread * (float)slot);
            out[k].pitch = prev[v];
            out[k].velocity = std::clamp((int)std::lround(1.f + vel * (v == voices - 1 ? 1.f : 0.85f) * 126.f), 1, 127);
            out[k].harmony = v != voices - 1;                 // the top voice is the melody
            ++k;
        }
    }
    return k;
}

void Engine::trigger(int64_t t, const Transport& tr, int64_t blockStart, int reason, float info) {
    const int heard = newEvents_;
    float len = newEvents_ * p_.length;
    len *= 1.f + 0.5f * p_.randomness * rndSigned();
    const int n = std::clamp((int)std::lround(len), 1, kMaxAnswer);
    newEvents_ = 0;
    if (!p_.respond) return;
    // a human does not answer after exactly the same delay every time
    if (!grooveActive() || reason == TimelineEvent::Reflex) t += (int64_t)(p_.humanize * rnd() * (0.05 + 0.25 * p_.patience) * sr_);
    GenNote notes[kMaxAnswer];
    // reflex answers stay immediate: only phrases are put on your pulse
    const bool groove = grooveActive() && reason != TimelineEvent::Reflex;
    const bool phrase = p_.phrases && !groove && reason != TimelineEvent::Reflex;
    const int k = groove ? generateGroove(t, heard, notes, kMaxAnswer)
                : phrase ? generatePhrase(heard, notes, kMaxAnswer)
                         : generate(n, notes, kMaxAnswer);
    int freeSlots = 0;
    for (auto& s : pool_) if (!s.used) ++freeSlots;
    // you are still holding your note: its last note may be held as long as yours
    const bool tie = p_.sustain > 0.f && playerHolding() && rnd() < p_.sustain;
    int lastMel = -1;
    for (int i = 0; i < k; ++i) if (!notes[i].harmony) lastMel = i;
    auto bendValue = [this](float semis) {
        return (int16_t)std::clamp(8192 + (int)std::lround(semis / (float)p_.bendRange * 8192.f), 0, 16383);
    };
    auto scheduleBend = [&](int64_t when, int16_t v) {
        for (auto& sl : pool_)
            if (!sl.used) {
                sl.used = true; sl.time = when; sl.id = 0; sl.pitch = 0; sl.vel = 0; sl.on = false;
                sl.tied = false; sl.bend = v; --freeSlots;
                return;
            }
    };
    if (!groove) quantize(notes, k, t, tr, blockStart);   // the song's grid, when it is not your own
    bool anyGlide = false;
    for (int i = 0; i < k && freeSlots >= 2;) {
        // a glide group: notes reached by sliding, within the synth's bend range, are one held note
        int j = i;
        if (!notes[i].harmony)
            while (j + 1 < k && notes[j + 1].glide && !notes[j + 1].harmony &&
                   std::abs(notes[j + 1].pitch - notes[i].pitch) <= p_.bendRange && freeSlots > 24)
                ++j;
        uint32_t id = nextId_++;
        if (id == 0) id = nextId_++;
        int64_t on = t + (int64_t)(notes[i].time * sr_);
        const int64_t endT = t + (int64_t)((notes[j].time + notes[j].dur) * sr_) + (on - t - (int64_t)(notes[i].time * sr_));
        int64_t off = std::max(on + 1, endT);
        if (!notes[i].harmony && (anyGlide || j > i)) scheduleBend(on - 1, 8192);   // start straight
        schedule(on, id, notes[i].pitch, notes[i].velocity, true);
        --freeSlots;
        for (int m = i + 1; m <= j; ++m) {
            // the slide: reaches the new pitch by the time the note would have started
            const float from = (float)(notes[m - 1].pitch - notes[i].pitch), to = (float)(notes[m].pitch - notes[i].pitch);
            const float g = std::clamp(0.5f * (notes[m].time - notes[m - 1].time), 0.025f, 0.09f);
            const int steps = std::max(2, (int)(g / 0.006f));
            const int64_t t1 = t + (int64_t)(notes[m].time * sr_);
            for (int q = 1; q <= steps; ++q) {
                const float u = (float)q / (float)steps;
                const float sm = u * u * (3.f - 2.f * u);              // eases in and out
                scheduleBend(t1 - (int64_t)(g * sr_) + (int64_t)(u * g * sr_), bendValue(from + (to - from) * sm));
            }
            anyGlide = true;
            glideUntil_ = std::max(glideUntil_, off + (int64_t)(0.3 * sr_));
        }
        if (tie && j == lastMel) {
            const int64_t cap = on + (int64_t)(8.0 * sr_);           // never hangs
            schedule(cap, id, notes[i].pitch, 0, false, true, on, off);
            off = cap;
        } else {
            schedule(off, id, notes[i].pitch, 0, false);
        }
        --freeSlots;
        answerEnd_ = std::max(answerEnd_, off);
        i = j + 1;
    }
    if (anyGlide) scheduleBend(answerEnd_ + (int64_t)(0.25 * sr_), 8192);   // straight again after the release
    if (k > 0) {
        answering_ = true;
        TimelineEvent ev;
        ev.time = t; ev.kind = TimelineEvent::Trigger; ev.reason = (uint8_t)reason; ev.info = info;
        timeline_.push(ev);
    }
}

void Engine::yieldAt(int64_t t) {
    for (auto& s : pool_) {
        if (!s.used) continue;
        if ((s.on || s.bend >= 0) && s.time >= t) s.used = false;
        else if (!s.on && s.time > t) { s.time = t; s.tied = false; }
    }
}

// you let go of your note (or played the next one): held answer notes let go too
void Engine::releaseTied(int64_t t) {
    const int64_t minLen = (int64_t)(0.03 * sr_);
    for (auto& s : pool_) {
        if (!s.used || s.on || !s.tied) continue;
        s.tied = false;
        s.time = s.onTime <= t ? std::max(t, s.onTime + minLen) : s.plannedOff;
    }
}

bool Engine::playerHolding() const {
    return (p_.source != 1 && analyzer_.isActive()) || (p_.source != 0 && heldCount_ > 0);
}

void Engine::timelinePush(int64_t t, uint8_t kind, int pitch, int vel) {
    TimelineEvent ev;
    ev.time = t;
    ev.kind = kind;
    ev.pitch = (uint8_t)std::clamp(pitch, 0, 127);
    ev.vel = (uint8_t)std::clamp(vel, 0, 127);
    timeline_.push(ev);
}

void Engine::onHeard(const HeardEvent& e, const Transport& tr, int64_t blockStart) {
    // its own synth reaching its input (it is placed after the synth, the mic hears the speakers):
    // an attack at the pitch (or an octave) of one of its notes that just started is its own
    if (!e.midi && e.type == HeardEvent::Start && e.pitched && !playingAlong()) {
        const int q = (int)std::lround(e.pitch);
        for (int d : {0, 12, -12}) {
            const int r = q + d;
            if (r < 0 || r > 127 || !soundId_[r]) continue;
            const int64_t since = e.time - lastEmitOn_[r];
            // (its sound comes back within the latency of the path: a few ms to ~80 ms; a note you
            // play again at that pitch comes later than that)
            if (since > -(int64_t)(0.005 * sr_) && since < (int64_t)(0.08 * sr_)) {
                ++selfHeard_; lastSelfHeard_ = e.time;
                selfStart_ = true;                       // its end is ignored too
                return;
            }
        }
    }
    if (!e.midi && e.type == HeardEvent::End && selfStart_) { selfStart_ = false; return; }
    if (!e.midi && e.type == HeardEvent::Start) selfStart_ = false;
    if (e.type == HeardEvent::Start && !e.legato) learnFeel(e.time, tr, blockStart);
    // MIDI notes go to the timeline one by one in onMidi (chords, legato)
    if (!e.midi && e.type == HeardEvent::End) {
        timelinePush(e.time, TimelineEvent::PlayerOff, (int)std::lround(e.pitch), 0);
        for (int i = 0; i < earChordN_; ++i) timelinePush(e.time, TimelineEvent::PlayerOff, earChord_[i], 0);
        earChordN_ = 0;
    }
    if (e.type == HeardEvent::Chord) { if (!e.midi && !selfStart_) onHeardChord(e); return; }
    if (e.type == HeardEvent::End) {
        releaseTied(e.time);
        auto close = [&](auto& ring) {
            if (!ring.empty() && ring.last().dur <= 0.f)
                ring.last().dur = std::max(0.01f, (float)((e.time - lastStartTime_) / sr_));
        };
        if (lastStartTime_ >= 0) {
            close(recent_);
            close(onsets_);
            if (!p_.freeze) close(memory_);
        }
        return;
    }

    releaseTied(e.time);
    lastAttack_ = e.time;
    noteChordOfLastEvent();
    MemEvent m;
    m.pitch = e.pitch;
    m.pitched = e.pitched;
    m.velocity = e.velocity;
    m.glide = e.legato && !e.midi;
    if (!e.midi) {
        const float v = e.velocity;
        lastAttackDb_ = v * 60.f - 60.f;                         // the analyser maps -60..0 dB to 0..1
        if (p_.velAuto) {
            // spread your own range of attacks (mic, gain, instrument) over 0.15..1
            if (velLo_ < 0.f) velLo_ = velHi_ = v;
            velHi_ = std::max(v, velHi_ - 0.005f);
            velLo_ = std::min(v, velLo_ + 0.005f);
            const float span = velHi_ - velLo_;
            m.velocity = span > 0.06f ? 0.15f + 0.85f * (v - velLo_) / span : 0.6f;
        } else {
            m.velocity = std::clamp((lastAttackDb_ - p_.velLowDb) / (p_.velHighDb - p_.velLowDb), 0.f, 1.f) * 0.97f + 0.03f;
        }
        timelinePush(e.time, TimelineEvent::PlayerOn, (int)std::lround(e.pitch), (int)std::lround(m.velocity * 127.f));
        earStartShown_ = (int)std::lround(e.pitch); earChordN_ = 0;
    }
    m.ioi = lastStartTime_ < 0 ? 0.25f
                               : std::min(4.f, (float)((e.time - lastStartTime_) / sr_));
    m.ioiClass = ioiClassOf(m.ioi);
    m.time = e.time;
    m.midi = e.midi;
    m.interval = recent_.empty()
                     ? 0
                     : (int8_t)std::clamp((int)std::lround(e.pitch - recent_.last().pitch), -24, 24);
    auto legato = [&](auto& ring) {
        if (!ring.empty() && ring.last().dur <= 0.f) ring.last().dur = std::max(0.01f, m.ioi);
    };
    legato(recent_);
    recent_.add(m);
    if (!p_.freeze) { legato(memory_); memory_.add(m); }
    legato(onsets_);
    onsets_.add(m);
    pulse_.addOnset(e.time, m.velocity);
    lastStartTime_ = e.time;
    ++newEvents_;

    // playing along on your pulse: no turns to take
    if (playingAlong()) { newEvents_ = 0; return; }

    if (answering_ && p_.interruption < 0.5f) yieldAt(e.commitTime);

    // Interruption: from the middle of the slider up, it cuts in every time its patience
    // allows; below, now and then (and it stops when you start again, see yieldAt).
    if (newEvents_ >= eventsNeeded() &&
        (p_.interruption >= 0.5f || rnd() < 2.f * p_.interruption)) {
        // with randomness, it sometimes lets a chance to answer go by (and says more next time)
        if (!(p_.randomness > 0.f && rnd() < p_.randomness * 0.2f))
            trigger(std::max(e.commitTime, blockStart), tr, blockStart,
                    eventsNeeded() <= 1 ? TimelineEvent::Reflex : TimelineEvent::Interjection, (float)newEvents_);
    }
}

// The notes of a chord you struck, heard ~0.1 s after its attack (the Start came first, with
// one pitch or none): they become one event, like keys struck together on a keyboard.
void Engine::onHeardChord(const HeardEvent& e) {
    if (onsets_.empty() || onsets_.last().time != e.time || e.numNotes < 2) return;
    int q[HeardEvent::kMaxNotes];
    const int n = std::min<int>(e.numNotes, HeardEvent::kMaxNotes);
    for (int i = 0; i < n; ++i) q[i] = std::clamp((int)std::lround(e.notes[i]), 0, 127);
    // its own chord coming back through the mic
    int own = 0;
    for (int i = 0; i < n; ++i) {
        const int64_t since = e.time - lastEmitOn_[q[i]];
        own += soundId_[q[i]] && since > -(int64_t)(0.005 * sr_) && since < (int64_t)(0.15 * sr_);
    }
    if (own * 2 >= n) return;
    // the timeline: the chord's notes, in place of the one shown at the attack
    const int vel = (int)std::lround(onsets_.last().velocity * 127.f);
    bool shownIn = false;
    for (int i = 0; i < n; ++i) shownIn |= q[i] == earStartShown_;
    if (earStartShown_ >= 0 && !shownIn) timelinePush(e.time, TimelineEvent::PlayerOff, earStartShown_, 255);   // 255: not a note after all
    earChordN_ = 0;
    for (int i = 0; i < n; ++i) {
        if (q[i] != earStartShown_) timelinePush(e.time, TimelineEvent::PlayerOn, q[i], vel);
        earChord_[earChordN_++] = (int8_t)q[i];
    }
    if (shownIn) {   // (the shown note closes with the others)
        for (int i = 0; i < earChordN_; ++i) if (earChord_[i] == earStartShown_) { earChord_[i] = earChord_[--earChordN_]; break; }
    }
    // which chord: the template that covers its notes best, the bass weighing a bit more
    float v[12] = {};
    for (int i = 0; i < n; ++i) v[q[i] % 12] += i == 0 ? 1.3f : 1.f;
    float tot = 0.f;
    for (float x : v) tot += x;
    int bestRoot = -1; uint16_t bestMask = 0; float best = -1e9f;
    for (int ch = 0; ch < Harmony::NumChords; ++ch)
        for (int root = 0; root < 12; ++root) {
            const uint16_t m = rotateMask(kChordMasks[ch], root);
            float in = 0.f;
            for (int i = 0; i < 12; ++i) if (m >> i & 1) in += v[i];
            in /= tot;
            const float score = in - (1.f - in) - 0.04f * popcount12(m) + 0.3f * v[root];
            if (score > best) { best = score; bestRoot = root; bestMask = m; }
        }
    // the event: its top note carries the melody, it is a chord, and its colour counts
    auto raise = [&](auto& ring) {
        if (ring.empty() || ring.last().time != e.time) return;
        MemEvent& last = ring.last();
        const float prevPitch = ring.size() >= 2 ? ring.at(ring.count() - 2).pitch : (float)q[n - 1];
        last.pitch = (float)q[n - 1];
        last.pitched = true;
        last.chord = true;
        last.interval = ring.size() >= 2 ? (int8_t)std::clamp((int)std::lround(last.pitch - prevPitch), -24, 24) : 0;
        last.chordRoot = (int8_t)bestRoot;
        last.chordMask = bestMask;
    };
    raise(recent_);
    raise(onsets_);
    if (!p_.freeze) raise(memory_);
    for (int i = 0; i < n; ++i) {
        const float w = 0.3f + onsets_.last().velocity;
        midiKeyHist_[q[i] % 12] += w;
        midiChordC_[q[i] % 12] += w;
    }
    polyHeard_ = 0.7f * polyHeard_ + 0.3f * (float)n;
    ++chordsHeard_;
    lastChordN_ = n; lastChordAt_ = e.time;
}

void Engine::addMidiInput(int offset, bool on, int ch, int pitch, int vel) {
    if (midiQn_ >= 1024 || pitch < 0 || pitch > 127) return;
    if (on && vel <= 0) on = false;
    midiQ_[midiQn_++] = {std::max(0, offset), on, (uint8_t)std::clamp(ch, 1, 16), (uint8_t)pitch,
                         (uint8_t)std::clamp(vel, 0, 127)};
}

void Engine::addMidiPitchBend(int, int ch, int value) {
    if (p_.midiInChannel != 0 && ch != p_.midiInChannel) return;
    midiBendSemis_ = (float)(std::clamp(value, 0, 16383) - 8192) / 8192.f * 2.f;  // keyboards: +-2
}

void Engine::onMidi(const MidiIn& m, const Transport& tr, int64_t blockStart) {
    if (p_.midiInChannel != 0 && m.ch != p_.midiInChannel) return;
    const int64_t t = blockStart + m.offset;
    const int p = m.pitch;
    if (!m.on) {
        if (echoHeld_[p]) { echoHeld_[p] = false; return; }
        if (!held_[p]) return;
        held_[p] = false;
        timelinePush(t, TimelineEvent::PlayerOff, p, 0);
        if (--heldCount_ <= 0) { heldCount_ = 0; midiLastActive_ = t; }
        if (p == lastMidiEventPitch_) {
            HeardEvent e;
            e.type = HeardEvent::End; e.time = t; e.commitTime = t; e.pitch = (float)p; e.pitched = true;
            e.midi = true;
            onHeard(e, tr, blockStart);
            lastMidiEventPitch_ = -1;
        }
        return;
    }
    // our own answer coming back (MIDI loop): ignore it
    // (an echo comes back within a block or two; a held answer note can last long, so a real
    // note at the same pitch later on is yours)
    // Also on another channel (a track or a send that changes it), or later (big buffers): a MIDI
    // loop gives back exactly the velocity it sent, which a player hardly ever matches.
    const int64_t since = t - lastEmitOn_[p];
    const bool sameVel = std::abs(m.vel - (int)lastEmitVel_[p]) <= 1;
    if ((m.ch == p_.channel && since < (int64_t)(0.1 * sr_)) || (sameVel && since >= 0 && since < (int64_t)(0.3 * sr_))) {
        echoHeld_[p] = true;
        ++selfHeard_; lastSelfHeard_ = t;
        return;
    }
    if (held_[p]) return;                       // repeated note-on without note-off
    held_[p] = true;
    timelinePush(t, TimelineEvent::PlayerOn, p, m.vel);
    heldVel_[p] = m.vel / 127.f;
    ++heldCount_;
    midiLastActive_ = t;
    const float w = 0.3f + m.vel / 127.f;
    midiKeyHist_[p % 12] += w;
    midiChordC_[p % 12] += w;

    // notes struck together (< 30 ms) are one event: the top note carries the melody
    if (t - lastMidiStart_ < (int64_t)(0.03 * sr_) && lastMidiEventPitch_ >= 0 && !recent_.empty()) {
        if (p > lastMidiEventPitch_) {
            auto raise = [&](auto& ring) {
                if (ring.empty() || ring.last().time != lastMidiStart_) return;
                MemEvent& last = ring.last();
                const float prevPitch = ring.size() >= 2 ? ring.at(ring.count() - 2).pitch : (float)p;
                last.pitch = (float)p;
                last.interval = ring.size() >= 2 ? (int8_t)std::clamp((int)std::lround(p - prevPitch), -24, 24) : 0;
                last.velocity = std::max(last.velocity, m.vel / 127.f);
            };
            raise(recent_);
            raise(onsets_);
            if (!p_.freeze) raise(memory_);
            ++lastStrike_;
            lastMidiEventPitch_ = p;
        }
        return;
    }
    lastMidiStart_ = t;
    lastMidiEventPitch_ = p;
    if (lastStrike_ > 0) polyHeard_ = 0.7f * polyHeard_ + 0.3f * (float)lastStrike_;
    lastStrike_ = 1;
    HeardEvent e;
    e.type = HeardEvent::Start;
    e.time = t; e.commitTime = t;
    e.pitch = (float)p; e.pitched = true;
    e.velocity = m.vel / 127.f;
    e.midi = true;
    onHeard(e, tr, blockStart);
}

void Engine::emit(int64_t blockStart, int n, MidiSink& out) {
    const int64_t end = blockStart + n;
    int k = 0;
    for (auto& s : pool_) {
        if (s.used && s.time < end) { emitBuf_[k++] = s; s.used = false; }
    }
    // sort by time, note-offs first at equal time
    for (int i = 1; i < k; ++i) {
        Slot x = emitBuf_[i];
        int j = i - 1;
        while (j >= 0 && (emitBuf_[j].time > x.time ||
                          (emitBuf_[j].time == x.time && emitBuf_[j].on && !x.on))) {
            emitBuf_[j + 1] = emitBuf_[j];
            --j;
        }
        emitBuf_[j + 1] = x;
    }
    const int ch = p_.channel;
    for (int i = 0; i < k; ++i) {
        const Slot& s = emitBuf_[i];
        const int off = (int)std::clamp<int64_t>(s.time - blockStart, 0, n - 1);
        if (s.bend >= 0) {
            if (s.bend != lastBendOut_) { out.pitchBend(off, ch, s.bend); lastBendOut_ = s.bend; }
            continue;
        }
        if (s.on) {
            if (soundId_[s.pitch] != 0) out.noteOff(off, ch, s.pitch);
            out.noteOn(off, ch, s.pitch, s.vel);
            soundId_[s.pitch] = s.id;
            lastEmitOn_[s.pitch] = blockStart + off;
            lastEmitVel_[s.pitch] = s.vel;
            ++notesSent_;
            TimelineEvent ev;
            ev.time = blockStart + off; ev.kind = TimelineEvent::AnswerOn; ev.pitch = s.pitch; ev.vel = s.vel;
            timeline_.push(ev);
        } else if (soundId_[s.pitch] == s.id) {
            out.noteOff(off, ch, s.pitch);
            soundId_[s.pitch] = 0;
            TimelineEvent ev;
            ev.time = blockStart + off; ev.kind = TimelineEvent::AnswerOff; ev.pitch = s.pitch;
            timeline_.push(ev);
        }
    }
    bool any = false;
    for (auto& s : pool_) if (s.used) { any = true; break; }
    if (!any) for (uint32_t id : soundId_) if (id) { any = true; break; }
    answering_ = any;
}

void Engine::updateBend(int n, MidiSink& out) {
    if (now_ + n < glideUntil_) return;                   // its own glides are playing
    float target = 0.f, d = 0.f;
    if (p_.source != 1 && analyzer_.noteDeviation(d)) target = std::fabs(d) < 0.08f ? 0.f : d;
    if (p_.source != 0 && heldCount_ > 0 && std::fabs(midiBendSemis_) > 0.01f) target = midiBendSemis_;
    const float a = 1.f - std::exp(-(float)n / (float)(0.012 * sr_));
    bendSmooth_ += (target - bendSmooth_) * a;
    bool sounding = false;
    for (uint32_t id : soundId_) if (id) { sounding = true; break; }
    int v = 8192;
    if (p_.bend > 0.f && sounding)
        v = std::clamp(8192 + (int)std::lround(bendSmooth_ * p_.bend / (float)p_.bendRange * 8192.f), 0, 16383);
    if (std::abs(v - lastBendOut_) >= 16 || (v == 8192 && lastBendOut_ != 8192)) {
        out.pitchBend(std::max(0, n - 1), p_.channel, v);
        lastBendOut_ = v;
    }
}

void Engine::allNotesOff(int sampleOffset, MidiSink& out) {
    for (int p = 0; p < 128; ++p)
        if (soundId_[p]) { out.noteOff(sampleOffset, lastChannel_, p); soundId_[p] = 0; }
    if (lastBendOut_ != 8192) { out.pitchBend(sampleOffset, lastChannel_, 8192); lastBendOut_ = 8192; }
    for (auto& s : pool_) s.used = false;
    answering_ = false;
}

void Engine::process(const float* in, int n, const Transport& tr, MidiSink& out) {
    if (n <= 0) return;
    if (p_.channel != lastChannel_) {
        allNotesOff(0, out);
        lastChannel_ = p_.channel;
    }
    if (clearRequested_) {
        clearRequested_ = false;
        memory_.clear(); recent_.clear();
        lastStartTime_ = -1; newEvents_ = 0;
        std::fill(midiKeyHist_, midiKeyHist_ + 12, 0.f);
        std::fill(midiChordC_, midiChordC_ + 12, 0.f);
        lastMidiEventPitch_ = -1;
    }
    AnalyzerSettings as;
    as.sensitivity = p_.sensitivity;
    as.gateDb = p_.gateDb;
    as.bright = p_.bright;
    as.lowHz = p_.lowCutHz;
    as.highHz = p_.highCutHz;
    analyzer_.setSettings(as);

    const int64_t blockStart = now_;
    const bool useAudio = p_.source != 1, useMidi = p_.source != 0;
    if (testNoteRequested_) {
        testNoteRequested_ = false;
        uint32_t id = nextId_++;
        if (id == 0) id = nextId_++;
        schedule(blockStart, id, 60, 100, true);
        schedule(blockStart + (int64_t)(0.5 * sr_), id, 60, 0, false);
    }
    analyzer_.process(in, n, blockStart);

    // MIDI in time order (stable), then merged with what the ears heard
    for (int i = 1; i < midiQn_; ++i) {
        MidiIn x = midiQ_[i];
        int j = i - 1;
        while (j >= 0 && midiQ_[j].offset > x.offset) { midiQ_[j + 1] = midiQ_[j]; --j; }
        midiQ_[j + 1] = x;
    }
    {
        const int na = useAudio ? analyzer_.numEvents() : 0;
        const int nm = useMidi ? midiQn_ : 0;
        int ia = 0, im = 0;
        while (ia < na || im < nm) {
            const bool takeMidi = im < nm && (ia >= na || blockStart + std::min(midiQ_[im].offset, n - 1) <=
                                                              analyzer_.event(ia).commitTime);
            if (takeMidi) {
                MidiIn m = midiQ_[im++];
                m.offset = std::min(m.offset, n - 1);
                onMidi(m, tr, blockStart);
            } else {
                onHeard(analyzer_.event(ia++), tr, blockStart);
            }
        }
    }
    midiQn_ = 0;
    analyzer_.clearEvents();
    if (heldCount_ > 0) midiLastActive_ = blockStart + n;

    const bool active = (useAudio && analyzer_.isActive()) || (useMidi && heldCount_ > 0);
    if (newEvents_ > 0 && !active) {
        int64_t last = -1000000;
        if (useAudio) last = std::max(last, analyzer_.lastActiveTime());
        if (useMidi) last = std::max(last, midiLastActive_);
        const int64_t tSil = last + (int64_t)(silenceWaitSeconds() * sr_);
        if (tSil < blockStart + n)
            trigger(std::max(tSil, blockStart), tr, blockStart, TimelineEvent::Silence, (float)silenceWaitSeconds());
        else {
            waitRemaining_ = (float)((tSil - (blockStart + n)) / sr_);
            waitProgress_ = std::clamp(1.f - waitRemaining_ / (float)silenceWaitSeconds(), 0.f, 1.f);
        }
    }
    // a note left ringing (or held) at the end of a phrase: if it may cut in, it does not
    // wait for the note to die away
    if (newEvents_ > 0 && active && p_.interruption > 0.f && lastAttack_ > -1000000) {
        const double wait = silenceWaitSeconds() + 0.25;
        const int64_t tHeld = lastAttack_ + (int64_t)(wait * sr_);
        if (tHeld < blockStart + n)
            trigger(std::max(tHeld, blockStart), tr, blockStart, TimelineEvent::Held, (float)wait);
    }
    // how many notes you play together (audio: from the chroma, while you play)
    if (p_.source != 1 && analyzer_.isActive())
        polyHeard_ += (analyzer_.polyphony() - polyHeard_) * std::min(1.f, (float)n / (float)(0.6 * sr_));
    // rhythm: your pulse, and playing along on it
    pulse_.update(blockStart + n);
    if (p_.respond && playingAlong()) {
        const int64_t end = blockStart + n;
        const int64_t nb = pulse_.nextBeat(end);
        if ((double)(nb - end) < 0.12 * sr_ && (double)std::llabs(nb - lastPlayAlongBeat_) > 0.5 * pulse_.period()) {
            lastPlayAlongBeat_ = nb;
            playAlongBeat(nb, end);
        }
    } else {
        playAlongShown_ = false;
    }
    {
        const float kk = std::exp(-(float)n / (float)(20.0 * sr_));
        const float kc = std::exp(-(float)n / (float)(1.0 * sr_));
        for (int i = 0; i < 12; ++i) { midiKeyHist_[i] *= kk; midiChordC_[i] *= kc; }
    }

    emit(blockStart, n, out);
    updateBend(n, out);
    now_ += n;
    if (answering_) phase_ = Phase::Answering;
    else if (active) phase_ = Phase::Listening;
    else if (newEvents_ > 0) phase_ = Phase::Waiting;
    else phase_ = Phase::Silence;
    if (phase_ != Phase::Waiting) { waitProgress_ = 0.f; waitRemaining_ = 0.f; }
    harmonyCountdown_ -= n;
    if (harmonyCountdown_ <= 0) {          // ~20 times a second, for the display
        harmonyCountdown_ = (int)(sr_ * 0.05);
        updateHarmony();
    }
}

} // namespace lpfd
