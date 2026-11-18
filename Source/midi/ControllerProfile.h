#pragma once

#include "../theory/ChordSplit.h"
#include <juce_core/juce_core.h>

namespace vf::controller
{

// The keyboard a player is likely using (SPEC 13.1, PF-044): a hint from the MIDI device names, widened by the notes
// that actually arrive, and always overridden by the Settings choice. A plugin cannot know which device feeds its
// track, so this only shapes where chords sit, never what plays.
enum class Profile { Unknown, Keys25, Keys37, Keys49, Keys61, Keys88 };

int keysOf (Profile p) noexcept;                           // 0 for Unknown
juce::String nameOf (Profile p);                           // "25 keys", ...

// A device name (case-insensitive) from a known family (MPK, Launchkey, microKEY, KeyStep, Minilab, Komplete Kontrol):
// a key count in the name wins (25, 32 / 37, 49, 61, 73 / 76 / 88); otherwise MPK mini Plus and KeyStep Pro are 37,
// the other compact boards 25 and the larger lines 49. Anything else is Unknown.
Profile fromDeviceName (const juce::String& name);

// The smallest keyboard that covers the notes played from lowest to highest (Unknown before any note).
Profile fromSpan (int lowest, int highest) noexcept;

// The larger of two profiles (Unknown is the smallest).
Profile wider (Profile a, Profile b) noexcept;

// What the plugin uses: the Settings override (0 = Auto, 1..5 = 25 / 37 / 49 / 61 / 88 keys) wins; Auto takes the
// detected profile, widened by the played span (with no device recognised, only a span of 49 keys or more counts).
Profile effective (int overrideChoice, Profile detected, Profile played) noexcept;

// Where chord voicings sit for a profile: 25 keys MIDI 48-72 (C3-C5), 37 keys 48-76, 49 and more 24-84. Unknown: no
// clamp (0-127), so nothing changes until a keyboard is known.
theory::SplitRange voicingRange (Profile p) noexcept;

// Moves each note by octaves into [range.lo, range.hi] (a range under an octave keeps the pitch class nearest it).
// Audio-thread safe. Returns the count after removing duplicates.
int foldInto (int* notes, int count, theory::SplitRange range) noexcept;

} // namespace vf::controller
