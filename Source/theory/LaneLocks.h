#pragma once

#include "Pattern.h"

namespace vf::vibe
{

// Lane locks (SEQ-1, spec 2026-10-14 §4.4): actions that rewrite lanes (Set vibe, Jam, Extract groove and chords, loading
// a vibe) go through one merge that keeps the locked lanes. A lock never blocks the user's own edits.
constexpr int kLaneSlots = kLanes + 1;            // the four melodic lanes and the drum lane (index kLanes)
using LaneMask = std::array<bool, kLaneSlots>;

struct Merge
{
    Sequencer seq;                                // the result: `incoming`, with the locked lanes of `current`
    LaneMask changed {};                          // lanes (pattern or settings) the result changes
    LaneMask kept {};                             // locked lanes the action would have changed
    bool chordTrack = false;                      // the shared chord track changed
};

// A locked melodic lane keeps its pattern and settings (on / off, output, channel, octave, rate, long notes); a locked drum
// lane keeps its whole DrumLane. Shared state (chord track, groove, seed) comes from `incoming`; the locks stay `current`'s.
Merge mergeKeepingLocks (const Sequencer& current, const Sequencer& incoming);

// "Chords", "Bass", "Arp", "Free", "Drums".
juce::String laneSlotName (int slot);

// What an action did, for its toast: "Jam changed Bass and Drums", "Set vibe changed Chords and the chord track - kept Bass
// (locked)", "Jam changed nothing".
juce::String describeChange (const juce::String& action, const Merge& m);

} // namespace vf::vibe
