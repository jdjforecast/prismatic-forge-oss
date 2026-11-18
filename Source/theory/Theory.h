#pragma once

#include <juce_core/juce_core.h>
#include <array>
#include <vector>

namespace vf::theory
{

// Order matches the "Scale" parameter choices.
enum class Scale { Major, Minor, Dorian, Phrygian, Mixolydian, Lydian, HarmonicMinor, PentMajor, PentMinor, Count };
// Order matches the "Voicing" parameter choices.
enum class Voicing { Triad, Seventh, Ninth, Sus, Power, Stab, DeepHouse, Spread, Count };

struct ScaleInfo
{
    std::array<int, 7> steps {};   // semitones above the tonic
    int size = 7;
    Scale chordParent;             // scale used to build chords (pentatonics borrow their parent)
    const char* name;
};

const ScaleInfo& scaleInfo (Scale s) noexcept;

bool inScale (int note, int key, Scale s) noexcept;
// Nearest scale tone (ties go down, so a black key between two scale tones picks the lower).
int snapToScale (int note, int key, Scale s) noexcept;
// Degree 0..6 of a note in the chord-parent scale, or -1 when it is not a scale tone.
int degreeOf (int note, int key, Scale s) noexcept;

// A chord as pitch classes relative to its root, built by stacking scale thirds (or borrowed).
struct Chord
{
    int root = 0;                  // pitch class 0..11
    std::array<int, 6> tones {};   // semitones above the root: 1, 3, 5, 7, 9, 11 (stacked thirds)
    int degree = 0;                // scale degree it was built on (for roman numerals)
    bool borrowed = false;

    int third() const noexcept   { return tones[1]; }
    int fifth() const noexcept   { return tones[2]; }
    int seventh() const noexcept { return tones[3]; }
    bool isMinor() const noexcept { return third() == 3; }
    bool isDiminished() const noexcept { return third() == 3 && fifth() == 6; }

    juce::String name (bool withSeventh = false) const;          // "Am", "Fmaj7", "Bdim", "G7"
    // Spelled from the key signature: sharps in sharp keys ("D#m" in B major), flats in flat keys.
    juce::String nameIn (int key, Scale s, bool withSeventh = false) const;
    juce::String roman (int key, Scale s) const;                   // "vi", "IV", "bVII"
    uint16_t pitchClassMask() const noexcept;                      // triad pitch classes
    bool operator== (const Chord& o) const noexcept { return root == o.root && tones == o.tones; }
};

Chord diatonicChord (int key, Scale s, int degree) noexcept;
// A chord with an explicit root and quality ("borrowed" chords: bVI, bVII, iv, V in minor...).
Chord makeChord (int rootPc, bool minor, bool diminished = false, bool dom7 = false) noexcept;

// ---- Chord-track slots ---------------------------------------------------------------------
// A slot is -1 (rest), 0..6 (the key's own chord on that degree), or kChromaticSlot + 2 * (root in
// semitones above the key) + (1 if minor): any major / minor chord, so borrowed chords (a major V in
// minor, bVI, bVII, iv in major...) play exactly as named. Fits the int8 slots of older sets.
constexpr int kChromaticSlot = 32;
Chord slotChord (int key, Scale s, int slot) noexcept;
int slotFor (const Chord& c, int key, Scale s) noexcept;   // the degree when diatonic, else chromatic

bool isMinorLike (Scale s) noexcept;
// True when the key signature has sharps (G D A E B F# major and their modes / relative minors).
bool usesSharps (int key, Scale s) noexcept;
// White Keys mode: the black keys play the most useful borrowed chords of the key.
//   minor keys: C# = V (major, pulls home)  D# = IV (dorian lift)  F# = bII (dark)  G# = I (major)  A# = II (major)
//   major keys: C# = iv (sad turn)  D# = bVI (epic)  F# = bVII (rock)  G# = bIII  A# = II (major, lifts to V)
// blackIndex: 0 C#, 1 D#, 2 F#, 3 G#, 4 A#.
Chord blackKeyChord (int key, Scale s, int blackIndex) noexcept;
const char* blackKeyName (int blackIndex) noexcept;               // "C#", "D#", ...

// Concrete MIDI notes for a chord. baseNote sets the register (root near it). When previous is
// given (and the voicing allows it) the inversion / octave closest to it is chosen.
int voice (const Chord& c, Voicing v, int baseNote, const int* previous, int previousCount, int* out, int maxOut) noexcept;

juce::String noteName (int pitchClass);                           // "C", "C#", ...
// Parses "A minor", "F# dorian", "Eb", "c#m" ... returns false if no key is found.
bool parseKey (const juce::String& text, int& key, Scale& scale);

} // namespace vf::theory
