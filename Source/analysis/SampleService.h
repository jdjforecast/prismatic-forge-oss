#pragma once

#include "LoopAnalysis.h"
#include "SampleIO.h"
#include "SoundMatcher.h"
#include "../ai/PatchGenerator.h"
#include <juce_events/juce_events.h>

namespace vf
{

// Loads, analyses and matches samples on one background thread; results come back on the
// message thread. Owned by the processor so a match completes even with the editor closed.
// All public functions are message-thread only.
class SampleService final : public juce::ChangeBroadcaster, private juce::Thread
{
public:
    struct Host
    {
        std::function<void (SampleDataPtr)> setSample;                                  // publish to audio
        std::function<void (const MatchResult&, const SampleData&)> matched;            // deliver variants
        std::function<void (const loops::Result&)> extracted;                          // a loop's groove and chords
    };

    enum class State { Idle, Loading, Matching, Extracting, Transcribing };

    using Note = loops::HeardNote;              // the same fields; never filled in a build without the model code

    explicit SampleService (Host host);
    ~SampleService() override;

    void loadFile (const juce::File& file);
    void adopt (SampleDataPtr sample);          // restored from state: analysed synchronously, no match
    void clear();
    void match (uint32_t seed = 1);
    // Groove and chords from the sample as a loop (AL-05), read at the host's tempo when it fits. With the AI pack the
    // chords come from Basic Pitch's notes (B2); without it from the harmonic part's chroma.
    void extractLoop (double hostBpm);
    // B2: the sample's notes (Basic Pitch, AI pack). False, and nothing runs, without the AI pack.
    bool extractNotes();
    // Whether extractNotes can run: the AI pack's Basic Pitch model is installed (never with VF_WITH_ML=0).
    static bool notesAvailable();
    const std::vector<Note>& notes() const noexcept { return heard; }
    juce::String notesSummary() const noexcept { return notesText; }
    int notesCount() const noexcept { return notesExtracted; }        // extractions delivered so far
    // A MIDI clip of the notes at `bpm` in Music/VibeForge/Clips; an invalid File when there are none.
    juce::File writeNotesMidi (double bpm) const;
    void cancel();

    State state() const noexcept { return currentState.load(); }
    MatchProgress progress() const;
    SampleDataPtr sample() const noexcept { return current; }
    const AudioFeatures& features() const noexcept { return analysis; }
    bool hasFeatures() const noexcept { return ! analysis.envelope.empty(); }
    Role guessedRole() const noexcept { return role; }
    juce::String summary() const noexcept { return summaryText; }
    juce::String error() const noexcept { return errorText; }
    float lastMatchPercent() const noexcept { return matchPercent; }   // < 0: not matched yet
    juce::String loopSummary() const noexcept { return loopText; }     // the last extraction's read-out
    int loopCount() const noexcept { return loopsExtracted; }          // extractions delivered so far

    // Matching options (tests shorten the budget).
    MatchOptions options;

private:
    void run() override;
    void startJob (std::function<void()> job, State state);
    void setCurrent (SampleDataPtr sample, bool notifyHost);

    Host host;
    SampleDataPtr current;
    AudioFeatures analysis;
    Role role = Role::Lead;
    juce::String summaryText, errorText;
    float matchPercent = -1.0f;
    juce::String loopText;
    int loopsExtracted = 0;
    std::vector<Note> heard;
    juce::String notesText;
    int notesExtracted = 0;

    std::function<void()> job;
    std::atomic<State> currentState { State::Idle };
    std::atomic<bool> cancelFlag { false };
    juce::SpinLock progressLock;
    MatchProgress currentProgress;

    JUCE_DECLARE_WEAK_REFERENCEABLE (SampleService)
};

namespace matcher
{
    // Variants offered after a match: the synth alone, synth + sampler layer, and (for tonal
    // sounds) synth + granular texture of the sample.
    std::vector<GeneratedPatch> makeVariants (const MatchResult& result, const SampleData& sample);
}

} // namespace vf
