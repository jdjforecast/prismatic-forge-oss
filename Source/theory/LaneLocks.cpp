#include "LaneLocks.h"

namespace vf::vibe
{

namespace
{
    bool sameLane (const Sequencer& a, const Sequencer& b, int slot)
    {
        if (slot == kLanes)
            return a.drums == b.drums;
        return a.lanes[(size_t) slot] == b.lanes[(size_t) slot] && a.settings[(size_t) slot] == b.settings[(size_t) slot];
    }

    // "Bass", "Bass and Drums", "Chords, Bass and Drums".
    juce::String list (const juce::StringArray& names)
    {
        if (names.size() <= 1)
            return names.joinIntoString ({});
        juce::StringArray head (names);
        head.remove (head.size() - 1);
        return head.joinIntoString (", ") + " and " + names[names.size() - 1];
    }
}

Merge mergeKeepingLocks (const Sequencer& current, const Sequencer& incoming)
{
    Merge m;
    m.seq = incoming;
    m.seq.locked = current.locked;
    for (int slot = 0; slot < kLaneSlots; ++slot)
    {
        if (! current.locked[(size_t) slot])
            continue;
        m.kept[(size_t) slot] = ! sameLane (current, incoming, slot);
        if (slot == kLanes)
            m.seq.drums = current.drums;
        else
        {
            m.seq.lanes[(size_t) slot] = current.lanes[(size_t) slot];
            m.seq.settings[(size_t) slot] = current.settings[(size_t) slot];
        }
    }
    for (int slot = 0; slot < kLaneSlots; ++slot)
        m.changed[(size_t) slot] = ! sameLane (current, m.seq, slot);
    m.chordTrack = current.numSlots != m.seq.numSlots || current.slots != m.seq.slots || current.slotBeats < m.seq.slotBeats
                || current.slotBeats > m.seq.slotBeats;
    return m;
}

juce::String laneSlotName (int slot)
{
    return slot == kLanes ? juce::String ("Drums") : juce::String (laneName (slot));
}

juce::String describeChange (const juce::String& action, const Merge& m)
{
    juce::StringArray changed, kept;
    for (int slot = 0; slot < kLaneSlots; ++slot)
    {
        if (m.changed[(size_t) slot]) changed.add (laneSlotName (slot));
        if (m.kept[(size_t) slot]) kept.add (laneSlotName (slot));
    }
    if (m.chordTrack)
        changed.add ("the chord track");
    if (changed.isEmpty() && kept.isEmpty())
        return action + " changed nothing";
    juce::String text = action;
    if (! changed.isEmpty())
        text << " changed " << list (changed);
    if (! kept.isEmpty())
        text << (changed.isEmpty() ? " kept " : " - kept ") << list (kept) << " (locked)";
    return text;
}

} // namespace vf::vibe
