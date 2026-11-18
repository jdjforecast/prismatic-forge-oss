#pragma once

namespace vf::theory
{

// Chord splitter (AL-04, "Vibe Projection"): held notes split across the sequencer lanes by register, rule-based.
// - Bass = the lowest note (optionally with a sub an octave under it).
// - Lead = the highest note when it sits more than an octave above the next one.
// - Chord = the other notes as a close voicing inside the range and above the bass, voice-led against the previous chord
//   (least total movement); fewer than two notes left: the pitch classes of everything held. A range too narrow for
//   the chord lets its top run over.
// Audio-thread safe (no allocation): fixed arrays, a few dozen candidates.
struct SplitRange
{
    int lo = 48, hi = 76;              // the chord voicing's notes stay inside (MIDI); with Fit chords on, the keyboard's range
};

struct ChordSplit
{
    static constexpr int kMax = 8;
    int bass = -1, sub = -1, lead = -1;
    int chord[kMax] {};
    int chordCount = 0;
};

// notes: held notes in any order (duplicates ignored); previous: the last chord voicing (may be empty).
ChordSplit splitChord (const int* notes, int count, const int* previous, int previousCount, SplitRange range, bool withSub) noexcept;

} // namespace vf::theory
