#pragma once

#include "Grooves.h"
#include "MiniNotation.h"

#include <juce_core/juce_core.h>
#include <array>
#include <memory>

namespace vf::vibe
{

// The defaulted operator== below compare floats exactly on purpose: they detect whether the data
// changed at all (UI refresh, re-publishing), not whether two values are close.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"


constexpr int kMaxSteps = 64;                 // 16 / 32 / 64-step patterns (PF-062)
constexpr int kMaxSlots = 8;
constexpr int8_t kArpNext = 100;        // step note: the next note of the arpeggio
constexpr int8_t kEmptySlot = -1;

enum class ArpMode : uint8_t { Up, Down, UpDown, Random };

// One step of the Vibe sequencer / pattern generator.
struct Step
{
    bool on = false;
    bool chord = false;          // play every chord tone (stabs, gates) instead of one note
    int8_t note = 0;             // chord-tone index (0 = lowest, wraps up an octave) or kArpNext
    int8_t octave = 0;           // -2..+2
    uint8_t velocity = 100;      // 1..127
    bool accent = false;         // full velocity
    bool slide = false;          // tie into the next step (legato / glide)
    float gate = 1.0f;           // multiplier of the global gate (0.1..2)
    float probability = 1.0f;    // 0..1, deterministic per loop and seed

    bool operator== (const Step&) const = default;
};

// A step grid plus the chord track (scale degrees per slot). Lives in the plugin state and in
// vibe snapshots; the audio thread receives immutable copies through a Handoff.
struct Pattern
{
    int length = 16;                                  // steps used (1..32)
    std::array<Step, kMaxSteps> steps {};
    ArpMode arp = ArpMode::Up;
    int style = 0;                                    // style it was generated from (for the UI label)
    bool edited = false;                              // the user changed the grid ("Custom")

    int numSlots = 4;                                 // chord track slots (1..8)
    float slotBeats = 4.0f;                           // 4 = one bar per chord, 2 = half a bar
    // Chord track: -1 rest, 0..6 the key's chords by degree, 32.. any chord (see theory::slotChord).
    std::array<int8_t, kMaxSlots> slots { 0, 5, 3, 4, kEmptySlot, kEmptySlot, kEmptySlot, kEmptySlot };   // i VI iv v / I vi IV V
    uint32_t seed = 1;                                // probability dice

    bool operator== (const Pattern&) const = default;
};

// ---- Multi-lane sequencer ---------------------------------------------------------------------
constexpr int kLanes = 4;
enum class LaneOutput : uint8_t { Synth, MidiOut, Both, Count };

struct LaneSettings
{
    bool enabled = true;
    LaneOutput output = LaneOutput::Synth;
    uint8_t channel = 1;          // MIDI channel for MIDI out (1..16)
    int8_t octave = 0;            // -2..+2 on top of the steps' own octaves
    int8_t rate = -1;             // "Pattern Rate" choice, -1 = the global Rate parameter
    float minGate = 0.0f;         // notes last at least this fraction of a step (0 = the pattern's own
                                  // lengths, 0.9 = "long notes" for leads / slow-attack sounds)
    bool operator== (const LaneSettings&) const = default;
};

// ---- Drum lane: kick / snare / clap / hats / perc rows (Jam becomes a small groovebox) -----------
constexpr int kDrumVoices = 6;
enum class DrumVoice : uint8_t { Kick, Snare, Clap, ClosedHat, OpenHat, Perc };
enum class DrumOutput : uint8_t { Kit, MidiOut, Both, Count };
using DrumRows = std::array<std::array<uint8_t, kMaxSteps>, kDrumVoices>;
constexpr float kRollRepeat = 0.88f;                // a roll's repeats, a touch softer than its hit (PF-062)
constexpr DrumRows drumRowsOf (uint8_t value) noexcept
{
    DrumRows rows {};
    for (auto& row : rows) row.fill (value);
    return rows;
}

struct DrumLane
{
    bool enabled = false;
    int length = 16;                              // steps used (1..64)
    int8_t rate = -1;                             // "Pattern Rate" choice, -1 = 1/16
    DrumOutput output = DrumOutput::Kit;          // the built-in kit, General MIDI drum notes, or both
    uint8_t channel = 10;                         // MIDI channel for MIDI out (1..16)
    float level = 0.8f;                           // kit volume
    float fxSend = 0.0f;                          // Drums -> FX send (0 = the drums bypass the synth's effects)
    int style = 0;                                // drum style it was generated from
    int16_t kit = -1;                             // drums::kits() index; -1 = Auto (the style's kit, PF-042)
    juce::String missingKit;                      // a pack kit the set names that is not installed: saved back until a kit is picked (F-02)
    bool edited = false;                          // the user changed the grid
    DrumRows vel {};                              // velocity per step, 0 = off
    // Rolls (PF-062): a hit repeated 2, 3 or 4 times inside its step (0 / 1 = a single hit) - trap and drill hat rolls. The
    // repeats play kRollRepeat as loud as the hit.
    DrumRows roll {};
    // Chance per step in percent (SEQ-4): 100 plays every time; below, the step plays that often, decided as the melodic
    // lanes' step probability is (VibeEngine::stepPlays). Saved only for rows with a step below 100.
    DrumRows chance = drumRowsOf (100);
    // Pattern lines (AL-06): a row with a line plays it instead of its grid row (text for the UI and the set; the
    // compiled line for the audio thread). The grammar each line compiles with (MiniNotation.h): 1 for a line read from a
    // set that does not say otherwise, kLineGrammar for lines typed now.
    std::array<juce::String, kDrumVoices> lineText;
    std::array<CompiledLine, kDrumVoices> lines {};
    std::array<uint8_t, kDrumVoices> lineGrammar { kLineGrammar, kLineGrammar, kLineGrammar, kLineGrammar, kLineGrammar, kLineGrammar };

    bool operator== (const DrumLane&) const = default;
};

const char* drumVoiceName (int voice);           // "Kick", "Snare", ...
int drumNote (int voice) noexcept;               // General MIDI drum note (36 kick, 38 snare, ...)
// The drum row a General MIDI note plays (36 / 35 kick, 38 / 40 snare, 39 clap, 42 / 44 closed hat, 46 open hat, 37 perc);
// -1 for any other note. SEQ-2: the keys play the kit when the drum lane is selected.
int drumVoiceForNote (int note) noexcept;
const juce::StringArray& drumStyleNames();
// A style's grid; enabled / output / channel / level / rate come from `keep`.
DrumLane makeDrumStyle (int style, const DrumLane& keep = {});

// Lanes share one chord track (and the key / held notes); each has its own grid and settings.
constexpr int16_t kLoopGroove = -2;           // Sequencer::grooveIndex: the groove extracted from a loop (AL-05)

struct Sequencer
{
    std::array<Pattern, kLanes> lanes;
    std::array<LaneSettings, kLanes> settings;
    DrumLane drums;
    int numSlots = 4;
    float slotBeats = 4.0f;
    std::array<int8_t, kMaxSlots> slots { 0, 5, 3, 4, kEmptySlot, kEmptySlot, kEmptySlot, kEmptySlot };
    uint32_t seed = 1;
    // The groove over every lane and the drum lane (PF-052): grooves() index (-1 = none, kLoopGroove = the one
    // read from a loop) and its data for the audio thread. The loop's groove is kept (and saved) while another is picked.
    int16_t grooveIndex = -1;
    Groove groove;
    Groove loopGroove;
    juce::String missingGroove;                   // a pack groove the set names that is not installed: saved back until one is picked (F-02)
    // Lane locks (SEQ-1): Chords, Bass, Arp, Free, then the drum lane. Actions that rewrite lanes keep a locked one
    // (theory/LaneLocks.h); the user's own edits are never blocked. Saved as `locked="1"` only when on (old sets: none).
    std::array<bool, kLanes + 1> locked {};

    Sequencer();
    bool operator== (const Sequencer&) const = default;
};

const char* laneName (int lane);          // "Chords", "Bass", "Arp", "Free"
int8_t sanitiseSlot (int value) noexcept;   // a valid chord-track slot value (XML input)

std::unique_ptr<juce::XmlElement> toXml (const Sequencer& s);
// Also reads a single <Pattern> (older sets). A kit or groove id that is not installed (a pack's, F-02) plays Classic /
// no groove and is named in `missing`.
Sequencer sequencerFromXml (const juce::XmlElement& xml, juce::StringArray* missing = nullptr);

// Styles, in the order of the "Pattern Style" parameter choices.
Pattern makeStyle (int style);
int numStyles();
// Suggested swing for a style (UK garage / hip-hop shuffle), -1 = leave the parameter alone.
float suggestedSwing (int style);

std::unique_ptr<juce::XmlElement> toXml (const Pattern& p);
Pattern fromXml (const juce::XmlElement& xml);

#pragma clang diagnostic pop

} // namespace vf::vibe
