#include "Theory.h"

namespace vf::theory
{

namespace
{
    int pc (int note) noexcept { return ((note % 12) + 12) % 12; }

    const std::array<ScaleInfo, (size_t) Scale::Count>& scales() noexcept
    {
        static const std::array<ScaleInfo, (size_t) Scale::Count> s {{
            { { 0, 2, 4, 5, 7, 9, 11 }, 7, Scale::Major,         "Major" },
            { { 0, 2, 3, 5, 7, 8, 10 }, 7, Scale::Minor,         "Minor" },
            { { 0, 2, 3, 5, 7, 9, 10 }, 7, Scale::Dorian,        "Dorian" },
            { { 0, 1, 3, 5, 7, 8, 10 }, 7, Scale::Phrygian,      "Phrygian" },
            { { 0, 2, 4, 5, 7, 9, 10 }, 7, Scale::Mixolydian,    "Mixolydian" },
            { { 0, 2, 4, 6, 7, 9, 11 }, 7, Scale::Lydian,        "Lydian" },
            { { 0, 2, 3, 5, 7, 8, 11 }, 7, Scale::HarmonicMinor, "Harmonic Minor" },
            { { 0, 2, 4, 7, 9, 0, 0 },  5, Scale::Major,         "Pentatonic Major" },
            { { 0, 3, 5, 7, 10, 0, 0 }, 5, Scale::Minor,         "Pentatonic Minor" },
        }};
        return s;
    }

    const char* const sharpNames[] { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const char* const flatNames[]  { "C", "Db", "D", "Eb", "E", "F", "Gb", "G", "Ab", "A", "Bb", "B" };
}

const ScaleInfo& scaleInfo (Scale s) noexcept
{
    return scales()[(size_t) juce::jlimit (0, (int) Scale::Count - 1, (int) s)];
}

bool inScale (int note, int key, Scale s) noexcept
{
    const auto& info = scaleInfo (s);
    const int rel = pc (note - key);
    for (int i = 0; i < info.size; ++i)
        if (info.steps[(size_t) i] == rel) return true;
    return false;
}

int snapToScale (int note, int key, Scale s) noexcept
{
    for (int d = 0; d <= 6; ++d)
    {
        if (inScale (note - d, key, s)) return note - d;   // down first: ties go down
        if (inScale (note + d, key, s)) return note + d;
    }
    return note;
}

int degreeOf (int note, int key, Scale s) noexcept
{
    const auto& info = scaleInfo (scaleInfo (s).chordParent);
    const int rel = pc (note - key);
    for (int i = 0; i < info.size; ++i)
        if (info.steps[(size_t) i] == rel) return i;
    return -1;
}

Chord diatonicChord (int key, Scale s, int degree) noexcept
{
    const auto& info = scaleInfo (scaleInfo (s).chordParent);
    degree = ((degree % 7) + 7) % 7;
    Chord c;
    c.degree = degree;
    c.root = pc (key + info.steps[(size_t) degree]);
    const int rootStep = info.steps[(size_t) degree];
    for (int t = 0; t < 6; ++t)
    {
        const int idx = degree + 2 * t;
        const int step = info.steps[(size_t) (idx % 7)] + 12 * (idx / 7);
        c.tones[(size_t) t] = step - rootStep;
    }
    return c;
}

Chord makeChord (int rootPc, bool minor, bool diminished, bool dom7) noexcept
{
    Chord c;
    c.root = pc (rootPc);
    c.borrowed = true;
    c.tones = { 0, minor || diminished ? 3 : 4, diminished ? 6 : 7, dom7 ? 10 : (minor ? 10 : 11), 14, 17 };
    return c;
}

namespace
{
    // A borrowed major / minor chord rel semitones above the key. Majors that act as dominants
    // (V, II = V of V, bVII, the dorian IV) get a dominant 7th for 7th / 9th voicings.
    Chord chromaticChord (int key, int rel, bool minor) noexcept
    {
        rel = pc (rel);
        const bool dominant = ! minor && (rel == 7 || rel == 2 || rel == 10 || rel == 5);
        return makeChord (key + rel, minor, false, dominant);
    }
}

Chord slotChord (int key, Scale s, int slot) noexcept
{
    if (slot >= kChromaticSlot)
    {
        const int v = slot - kChromaticSlot;
        return chromaticChord (key, v / 2, (v & 1) != 0);
    }
    return diatonicChord (key, s, juce::jlimit (0, 6, slot));
}

int slotFor (const Chord& c, int key, Scale s) noexcept
{
    for (int d = 0; d < 7; ++d)
    {
        const auto dc = diatonicChord (key, s, d);
        if (dc.root == pc (c.root) && dc.isMinor() == c.isMinor() && dc.isDiminished() == c.isDiminished())
            return d;
    }
    return kChromaticSlot + 2 * pc (c.root - key) + (c.isMinor() ? 1 : 0);
}

bool isMinorLike (Scale s) noexcept
{
    switch (s)
    {
        case Scale::Minor: case Scale::Dorian: case Scale::Phrygian: case Scale::HarmonicMinor: case Scale::PentMinor:
            return true;
        case Scale::Major: case Scale::Mixolydian: case Scale::Lydian: case Scale::PentMajor: case Scale::Count:
            break;
    }
    return false;
}

Chord blackKeyChord (int key, Scale s, int blackIndex) noexcept
{
    struct Borrow { int semis; bool minor; };
    static const Borrow minorKeys[] { { 7, false }, { 5, false }, { 1, false }, { 0, false }, { 2, false } };
    static const Borrow majorKeys[] { { 5, true }, { 8, false }, { 10, false }, { 3, false }, { 2, false } };
    const auto& b = (isMinorLike (s) ? minorKeys : majorKeys)[juce::jlimit (0, 4, blackIndex)];
    return chromaticChord (key, b.semis, b.minor);
}

const char* blackKeyName (int blackIndex) noexcept
{
    static const char* const names[] { "C#", "D#", "F#", "G#", "A#" };
    return names[juce::jlimit (0, 4, blackIndex)];
}

bool usesSharps (int key, Scale s) noexcept
{
    // The major key with the same signature: minor +3, dorian -2, phrygian -4, lydian -5, mixolydian -7.
    int offset = 0;
    switch (s)
    {
        case Scale::Minor: case Scale::HarmonicMinor: case Scale::PentMinor: offset = 3; break;
        case Scale::Dorian:     offset = -2; break;
        case Scale::Phrygian:   offset = -4; break;
        case Scale::Lydian:     offset = -5; break;
        case Scale::Mixolydian: offset = -7; break;
        case Scale::Major: case Scale::PentMajor: case Scale::Count: break;
    }
    switch (pc (key + offset))
    {
        case 7: case 2: case 9: case 4: case 11: case 6: return true;    // G D A E B F#
        default: return false;                                            // C F Bb Eb Ab Db
    }
}

namespace
{
    juce::String chordSuffix (const Chord& c, bool withSeventh)
    {
        if (c.isDiminished()) return withSeventh ? (c.seventh() == 10 ? "m7b5" : "dim7") : "dim";
        if (! withSeventh) return c.isMinor() ? "m" : (c.fifth() == 8 ? "aug" : "");
        if (c.isMinor()) return c.seventh() == 11 ? "m(maj7)" : "m7";
        return c.seventh() == 11 ? "maj7" : "7";
    }
}

juce::String Chord::name (bool withSeventh) const
{
    // Without a key: sharps for the sharp-leaning roots (F#, C#), flats elsewhere (Bb, Eb, Ab).
    return juce::String ((root == 6 || root == 1) ? sharpNames[root] : flatNames[root]) + chordSuffix (*this, withSeventh);
}

juce::String Chord::nameIn (int key, Scale s, bool withSeventh) const
{
    return juce::String ((usesSharps (key, s) ? sharpNames : flatNames)[root]) + chordSuffix (*this, withSeventh);
}

juce::String Chord::roman (int key, Scale s) const
{
    static const char* const numerals[] { "I", "II", "III", "IV", "V", "VI", "VII" };
    const auto& info = scaleInfo (scaleInfo (s).chordParent);
    const int rel = pc (root - key);
    int deg = -1;
    juce::String prefix;
    for (int i = 0; i < 7; ++i)
        if (info.steps[(size_t) i] == rel) deg = i;
    if (deg < 0)
    {
        // Borrowed: name it against the major scale (bVI, bVII, #IV...).
        static const int majorSteps[] { 0, 2, 4, 5, 7, 9, 11 };
        for (int i = 0; i < 7; ++i)
        {
            if (majorSteps[i] - 1 == rel) { deg = i; prefix = "b"; break; }
            if (majorSteps[i] + 1 == rel) { deg = i; prefix = "#"; }
        }
        if (deg < 0) deg = 0;
    }
    juce::String r = numerals[deg];
    if (isMinor()) r = r.toLowerCase();
    return prefix + r + (isDiminished() ? juce::String::fromUTF8 ("\xc2\xb0") : juce::String());
}

uint16_t Chord::pitchClassMask() const noexcept
{
    uint16_t m = 0;
    for (int t = 0; t < 3; ++t) m |= (uint16_t) (1u << pc (root + tones[(size_t) t]));
    return m;
}

int voice (const Chord& c, Voicing v, int baseNote, const int* previous, int previousCount, int* out, int maxOut) noexcept
{
    // Root placed at the pitch class nearest to (at or below) baseNote.
    int root = baseNote - pc (baseNote - c.root);
    if (baseNote - root > 6) root += 12;

    int notes[8];
    int n = 0;
    bool allowLeading = true;
    auto add = [&] (int semis) { if (n < 8) notes[n++] = root + semis; };
    switch (v)
    {
        case Voicing::Triad:    add (0); add (c.third()); add (c.fifth()); break;
        case Voicing::Seventh:  add (0); add (c.third()); add (c.fifth()); add (c.seventh()); break;
        case Voicing::Ninth:    add (0); add (c.third()); add (c.seventh()); add (c.tones[4]); break;
        case Voicing::Sus:
        {
            // sus4 when the scale's 4th above the root is perfect, else sus2 when its 2nd is a whole
            // tone; a diminished chord (no sus shape in key) stays a triad.
            add (0);
            add (c.isDiminished() ? c.third() : (c.tones[5] == 17 ? 5 : (c.tones[4] == 14 ? 2 : c.third())));
            add (c.fifth());
            break;
        }
        case Voicing::Power:    add (0); add (7); add (12); allowLeading = false; break;
        case Voicing::Stab:     add (0); add (c.fifth()); add (12); add (c.third() + 12); allowLeading = false; break;
        case Voicing::DeepHouse:add (0); add (c.fifth()); add (c.seventh()); add (c.tones[4]); add (c.third() + 12); allowLeading = false; break;
        case Voicing::Spread:   add (-12); add (c.fifth()); add (c.third() + 12); allowLeading = false; break;
        case Voicing::Count:    break;
    }

    if (allowLeading && previous != nullptr && previousCount > 0)
    {
        // Try every inversion in three registers; keep the one with the least total movement.
        int best[8], bestCost = 1 << 30;
        int prevSorted[16];
        const int pn = std::min (previousCount, 16);
        std::copy (previous, previous + pn, prevSorted);
        std::sort (prevSorted, prevSorted + pn);
        for (int inv = 0; inv < n; ++inv)
            for (int shift = -12; shift <= 12; shift += 12)
            {
                int cand[8];
                for (int i = 0; i < n; ++i) cand[i] = notes[i] + (i < inv ? 12 : 0) + shift;
                std::sort (cand, cand + n);
                if (cand[0] < baseNote - 9 || cand[n - 1] > baseNote + 21) continue;   // stay in register
                int cost = 0;
                for (int i = 0; i < n; ++i)
                    cost += std::abs (cand[i] - prevSorted[std::min (i, pn - 1)]);
                if (cost < bestCost) { bestCost = cost; std::copy (cand, cand + n, best); }
            }
        if (bestCost < (1 << 30))
            std::copy (best, best + n, notes);
    }

    std::sort (notes, notes + n);
    const int count = std::min (n, maxOut);
    for (int i = 0; i < count; ++i) out[i] = juce::jlimit (0, 127, notes[i]);
    return count;
}

juce::String noteName (int pitchClass)
{
    return sharpNames[pc (pitchClass)];
}

bool parseKey (const juce::String& text, int& key, Scale& scale)
{
    const auto original = text.replace (",", " ").replace (".", " ").replace ("!", " ").replace ("?", " ");
    const auto t = " " + original.toLowerCase() + " ";
    const juce::StringArray originalWords = juce::StringArray::fromTokens (original, " ", "");
    static const std::pair<const char*, Scale> modes[] {
        { "harmonic minor", Scale::HarmonicMinor }, { "pentatonic minor", Scale::PentMinor }, { "minor pentatonic", Scale::PentMinor },
        { "pentatonic major", Scale::PentMajor }, { "major pentatonic", Scale::PentMajor }, { "pentatonic", Scale::PentMinor },
        { "dorian", Scale::Dorian }, { "phrygian", Scale::Phrygian }, { "mixolydian", Scale::Mixolydian }, { "lydian", Scale::Lydian },
        { "minor", Scale::Minor }, { "menor", Scale::Minor }, { "major", Scale::Major }, { "mayor", Scale::Major },
    };

    // "<note>[#/b] [mode]" or "<note>m" anywhere in the text, e.g. "in f# minor", "Am", "key of Eb",
    // "F sharp minor", and Spanish solfege: "en la menor", "fa# menor", "sol mayor".
    const juce::StringArray words = juce::StringArray::fromTokens (t, " ", "");
    static const char letters[] = "cdefgab";
    static const int letterPc[] { 0, 2, 4, 5, 7, 9, 11 };
    static const std::pair<const char*, int> solfege[] { { "sol", 7 }, { "do", 0 }, { "re", 2 }, { "mi", 4 }, { "fa", 5 }, { "la", 9 }, { "si", 11 } };
    static const char* const soundWords[] { "bell", "bells", "bass", "synth", "lead", "pad", "pads", "keys", "pluck", "plucks", "stab",
                                            "piano", "sound", "sounds", "patch", "growl", "brass", "organ", "e-piano", "epiano", "tine" };
    for (int w = 0; w < words.size(); ++w)
    {
        const auto word = words[w];
        if (word.isEmpty() || word.length() > 5) continue;

        int k = -1;
        bool isSolfege = false;
        juce::String rest;
        for (const auto& [name, notePc] : solfege)
        {
            const juce::String n (name);
            if (word.startsWith (n) && (word.length() == n.length() || word.substring (n.length()) == "#" || word.substring (n.length()) == "b"))
            {
                k = notePc;
                rest = word.substring (n.length());
                isSolfege = true;
                break;
            }
        }
        if (k < 0)
        {
            if (word.length() > 4) continue;
            const int li = juce::String (letters).indexOfChar (word[0]);
            if (li < 0) continue;
            k = letterPc[li];
            rest = word.substring (1);
        }
        if (rest.startsWith ("#")) { ++k; rest = rest.substring (1); }
        else if (rest.startsWith ("b") && (isSolfege || (rest.length() <= 2 && rest != "b"))) { --k; rest = rest.substring (1); }
        else if (rest == "b" && word.length() == 2) { --k; rest = ""; }

        // Spelled-out accidentals: "f sharp minor", "e flat", "fa sostenido menor".
        int next = w + 1;
        if (rest.isEmpty() && next < words.size())
        {
            const auto acc = words[next];
            if (acc == "sharp" || acc == "sostenido") { ++k; ++next; }
            else if (acc == "flat" || acc == "bemol") { --k; ++next; }
        }
        const auto prev = w > 0 ? words[w - 1] : juce::String();
        const auto following = words.joinIntoString (" ", next, 2);
        const auto nextWord = next < words.size() ? words[next] : juce::String();

        bool isKeyWord = false;
        Scale sc = Scale::Major;
        for (const auto& [m, s] : modes)
            if (rest.isEmpty() && following.startsWith (m)) { sc = s; isKeyWord = true; break; }

        if (! isKeyWord && ! isSolfege && (rest == "m" || rest == "min"))
        {
            // "am" only as "Am" (not "I am ..."); "fm" / "dm" only as "Fm" / "Dm" and not before a sound
            // word ("fm bells" is FM synthesis).
            const bool englishAm = word == "am" && ! originalWords.contains ("Am", false);
            const bool fmSynthesis = (word == "fm" || word == "dm")
                                  && (! originalWords.contains (word == "fm" ? "Fm" : "Dm", false)
                                      || std::any_of (std::begin (soundWords), std::end (soundWords), [&] (const char* sw) { return nextWord == sw; }));
            if (! englishAm && ! fmSynthesis) { sc = Scale::Minor; isKeyWord = true; }
        }
        else if (! isKeyWord && ! isSolfege && rest.isEmpty())
        {
            // A bare letter only counts next to "key"/"in" (or followed by a mode word, handled above).
            if ((prev == "in" || prev == "of" || prev == "key" || prev == "en") && word.length() <= 2 && word != "a" && next == w + 1)
                isKeyWord = true;
            if ((prev == "in" || prev == "of" || prev == "key") && next > w + 1)
                isKeyWord = true;                           // "in f sharp", "key of b flat"
        }
        if (isKeyWord)
        {
            key = ((k % 12) + 12) % 12;
            scale = sc;
            return true;
        }
    }
    return false;
}

} // namespace vf::theory
