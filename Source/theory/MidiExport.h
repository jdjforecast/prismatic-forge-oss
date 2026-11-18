#pragma once

#include "VibeEngine.h"
#include <deque>
#include <juce_audio_basics/juce_audio_basics.h>

namespace vf::midiexport
{

struct NoteEvent
{
    double start = 0.0, length = 0.25;   // beats
    int note = 60;
    int velocity = 100;
};

// Which captured notes a clip contains (bit mask).
constexpr uint32_t kKeysPlayed = 1u << 0;                            // the keys as you pressed them
constexpr uint32_t laneBit (int lane) noexcept { return 1u << (lane + 2); }   // lane vibe::kLanes = the drum lane (SEQ-4)
constexpr uint32_t kChordNotes = 1u << 1;                            // chords / scale-locked notes you played
constexpr uint32_t kAllLanes = laneBit (0) | laneBit (1) | laneBit (2) | laneBit (3);
constexpr uint32_t kResult = kChordNotes | kAllLanes;                // everything Vibe mode played

// The last `bars` bars of what Vibe mode played, starting on a bar line. `what` picks the notes:
// kResult for another instrument, kKeysPlayed to replay through Prismatic Forge itself (it would
// otherwise transform the notes a second time), laneBit (n) for one sequencer lane.
std::vector<NoteEvent> fromCaptured (const std::deque<VibeEngine::CapturedNote>& captured, int bars, double beatsPerBar = 4.0,
                                     uint32_t what = kResult);

// Renders the chord track through the sequencer lanes in `lanes` (or as held chords when
// usePattern is false) for `bars` bars, offline, exactly as the Vibe engine would play it.
std::vector<NoteEvent> renderClip (const VibeEngine::Settings& settings, const vibe::Sequencer& seq, int bars,
                                   bool usePattern, double bpm = 120.0, uint32_t lanes = kAllLanes);

// The drum lane's grid as General MIDI drum notes for `bars` bars (swing, groove, feel and rolls as DrumMachine plays them).
std::vector<NoteEvent> renderDrumClip (const vibe::DrumLane& drums, int bars, float swing = 0.0f, const vibe::Groove& groove = {},
                                       double bpm = 120.0, uint32_t seed = 1, const vibe::Feel& feel = {});   // + rolls (PF-062)

// One track of a clip file (channel 1..16; drums use 10).
struct Track
{
    juce::String name;
    std::vector<NoteEvent> notes;
    int channel = 1;
};

// Writes a type-1 MIDI file (960 PPQ) under Music/VibeForge/Clips with a unique name; returns it.
juce::File write (const std::vector<NoteEvent>& notes, double bpm, const juce::String& name, const juce::File& folder = {});
// Several tracks in one file (e.g. the lanes + the drum lane on its own track).
juce::File writeTracks (const std::vector<Track>& tracks, double bpm, const juce::String& name, const juce::File& folder = {});
std::vector<NoteEvent> read (const juce::File& file);

juce::File clipsDir();

} // namespace vf::midiexport
