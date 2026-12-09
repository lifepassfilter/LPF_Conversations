// Conversations — listens to audio, remembers, answers in MIDI.
// prepare() allocates; process() is real-time safe.
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include "analyzer.h"
#include "memory.h"
#include "pulse.h"

namespace lpfd {

struct Params {
    float patience = 0.5f;      // 0 = reflex (answers every note) .. 1 = waits for long silences
    float interruption = 0.3f;  // 0 = never talks over you / yields .. 1 = talks over you
    float length = 1.0f;        // answer length relative to what it just heard (0.25..2)
    float memory = 0.5f;        // 0 = only the last few notes .. 1 = everything heard
    float fidelity = 0.6f;      // 0 = free recombination .. 1 = quotes long fragments
    float contrast = 0.2f;      // 0 = imitates .. 1 = opposes (register, rhythm, contour, dynamics)
    float scaleLock = 0.7f;     // probability to snap to the pitch classes you played
    int rangeLow = 36, rangeHigh = 96;
    float sensitivity = 0.5f;   // onset sensitivity
    float gateDb = -55.f;
    int grid = 0;               // 0 off, 1 = 1/4, 2 = 1/8, 3 = 1/16, 4 = auto (the subdivision that fits each beat; needs host transport)
    int channel = 1;            // 1..16
    bool freeze = false;        // stop learning (still listens and answers)
    bool respond = true;        // false = listen only
    bool bright = false;        // listening mode for birds / voices (high, fast, gliding)
    float randomness = 0.f;     // 0 = only what it learnt .. 1 = many invented notes (in scale / chord)
    float humanize = 0.f;       // 0 = machine .. 1 = loose timing, reaction delay, phrasing
    int source = 0;             // what it listens to: 0 = audio, 1 = MIDI, 2 = both
    int midiInChannel = 0;      // 0 = any channel, else 1..16
    float lowCutHz = 0.f;       // pitches it listens for (0 = automatic for the listening mode)
    float highCutHz = 0.f;
    // expression
    // velocity of its notes: 0 follows you (your last notes, note by note), 1 imitates the phrase it
    // quotes, 2 opposite of you, 3 fixed
    int velMode = 0;
    float velAmount = 1.f;      // 0 = flat at your level .. 1 = like you .. 2 = exaggerated
    int velFixed = 100;
    bool velAuto = true;        // audio: learn the range of your attacks; else velLowDb..velHighDb
    float velLowDb = -40.f, velHighDb = -6.f;
    // scale it answers in: 0 auto (detected), 1 free (chromatic), 2 fixed (root + type), 3 custom
    int scaleMode = 0;
    int scaleRoot = 0;          // 0 = C
    int scaleType = 0;          // index into Harmony scale names
    int scaleCustom = 0xAB5;    // 12-bit mask, bit 0 = C (default: C major)
    // rhythm: 0 = free .. 1 = locked on the pulse and patterns of your playing
    float groove = 0.6f;
    float sustain = 0.5f;       // chance that an answer note is held as long as you hold yours
    float bend = 0.f;           // 0 = ignores your bends/vibrato .. 1 = follows them (pitch bend)
    int bendRange = 2;          // synth's pitch bend range, semitones
    // how it builds its answers: true = phrases (a motif of yours, developed, with your articulation,
    // your rubato and an ending), false = note-by-note recombination of its memory (before v0.8)
    bool phrases = true;
    // 0 = one voice .. 1 = chords: a second voice, a held bass note, voicings when you play chords
    float chords = 0.f;
    // how its chords are played: 0 = struck or strummed together .. 1 = broken (arpeggio) over the chord
    float arpeggio = 0.f;
};

// What the engine thinks you are playing in.
struct Harmony {
    enum Scale { Major, Minor, Dorian, Mixolydian, Phrygian, Lydian, HarmonicMinor,
                 MajorPenta, MinorPenta, Blues, WholeTone, NumScales };
    enum Chord { Maj, Min, Dom7, Maj7, Min7, Dim, Sus4, Power, NumChords };
    int keyRoot = -1;           // pitch class 0..11, -1 = unknown
    int scale = Major;
    uint16_t scaleMask = 0;     // bit per pitch class
    float keyConfidence = 0.f;  // 0..1
    int chordRoot = -1;
    int chord = Maj;
    uint16_t chordMask = 0;
    float chordConfidence = 0.f;
    static const char* scaleName(int s);
    static const char* chordSuffix(int c);
    static const char* pcName(int pc);     // C, C#, D, ... (same as pcLetter)
    static const char* pcLetter(int pc);   // C, D, ... (chord symbols)
};

struct Transport {
    bool valid = false;
    bool playing = false;
    double bpm = 120.0;
    double ppqAtBlockStart = 0.0;
};

class MidiSink {
public:
    virtual ~MidiSink() = default;
    virtual void noteOn(int sampleOffset, int channel, int pitch, int velocity) = 0;
    virtual void noteOff(int sampleOffset, int channel, int pitch) = 0;
    virtual void pitchBend(int /*sampleOffset*/, int /*channel*/, int /*value 0..16383, 8192 = centre*/) {}
};

// What happened, for the conversation display. Written by the audio thread, read by the UI
// (each entry is two atomics; a reader detects entries overwritten while it was reading).
struct TimelineEvent {
    enum Kind : uint8_t { PlayerOn, PlayerOff, AnswerOn, AnswerOff, Trigger };
    enum Reason : uint8_t { Silence, Interjection, Reflex, Held, PlayAlong };
    int64_t time = 0;   // samples
    uint8_t kind = 0, pitch = 0, reason = 0, vel = 0;
    float info = 0.f;   // Trigger: seconds waited (Silence, Held) or notes heard (Interjection/Reflex)
};

class Timeline {
public:
    static constexpr int kSize = 2048;
    Timeline() = default;
    Timeline(const Timeline&) {}                                 // a copy starts empty
    Timeline& operator=(const Timeline&) { clear(); return *this; }
    void clear() { written_.store(0, std::memory_order_relaxed); }
    void push(const TimelineEvent& e) {
        const uint64_t n = written_.load(std::memory_order_relaxed);
        Slot& s = slots_[n % kSize];
        uint32_t infoBits;
        std::memcpy(&infoBits, &e.info, 4);
        s.a.store((uint64_t)e.time, std::memory_order_relaxed);
        s.b.store((uint64_t)e.kind | (uint64_t)e.pitch << 8 | (uint64_t)e.reason << 16 | (uint64_t)e.vel << 24 |
                      (uint64_t)infoBits << 32,
                  std::memory_order_relaxed);
        written_.store(n + 1, std::memory_order_release);
    }
    // Copies up to `max` of the most recent events, oldest first. Returns how many.
    int read(TimelineEvent* out, int max) const {
        const uint64_t end = written_.load(std::memory_order_acquire);
        const uint64_t count = std::min<uint64_t>({end, (uint64_t)max, (uint64_t)kSize - 64});
        const uint64_t begin = end - count;
        for (uint64_t i = begin; i < end; ++i) {
            const Slot& s = slots_[i % kSize];
            TimelineEvent& e = out[i - begin];
            e.time = (int64_t)s.a.load(std::memory_order_relaxed);
            const uint64_t b = s.b.load(std::memory_order_relaxed);
            e.kind = (uint8_t)b; e.pitch = (uint8_t)(b >> 8); e.reason = (uint8_t)(b >> 16); e.vel = (uint8_t)(b >> 24);
            const uint32_t infoBits = (uint32_t)(b >> 32);
            std::memcpy(&e.info, &infoBits, 4);
        }
        // anything the writer may have lapped meanwhile is dropped
        const uint64_t after = written_.load(std::memory_order_acquire);
        const uint64_t safeFrom = after > (uint64_t)kSize - 64 ? after - ((uint64_t)kSize - 64) : 0;
        if (safeFrom > begin) {
            const uint64_t drop = std::min<uint64_t>(safeFrom - begin, count);
            for (uint64_t i = drop; i < count; ++i) out[i - drop] = out[i];
            return (int)(count - drop);
        }
        return (int)count;
    }

private:
    struct Slot { std::atomic<uint64_t> a{0}, b{0}; };
    Slot slots_[kSize];
    std::atomic<uint64_t> written_{0};
};

struct GenNote {
    float time = 0.f;  // seconds from answer start
    float dur = 0.2f;
    int pitch = 60;
    int velocity = 90;
    bool glide = false;    // slides into this note from the previous one (pitch bend)
    bool harmony = false;  // an added voice (chord note, held bass), not the melody
};

class Engine {
public:
    static constexpr int kMemCapacity = 4096;
    static constexpr int kMaxAnswer = 64;
    static constexpr int kPool = 512;

    void prepare(double sampleRate);
    void reset();
    void setParams(const Params& p);
    void requestClearMemory() { clearRequested_ = true; }
    void setSeed(uint32_t s) { rng_ = s ? s : 1u; }

    // Incoming MIDI for the next process() call (offset within that block). Real-time safe.
    void addMidiInput(int sampleOffset, bool noteOn, int channel, int pitch, int velocity);
    void addMidiPitchBend(int sampleOffset, int channel, int value);   // 0..16383
    void process(const float* monoIn, int n, const Transport& tr, MidiSink& out);
    void allNotesOff(int sampleOffset, MidiSink& out);

    // For UI / tests
    enum class Phase { Silence, Listening, Waiting, Answering };
    Phase phase() const { return phase_; }
    float waitProgress() const { return waitProgress_; }      // 0..1 while Waiting
    float waitRemainingSeconds() const { return waitRemaining_; }
    int heardInPhrase() const { return newEvents_; }
    uint64_t notesSent() const { return notesSent_; }
    const Timeline& timeline() const { return timeline_; }
    void requestTestNote() { testNoteRequested_ = true; }
    int outputChannel() const { return p_.channel; }

    int memorySize() const { return memory_.size(); }
    int64_t now() const { return now_; }
    bool hearing() const { return (p_.source != 1 && analyzer_.isActive()) || (p_.source != 0 && heldCount_ > 0); }
    bool answering() const { return answering_; }
    int eventsNeeded() const;
    double silenceWaitSeconds() const;
    const Analyzer& analyzer() const { return analyzer_; }
    const Harmony& harmony() const { return harmony_; }
    void updateHarmony();
    // the scale it plays in (depends on Scale mode); 0 = free
    uint16_t answerScaleMask() const;
    const PulseTracker& pulse() const { return pulse_; }
    bool grooveActive() const { return p_.groove >= 0.1f && pulse_.valid(); }
    // the far left of "When does it answer?": it plays along with you on your pulse
    static constexpr float kPlayAlongZone = 0.03f;
    bool playingAlong() const { return grooveActive() && p_.patience < kPlayAlongZone; }
    float lastAttackDb() const { return lastAttackDb_; }   // audio: level of your last attack
    // its own notes heard coming back (MIDI loop, or its synth reaching the mic): count, last time
    uint32_t selfHeardCount() const { return selfHeard_; }
    uint32_t chordsHeard() const { return chordsHeard_; }   // chords heard by ear, note by note
    int lastChordSize() const { return lastChordN_; }        // how many notes in the last one
    double secondsSinceChord() const { return lastChordAt_ < 0 ? 1e9 : (double)(now_ - lastChordAt_) / sr_; }
    double secondsSinceSelfHeard() const { return (double)(now_ - lastSelfHeard_) / sr_; }

    // Exposed for tests: generate an answer from the current memory.
    int generate(int n, GenNote* out, int capacity);

private:
    struct Slot {
        int64_t time = 0;
        uint32_t id = 0;
        uint8_t pitch = 0, vel = 0;
        bool on = false, used = false;
        bool tied = false;          // note-off waiting for you to let go of your note
        int16_t bend = -1;          // >= 0: a pitch bend message (value), not a note
        int64_t onTime = 0, plannedOff = 0;
    };

    struct MidiIn { int offset; bool on; uint8_t ch, pitch, vel; };
    void onHeard(const HeardEvent& e, const Transport& tr, int64_t blockStart);
    void onMidi(const MidiIn& m, const Transport& tr, int64_t blockStart);
    void trigger(int64_t t, const Transport& tr, int64_t blockStart, int reason = 0, float info = 0.f);
    void yieldAt(int64_t t);
    void releaseTied(int64_t t);
    bool playerHolding() const;
    void updateBend(int n, MidiSink& out);
    int64_t snapToGrid(int64_t t, const Transport& tr, int64_t blockStart) const;
    // Puts an answer on the song's grid, beat by beat (Auto: the subdivision that fits each beat
    // best, simple ones first, triplets if you play them), with your swing, then, with Humanize,
    // the way you sit on the beat: a little behind on off-beats, ahead or behind like you.
    // notes[].time (seconds from t) are moved in place.
    void quantize(GenNote* notes, int k, int64_t t, const Transport& tr, int64_t blockStart);
    // how you play against the song's grid, learnt from your attacks while the transport runs
    void learnFeel(int64_t time, const Transport& tr, int64_t blockStart);
    float feelOffset_ = 0.f;     // beats you sit ahead (<0) or behind (>0) the grid, on average
    float feelSwing_ = 0.f;      // how late your off-beat eighths are (beats, 0 = straight)
    float feelTriplets_ = 0.f;   // 0..1: how much your attacks sit on triplets rather than on sixteenths
    int feelCount_ = 0;
public:
    float learntSwing() const { return feelSwing_; }
    float learntOffset() const { return feelOffset_; }
    float learntTriplets() const { return feelTriplets_; }
private:
    void schedule(int64_t t, uint32_t id, int pitch, int vel, bool on, bool tied = false, int64_t onTime = 0, int64_t plannedOff = 0);
    void emit(int64_t blockStart, int n, MidiSink& out);
    float rnd();
    int foldToRange(int p) const;
    static int snapToMask(int p, uint16_t mask, int dir);
    int randomTone(int prev, bool chordTone);
    float answerVel(float imitated, float followed, float mean, float accent);
    float playerMeanVel() const;
    int generateGroove(int64_t t, int heard, GenNote* out, int cap);
    int generatePhrase(int heard, GenNote* out, int cap);
    int generateChordPhrase(int callN, GenNote* out, int cap);
    void noteChordOfLastEvent();
    void playAlongBeat(int64_t beat, int64_t now);
    void timelinePush(int64_t t, uint8_t kind, int pitch, int vel);
    float rndSigned() { return rnd() * 2.f - 1.f; }

    double sr_ = 44100.0;
    Params p_;
    Analyzer analyzer_;
    EventRing<kMemCapacity> memory_;
    EventRing<8> recent_;
    int64_t lastStartTime_ = -1;
    int64_t now_ = 0;
    int newEvents_ = 0;
    bool clearRequested_ = false;
    bool answering_ = false;
    int64_t answerEnd_ = 0;
    uint32_t rng_ = 0x9E3779B9u;
    uint32_t nextId_ = 1;
    int lastChannel_ = 1;
    Harmony harmony_;
    int harmonyCountdown_ = 0;
    Timeline timeline_;
    Phase phase_ = Phase::Silence;
    float waitProgress_ = 0.f, waitRemaining_ = 0.f;
    uint64_t notesSent_ = 0;
    bool testNoteRequested_ = false;
    int64_t lastAttack_ = -1000000;
    // dynamics: the range of your attacks (audio), to spread answers over the whole velocity range
    float velLo_ = -1.f, velHi_ = -1.f;
    // bends
    float midiBendSemis_ = 0.f;
    float bendSmooth_ = 0.f;
    int lastBendOut_ = 8192;
    int64_t glideUntil_ = -1;      // its own glides own the pitch bend until then
    float polyHeard_ = 1.f;        // how many notes you play together (smoothed)
    // the notes of your last chord heard by ear (for the timeline), and the note first shown for it
    int8_t earChord_[6] = {};
    int earChordN_ = 0, earStartShown_ = -1;
    uint32_t chordsHeard_ = 0;
    int lastChordN_ = 0;
    int64_t lastChordAt_ = -1;
    void onHeardChord(const HeardEvent& e);
    int lastStrike_ = 0;           // MIDI: notes struck together in your last attack
    float lastAttackDb_ = -120.f;
    // rhythm
    PulseTracker pulse_;
    EventRing<256> onsets_;        // everything you played lately (kept even when memory is frozen)
    int64_t lastPlayAlongBeat_ = -1000000000;
    bool playAlongShown_ = false;

    // MIDI input
    MidiIn midiQ_[1024];
    int midiQn_ = 0;
    bool held_[128] = {};
    float heldVel_[128] = {};
    int heldCount_ = 0;
    bool echoHeld_[128] = {};
    int64_t lastEmitOn_[128] = {};
    uint8_t lastEmitVel_[128] = {};
    uint32_t selfHeard_ = 0;
    bool selfStart_ = false;           // its own notes that came back to its input
    int64_t lastSelfHeard_ = -1000000000;
    int64_t midiLastActive_ = -1000000;
    int64_t lastMidiStart_ = -1000000;
    int lastMidiEventPitch_ = -1;
    float midiKeyHist_[12] = {}, midiChordC_[12] = {};

    Slot pool_[kPool];
    uint32_t soundId_[128] = {};
    Slot emitBuf_[kPool];
};

} // namespace lpfd
