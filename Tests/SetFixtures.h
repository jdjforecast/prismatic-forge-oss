#pragma once

// EXP-02: saved sets frozen from main, and the renders main made of them.
//
// Tests/fixtures/sets/ holds plug-in states as getStateInformation wrote them (*.state; Live sets: the VST3 ProcessorState
// with JUCE's private trailer removed, as the VST3 wrapper hands it to setStateInformation) and one AU ClassInfo
// (*.aupreset, as JUCE's AU wrapper saves it for Logic). references.json lists the renders (a state, a sample rate, a
// block size, a MIDI clip, realtime or offline, restored before playback or while playing) with main's hash, peak, RMS and
// reported latency, and per state the round trip: the digest of what main saves again after restoring it, and main's
// render of that saved-again state.
// known_differences.json (empty on main) lists what a branch changes on purpose: each entry names a render (or
// "<state file>#resave" / "<state file>#resave-render"), the reason, the queue item that removes it, and the hash the
// branch produces instead.
//
// A render: a fresh processor restores the state, the timer runs once (a host's message loop), then prepareToPlay and 6 s
// of the clip at 120 BPM with the transport playing from bar 1 (Vibe lanes and synced effects run). "restore-playing":
// the default instance plays 1 s first and the state is restored between two blocks (preset recall, Live undo). The hash
// is FNV-1a over every sample's bits (left, then right) and every MIDI out event (sample position and bytes).
//
// The fixtures are frozen: the test pins a digest of every state file and every reference, so a changed or deleted entry
// fails until main changes the digest in SetFixtureTests.cpp, in a commit that says why.
//
// The same binary is the tool (TestMain):
//   VibeForgeTests --make-sets [--force] [--references-only] [--made-by <label>]   states + references (main only)
//   VibeForgeTests --render-set <state | render name> <out.f32> [--rate R] [--block B] [--clip chord|mpe] [--offline]
//                  [--restore-playing]
//   VibeForgeTests --diff-set <state | render name | all> <other VibeForgeTests> [same flags, not with all]
//   VibeForgeTests --resave-set <state | render name> <out.state>      what a restore saves again (round-trip failures)
// --diff-set renders here and with the other build (its own --render-set, so its own copy of this code) and reports
// max |diff| in dBFS and the first differing sample. Re-record main's references (only on main, only for an intended
// change approved by the maintainer: it breaks saved sets): VF_UPDATE_SETS=1 VibeForgeTests Sets, then update the digest.

#include <juce_audio_basics/juce_audio_basics.h>
#include <cstdint>
#include <vector>

namespace vftest::sets
{

enum class Clip { Chord, Mpe };

struct RenderSpec
{
    double rate = 48000.0;
    int block = 512;
    Clip clip = Clip::Chord;
    bool offline = false;                        // the host bounces (setNonRealtime: HQ Offline)
    bool restoreWhilePlaying = false;            // restored into a prepared instance that has been playing for 1 s
};

constexpr double kSeconds = 6.0;
constexpr double kPreRollSeconds = 1.0;
constexpr double kBpm = 120.0;
constexpr float kSilenceDb = -60.0f;           // a fixture must render louder than this (peak)
constexpr double kHotGainDb = 12.0;            // "hot" drive states: the voices at least this much louder than the defaults'

struct MidiOut
{
    int sample = 0;                              // from the start of the clip
    std::vector<uint8_t> bytes;
};

struct Rendered
{
    juce::AudioBuffer<float> audio;              // 2 channels, the whole clip
    std::vector<MidiOut> midi;
    uint64_t hash = 0;
    float peak = 0.0f;
    double rms = 0.0;
    int nonFinite = 0;                           // NaN / Inf samples
    int latency = 0;                             // what the processor reports to the host

    float peakDb() const noexcept;
    float rmsDb() const noexcept;
};

struct Reference
{
    juce::String name;                           // "20_vibe_lanes@48k"
    juce::String state;                          // file name in the fixtures folder
    RenderSpec spec;
    juce::String hash;                           // 16 hex digits
    double peakDb = 0.0, rmsDb = 0.0;
    int midiEvents = 0;
    int latency = 0;
};

struct StateCheck
{
    juce::String state;                          // file name
    juce::String resave;                         // digest of what a restore saves again (resave())
    juce::String resaveRender;                   // the saved-again state's render (the state's first render's settings)
};

struct References
{
    juce::String madeBy;
    std::vector<Reference> renders;
    std::vector<StateCheck> states;
};

juce::File folder();                             // Tests/fixtures/sets
juce::File referencesFile();
juce::File knownDifferencesFile();

juce::String clipName (Clip c);
bool clipFromName (const juce::String& name, Clip& c);
juce::String rateName (double rate);             // "48k", "44.1k"
juce::String renderName (const juce::String& stateName, const RenderSpec& spec);   // "20_vibe_lanes@48k/offline"
juce::String hashString (uint64_t h);

// A state file: a plain blob (.state) or an AU ClassInfo plist (.aupreset: its jucePluginState, as the AU wrapper restores it).
bool loadState (const juce::File& file, juce::MemoryBlock& out, juce::String& error);

Rendered render (const juce::MemoryBlock& state, const RenderSpec& spec);

// Restores `state` into a fresh processor and saves it again. The digest covers, of the new save, the values of the
// parameters the original has and the MidiLearn, Extra, Sample, Morph, Sequencer and LaneSounds elements: what a set keeps
// beyond the sound (locks, solo, keys, prompt, role ...), which the render alone would not notice going missing.
struct Resaved { juce::MemoryBlock state; juce::String digest; };
Resaved resave (const juce::MemoryBlock& state);

// RMS of the voices alone (what Drive receives) for the clip's chord, 1 s, with the state's sound.
double voiceLevelDb (const juce::MemoryBlock& state);

Reference referenceFor (const juce::String& name, const juce::String& state, const RenderSpec& spec, const Rendered& r);
bool readReferences (References& out, juce::String& error);
bool writeReferences (const References& refs, juce::String& error);
// Digest of every reference, every round-trip digest and every file in the folder except references.json and
// known_differences.json: the test pins it.
juce::String fixturesDigest (const References& refs);

struct KnownDifference { juce::String render, reason, item, hash; };
bool readKnownDifferences (std::vector<KnownDifference>& out, juce::String& error);

juce::String currentBranch();                    // git, in the source tree ("" when unknown)

// The tool modes (TestMain): returns the exit code, or -1 when argv is not one of them.
int runTool (int argc, char** argv);

} // namespace vftest::sets
