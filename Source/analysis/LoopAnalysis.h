#pragma once

#include "../dsp/SampleData.h"
#include "../theory/Pattern.h"
#include "../theory/Theory.h"
#include <atomic>
#include <vector>

namespace vf::loops
{

// Groove and chords from a loop (AL-05, replaces Demucs): harmonic / percussive separation by median filtering (HPSS,
// Fitzgerald 2010), then
// - percussive part -> onsets (spectral flux, peak picking, refined on the time envelope) -> kick / snare / hat by band
//   energy -> quantised to the 16th grid at the tempo -> the drum lane's pattern, the swing, and a groove of what is
//   left of the timing (micro-timing per 16th);
// - harmonic part -> chroma -> chord templates (maj, min, 7, maj7, m7, sus2, sus4) summed over each bar -> one chord
//   per bar for the chord track, and the key (Krumhansl profiles).
// The loop is taken to start on a bar line. Worker threads only (allocates).

struct Onset
{
    double seconds = 0.0;
    float strength = 0.0f;        // 0..1, relative to the loop's strongest
    int voice = 0;                // vibe::DrumVoice: Kick, Snare or ClosedHat
};

struct Result
{
    bool ok = false;
    juce::String error;
    double bpm = 120.0;           // the tempo the loop was read at (the host's, or one its length fits)
    int bars = 0;                 // whole bars in the loop (1..8)
    double tailSeconds = 0.0;     // left out after the last bar (a reverb / delay tail)
    bool hasDrums = false;        // a percussive part worth reading (3 % of the energy or more)
    std::vector<Onset> onsets;
    vibe::DrumLane drums;         // the pattern (enabled and edited when there are hits)
    float swing = 0.0f;           // for the Swing control, 0..1
    vibe::Groove groove;          // the micro-timing left after swing
    bool hasChords = false;
    int key = 0;
    theory::Scale scale = theory::Scale::Minor;
    std::vector<theory::Chord> chords;    // one per bar
    std::array<int8_t, vibe::kMaxSlots> slots { vibe::kEmptySlot, vibe::kEmptySlot, vibe::kEmptySlot, vibe::kEmptySlot,
                                                vibe::kEmptySlot, vibe::kEmptySlot, vibe::kEmptySlot, vibe::kEmptySlot };
    juce::String summary;         // "2 bars at 120 BPM · 24 hits, swing 58 % · Am F C G (A minor)"
};

// A note heard in the loop (B2: Basic Pitch through ml::transcribe), seconds from the loop's start.
struct HeardNote { double start = 0.0, end = 0.0; int pitch = 60; float amplitude = 0.0f; };

// hostBpm: the tempo to read the loop at when its length fits whole bars there (else one that does, nearest to it).
// notes (B2, optional): the loop's notes from the AI pack's transcriber; the chords and key come from them instead of the
// harmonic part's chroma (which stays the fallback without the AI pack).
Result analyse (const SampleData& loop, double hostBpm, const std::atomic<bool>* cancel = nullptr,
                const std::vector<HeardNote>* notes = nullptr);

} // namespace vf::loops
