#pragma once

#include "ChordSplit.h"
#include "Pattern.h"
#include "Theory.h"
#include "../core/UiBridge.h"
#include "../dsp/Transport.h"
#include "../params/Patch.h"

namespace vf
{

// Turns the incoming MIDI into what the synth plays (audio thread, no allocation):
//   scale lock -> one-finger chords -> multi-lane sequencer -> synth events + MIDI-out events.
// Every input note remembers exactly which notes it produced, so note-offs always release what was
// triggered even if key, scale or chord settings change while the key is held. Notes are counted
// per destination (the synth, and each MIDI-out channel) so lanes never cut each other.
class VibeEngine
{
public:
    enum class Source { HeldKeys, ChordTrack };

    struct Settings
    {
        bool on = false;
        int key = 9;
        theory::Scale scale = theory::Scale::Minor;
        bool lock = true;
        int chordMode = 0;                    // 0 off, 1 any key, 2 white keys = degrees I..VII
        theory::Voicing voicing = theory::Voicing::Seventh;
        bool voiceLead = true;
        int octave = 0;
        bool patternOn = false;
        double stepBeats = 0.25;              // global rate (lanes may override)
        float swing = 0.0f;
        float gate = 1.0f;                    // 1.0 = the style's designed note lengths
        int octaves = 1;
        Source source = Source::HeldKeys;
        bool jam = false;                     // Jam mode: chords latch until the next key
        vibe::Feel feel;                      // human feel: strum, velocity / timing jitter, timing shift (PF-062)
        bool split = false, splitSub = false; // chord splitter (AL-04)
        theory::SplitRange splitRange;        // its chord voicing range (with Fit chords on, PF-044's keyboard range replaces it)
        // Where one-finger and chord-track voicings sit (PF-044): folded by octaves into it; 0..127 = no clamp.
        theory::SplitRange voiceRange { 0, 127 };
        // MPE (PF-045): the synth notes a key plays keep its MIDI channel (each finger's own expression); off = channel 1.
        bool mpe = false;
        // SEQ-2 (vibe::LaneMix): lanes whose notes go to their own part (a bit per lane), the solo (a bit per lane, bit
        // kLanes = drums; 0 = none) and where the keys play with Vibe on (-1 the synth, 0..3 a part, kLanes the kit).
        uint8_t ownParts = 0;
        uint8_t soloMask = 0;
        int8_t keysPart = -1;
    };

    static Settings fromPatch (const Patch& p);
    static double rateToBeats (int rateChoice) noexcept;   // "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32"
    // A step's probability: deterministic per (loop, step, lane, seed), so a pattern repeats the same way. The melodic
    // lanes are lanes 0..3; the drum rows use kLanes + row (SEQ-4's per-step chance).
    static bool stepPlays (float probability, int64_t stepIndex, int length, uint32_t lane, uint32_t seed) noexcept;

    void prepare (double sampleRate) noexcept;
    void reset() noexcept;
    // Host transport stop (audio thread): the next process() ends every lane, arp and Jam chord and
    // sends note-offs for exactly the notes that are sounding (synth and each MIDI-out channel).
    void stop() noexcept { stopRequested = true; }
    // The pattern is playing from held keys or a latched Jam chord (the drum lane runs with it
    // while the host transport is stopped). Audio thread.
    bool isGrooving() const noexcept { return wasPatternOn && (anyHeld() || latchedAny()); }

    // in: host + on-screen notes (sample-ordered). out: what this synth plays. midiOut: events for
    // the plugin's MIDI output (lanes routed to MIDI, with their channels). parts (SEQ-2, kLanes + 1 lists): what each
    // lane's own part plays, then the drum kit's notes from the keys; without it every note goes to `out`.
    void process (const EventList& in, EventList& out, EventList& midiOut, const Settings& s, const Transport& t,
                  int numSamples, const vibe::Sequencer* seq, EventList* parts = nullptr) noexcept;

    // ---- feedback for the message thread (lock-free SPSC) -------------------------------------
    struct PlayedChord { uint16_t mask = 0; int8_t lowest = -1; };      // pitch classes sounding
    bool popPlayedChord (PlayedChord& c) noexcept;

    // lane: 0..3 for sequencer lanes, kKeysLane for chorded / played notes, kInputLane for the raw keys.
    static constexpr int8_t kKeysLane = -1, kInputLane = -2;
    struct CapturedNote { double ppq = 0.0; uint8_t note = 0, velocity = 0; bool on = false; int8_t lane = kKeysLane; };
    int popCaptured (CapturedNote* dest, int max) noexcept;
    // A drum hit for Capture (audio thread; lane vibe::kLanes = the drum lane, SEQ-4): its on and its off `length` later.
    void captureHit (double ppq, int note, int velocity, double length, int8_t lane) noexcept
    {
        capture (ppq, note, velocity, true, lane);
        capture (ppq + length, note, 0, false, lane);
    }

    // Which step each lane played last (UI playheads), -1 when idle.
    std::array<std::atomic<int>, vibe::kLanes> currentStep {};
    std::atomic<int> currentSlot { -1 };

private:
    // ToPart carries the part (0..3) in bits 4-5, so a note's off always reaches the part its on went to.
    enum Dest : uint8_t { ToSynth = 1, ToMidi = 2, ToPart = 4, ToDrums = 8 };
    static uint8_t partDest (int part) noexcept { return (uint8_t) (ToPart | ((part & 3) << 4)); }
    static int partOf (uint8_t dest) noexcept { return (dest >> 4) & 3; }
    // dest: where the key's notes went (the synth, a lane's part or the kit, SEQ-2).
    struct Mapped { uint8_t count = 0; uint8_t notes[8] {}; bool toPattern = false; bool active = false; uint8_t synthChannel = 1; uint8_t dest = ToSynth; };
    struct Pending { int note = 0; int64_t due = 0; bool slide = false; int8_t lane = 0; uint8_t dest = ToSynth; uint8_t channel = 1; };
    // A strummed chord's later notes (PF-062): note-ons waiting for their time, then pending like the rest.
    struct DelayedOn { int note = 0; int velocity = 0; int64_t due = 0, length = 0; bool slide = false; int8_t lane = 0; uint8_t dest = ToSynth; uint8_t channel = 1; };
    // lastPpq: host time of the lane's last step. A time, not a step index, so changing the rate
    // (1/32 -> 1/4 makes indices smaller) never makes the lane wait for old indices to come round.
    struct LaneState { double lastPpq = -1.0e12; int arpIndex = 0; uint32_t rng = 0x9e3779b9u; };

    // channel: the key's MIDI channel. With MPE (PF-045) each channel's keys are tracked apart (two fingers may share
    // a pitch); without it every key counts as channel 1, as before.
    void noteOn (int sample, int note, int velocity, const Settings& s, EventList& out, EventList& midiOut, int channel = 1) noexcept;
    void noteOff (int sample, int note, EventList& out, EventList& midiOut, int channel = 1, bool mpe = false) noexcept;
    // synthChannel: the channel the synth note goes on (MPE: the key's own; otherwise 1). A pitch is counted per
    // channel, so the same pitch on two fingers is two synth notes.
    void emitOn (EventList& out, EventList& midiOut, int sample, int note, int velocity, uint8_t dest, uint8_t channel, int8_t lane,
                 uint8_t synthChannel = 1) noexcept;
    void emitOff (EventList& out, EventList& midiOut, int sample, int note, uint8_t dest, uint8_t channel, int8_t lane,
                  uint8_t synthChannel = 1) noexcept;
    void releaseAll (EventList& out, EventList& midiOut, int sample) noexcept;
    void releasePattern (EventList& out, EventList& midiOut, int sample) noexcept;
    // Ends pending pattern notes due before block sample `upTo` (called in time order, so a step
    // can still tie into a note that ends later in the same block).
    void flushPending (EventList& out, EventList& midiOut, int upTo) noexcept;
    // The notes a lane plays from (ascending). rootFirst (Bass lane): the chord's root at the bottom,
    // then the other chord tones - so a bass follows chord changes, not the lowest voiced note.
    int patternNotes (const Settings& s, int* dest, int max, bool rootFirst) const noexcept;
    // Chord splitter (AL-04): the lane's part of the held chord - Bass: the bass (+ sub); Free: the lead when there is
    // one; Chords / Arp: the voicing, voice-led from the last one (recomputed when the held notes change).
    int splitNotes (int lane, const Settings& s, int* dest, int max) noexcept;
    void triggerStep (int lane, int64_t stepIndex, int sample, const Settings& s, const Transport& t,
                      const vibe::Sequencer& seq, EventList& out, EventList& midiOut) noexcept;
    void postChord (const std::array<uint8_t, 128>& counts) noexcept;
    // Chord track: voices the slot's chord when the slot at ppq changes (called per step, so a chord
    // change lands exactly on its bar line whatever the block size).
    void selectTrackSlot (double ppq, const Settings& s, const vibe::Sequencer& seq) noexcept;
    void capture (double ppq, int note, int velocity, bool on, int8_t lane) noexcept;
    bool anyHeld() const noexcept;
    bool latchedAny() const noexcept { for (auto l : latched) if (l != 0) return true; return false; }

    double sampleRate = 44100.0;
    std::array<std::array<Mapped, 128>, 16> mapped {};        // per key channel (index 0 only without MPE)
    std::array<uint8_t, 128> synthRef {};                     // sources holding each synth note (all channels)
    std::array<std::array<uint8_t, 128>, 16> synthRefCh {};   // ... per synth channel (MPE, PF-045; channel 1 without it)
    std::array<std::array<uint8_t, 128>, 16> midiRef {};      // ... each MIDI-out note, per channel
    std::array<std::array<uint8_t, 128>, vibe::kLanes> partRef {};   // ... each note of a lane's part (SEQ-2)
    EventList* partLists = nullptr;                           // this block's part lists (process' `parts`)
    int8_t keysPartWas = -1;                                  // the part the keys' controllers reached last block (-1: none)
    std::array<uint8_t, 128> heldRef {};                      // pattern input notes (after chord expansion)
    std::array<uint8_t, 128> latched {};                      // Jam: the last chord, kept after release
    bool latchArmed = false;                                  // next key press replaces the latched chord
    std::array<Pending, 192> pending {};
    int numPending = 0;
    std::array<DelayedOn, 64> delayedOns {};
    int numDelayedOns = 0;
    int splitRaw[16] {};                                      // the held notes the current split was made from
    int splitRawCount = -1;
    bool splitSubFor = false;                                 // ... with this Split Sub and range
    theory::SplitRange splitRangeFor;
    theory::ChordSplit split;
    std::array<LaneState, vibe::kLanes> lanes {};

    int lastVoicing[8] {};
    int lastVoicingCount = 0;
    int trackVoicing[8] {};
    int trackVoicingCount = 0;
    int trackSlot = -1;
    int patternRoot = -1;                                     // pitch class of the chord keys' root (-1: lowest note)
    int trackRoot = -1;                                       // pitch class of the chord track's current chord

    bool wasPatternOn = false;
    bool wasTrackPlaying = false;
    bool stopRequested = false;
    double blockPpq = 0.0, samplesPerBeat = 22050.0;
    int64_t blockStartSample = 0, nextBlockSample = -1;      // the block on the ppq axis, in samples
    int64_t absoluteSample (double ppq) const noexcept { return (int64_t) std::floor (ppq * samplesPerBeat + 0.5); }
    int64_t sampleClock = 0;
    double expectedPpq = -1.0;

    juce::AbstractFifo chordFifo { 64 };
    std::array<PlayedChord, 64> chordItems {};
    uint16_t lastPostedMask = 0;
    juce::AbstractFifo captureFifo { 4096 };
    std::array<CapturedNote, 4096> captureItems {};
};

} // namespace vf
