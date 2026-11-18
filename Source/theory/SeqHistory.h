#pragma once

#include "LaneSounds.h"
#include "Pattern.h"
#include "../params/ParamTable.h"

#include <deque>
#include <optional>
#include <vector>

namespace vf::vibe
{

// The VIBE page's undo / redo (SEQ-1, spec 2026-10-14 §4.4). Message thread only.

// The Vibe-group parameters (key, scale, chords, pattern style ...), in table order: a step restores the ones it changed.
const std::vector<P>& vibeParams();

// One VIBE state: the sequencer (lanes, chord track, drums, locks) and the Vibe parameters' real values.
struct VibeState
{
    Sequencer seq;
    std::vector<float> params;                    // vibeParams() order
    LaneSounds sounds;                            // SEQ-2: each lane's sound, the solo and the keys lane

    bool operator== (const VibeState&) const = default;
};

class History
{
public:
    static constexpr int kMaxSteps = 100;

    // An action called `name` turned `before` into `after`. Nothing changed: no step. Inside a gesture (a drag), the changes
    // after the first one with the same name extend that step (another action, e.g. Jam re-planning, is its own step). A
    // new step clears redo; the oldest steps beyond kMaxSteps are dropped. Returns the id of the step that holds this
    // change (0: nothing changed, nothing to undo).
    uint32_t record (const juce::String& name, const VibeState& before, const VibeState& after);
    // A gesture always starts a new step (one left open by a lost mouse-up never swallows later actions).
    void beginGesture() noexcept { gestureOpen = true; gestureStep = 0; }
    void endGesture() noexcept   { gestureOpen = false; gestureStep = 0; }

    // What to restore: the state, and which parameters to set (the ones the step changed, so a knob turned since is kept).
    struct Restore
    {
        VibeState state;
        std::vector<bool> touch;                  // vibeParams() order
        juce::String name;                        // the step undone / redone
    };
    std::optional<Restore> undo (const VibeState& current);
    std::optional<Restore> redo (const VibeState& current);

    bool canUndo() const noexcept { return ! undos.empty(); }
    bool canRedo() const noexcept { return ! redos.empty(); }
    juce::String undoName() const { return undos.empty() ? juce::String() : undos.back().name; }
    juce::String redoName() const { return redos.empty() ? juce::String() : redos.back().name; }
    uint32_t topId() const noexcept { return undos.empty() ? 0 : undos.back().id; }   // 0 = none (a toast's Undo)
    int size() const noexcept { return (int) undos.size(); }
    int redoSize() const noexcept { return (int) redos.size(); }
    void clear() { undos.clear(); redos.clear(); gestureStep = 0; }

    // Stored states leave out the compiled pattern lines (24 KB of a ~31 KB sequencer); restore compiles them from their
    // text again, as a set does on load.
    static Sequencer compact (Sequencer s);
    static Sequencer expand (Sequencer s);

private:
    struct Step
    {
        juce::String name;
        uint32_t id = 0;
        Sequencer seq;                            // compact: before (undo list) / at the undo (redo list)
        std::vector<float> paramsBefore, paramsAfter;
        LaneSounds sounds;                        // as seq (SEQ-2)
    };
    std::deque<Step> undos, redos;
    uint32_t nextId = 1;
    bool gestureOpen = false;
    uint32_t gestureStep = 0;                     // the step this gesture made (0 = none yet)
};

} // namespace vf::vibe
