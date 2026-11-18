#include <juce_core/juce_core.h>
#include <set>
#include "theory/Theory.h"
#include "theory/ChordSuggester.h"

using namespace vf::theory;

class TheoryTests final : public juce::UnitTest
{
public:
    TheoryTests() : juce::UnitTest ("Music theory", "M5") {}

    void runTest() override
    {
        beginTest ("scales: membership and snapping (ties go down)");
        expect (inScale (60, 0, Scale::Major) && ! inScale (61, 0, Scale::Major));
        expectEquals (snapToScale (61, 0, Scale::Major), 60);
        expectEquals (snapToScale (66, 0, Scale::Major), 65);          // F# -> F
        expectEquals (snapToScale (68, 9, Scale::Minor), 67);          // G# in A minor -> G
        expectEquals (snapToScale (68, 9, Scale::HarmonicMinor), 68);  // G# belongs to A harmonic minor
        expectEquals (snapToScale (63, 9, Scale::PentMinor), 62);      // D# -> D in A minor pentatonic
        expectEquals (degreeOf (57, 9, Scale::Minor), 0);
        expectEquals (degreeOf (65, 9, Scale::Minor), 5);
        expectEquals (degreeOf (61, 0, Scale::Major), -1);

        beginTest ("diatonic chords: C major and A minor");
        expectEquals (diatonicChord (0, Scale::Major, 0).name(), juce::String ("C"));
        expectEquals (diatonicChord (0, Scale::Major, 1).name(), juce::String ("Dm"));
        expectEquals (diatonicChord (0, Scale::Major, 4).name (true), juce::String ("G7"));
        expectEquals (diatonicChord (0, Scale::Major, 3).name (true), juce::String ("Fmaj7"));
        expectEquals (diatonicChord (0, Scale::Major, 6).name(), juce::String ("Bdim"));
        expectEquals (diatonicChord (9, Scale::Minor, 0).name(), juce::String ("Am"));
        expectEquals (diatonicChord (9, Scale::Minor, 5).name(), juce::String ("F"));
        expectEquals (diatonicChord (9, Scale::Minor, 6).name(), juce::String ("G"));
        expectEquals (diatonicChord (9, Scale::Minor, 0).roman (9, Scale::Minor), juce::String ("i"));
        expectEquals (diatonicChord (9, Scale::Minor, 5).roman (9, Scale::Minor), juce::String ("VI"));
        expectEquals (makeChord (8, false).roman (0, Scale::Major), juce::String ("bVI"));      // Ab in C
        expectEquals (diatonicChord (6, Scale::Minor, 0).name(), juce::String ("F#m"));
        expectEquals (diatonicChord (10, Scale::Major, 0).name(), juce::String ("Bb"));
        // Pentatonic scales borrow their parent's chords.
        expectEquals (diatonicChord (9, Scale::PentMinor, 3).name(), juce::String ("Dm"));

        beginTest ("chord-track slots hold borrowed chords; black keys play them in White Keys mode");
        {
            // In-key chords stay degrees (older sets keep working); borrowed ones round-trip exactly.
            for (int d = 0; d < 7; ++d)
                expectEquals (slotFor (diatonicChord (9, Scale::Minor, d), 9, Scale::Minor), d);
            const auto majorV = makeChord (4, false);                          // E major in A minor
            const int v = slotFor (majorV, 9, Scale::Minor);
            expect (v >= kChromaticSlot);
            const auto back = slotChord (9, Scale::Minor, v);
            expect (back.root == 4 && ! back.isMinor(), back.name());
            expect (back.seventh() == 10, "a borrowed V is a dominant 7th (E7, not Emaj7)");
            expect (slotChord (0, Scale::Major, slotFor (makeChord (8, false), 0, Scale::Major)).name() == "Ab", "bVI in C");

            // A minor: C# = E (V), D# = D (IV), F# = Bb (bII), G# = A (I), A# = B (II).
            const char* aMinor[] { "E", "D", "Bb", "A", "B" };
            for (int b = 0; b < 5; ++b) expectEquals (blackKeyChord (9, Scale::Minor, b).name(), juce::String (aMinor[b]));
            // C major: C# = Fm (iv), D# = Ab (bVI), F# = Bb (bVII), G# = Eb (bIII), A# = D (II).
            const char* cMajor[] { "Fm", "Ab", "Bb", "Eb", "D" };
            for (int b = 0; b < 5; ++b) expectEquals (blackKeyChord (0, Scale::Major, b).name(), juce::String (cMajor[b]));
            expectEquals (blackKeyChord (9, Scale::Minor, 0).roman (9, Scale::Minor), juce::String ("V"));
        }

        beginTest ("key parsing: spelled accidentals, FM synthesis, Spanish solfege (review m3)");
        {
            auto parsed = [] (const char* text, int& k, Scale& sc) { return parseKey (text, k, sc); };
            int k = -1;
            Scale sc = Scale::Major;
            expect (parsed ("dark techno in F sharp minor", k, sc) && k == 6 && sc == Scale::Minor);
            expect (parsed ("key of b flat", k, sc) && k == 10 && sc == Scale::Major);
            expect (parsed ("e flat major chords", k, sc) && k == 3 && sc == Scale::Major);
            expect (! parsed ("glassy fm bells", k, sc), "fm bells = FM synthesis");
            expect (! parsed ("fm bass with grit", k, sc));
            expect (parsed ("Fm chords for a sad song", k, sc) && k == 5 && sc == Scale::Minor);
            expect (parsed ("reggaeton oscuro en la menor", k, sc) && k == 9 && sc == Scale::Minor);
            expect (parsed ("acordes en fa# menor", k, sc) && k == 6 && sc == Scale::Minor);
            expect (parsed ("Do menor", k, sc) && k == 0 && sc == Scale::Minor);
            expect (parsed ("sol mayor feliz", k, sc) && k == 7 && sc == Scale::Major);
            expect (parsed ("si bemol mayor", k, sc) && k == 10 && sc == Scale::Major);
            expect (! parsed ("mi cancion favorita", k, sc), "'mi' = my");
            expect (! parsed ("si la noche", k, sc), "'si' / 'la' as words");
            expect (! parsed ("I am happy", k, sc));
        }

        beginTest ("sus shapes follow the scale, names follow the key signature (review m2, m4)");
        {
            int out[8];
            auto pcsOf = [&] (const Chord& c)
            {
                const int n = voice (c, Voicing::Sus, 60, nullptr, 0, out, 8);
                std::set<int> p;
                for (int i = 0; i < n; ++i) p.insert (out[i] % 12);
                return p;
            };
            expect (pcsOf (diatonicChord (0, Scale::Major, 0)) == std::set<int> { 0, 5, 7 }, "Csus4 (F is a perfect 4th)");
            expect (pcsOf (diatonicChord (0, Scale::Major, 3)) == std::set<int> { 5, 7, 0 }, "F in C: sus2 (B natural is not a perfect 4th)");
            expect (pcsOf (diatonicChord (0, Scale::Major, 6)) == std::set<int> { 11, 2, 5 }, "Bdim stays a triad");

            expectEquals (diatonicChord (11, Scale::Major, 2).nameIn (11, Scale::Major), juce::String ("D#m"));   // B major
            expectEquals (diatonicChord (6, Scale::Major, 5).nameIn (6, Scale::Major), juce::String ("D#m"));    // F# major (was "Ebm")
            expectEquals (diatonicChord (5, Scale::Minor, 5).nameIn (5, Scale::Minor), juce::String ("Db"));     // F minor
            expectEquals (diatonicChord (4, Scale::Minor, 4).nameIn (4, Scale::Minor), juce::String ("Bm"));     // E minor
            expect (usesSharps (9, Scale::Minor) == false && usesSharps (4, Scale::Minor) && usesSharps (2, Scale::Dorian) == false);
        }

        beginTest ("voicings");
        {
            int out[8];
            const auto am = diatonicChord (9, Scale::Minor, 0);
            int n = voice (am, Voicing::Triad, 57, nullptr, 0, out, 8);
            expect (n == 3 && out[0] == 57 && out[1] == 60 && out[2] == 64);
            n = voice (am, Voicing::Seventh, 57, nullptr, 0, out, 8);
            expect (n == 4 && out[3] == 67);
            n = voice (am, Voicing::Power, 57, nullptr, 0, out, 8);
            expect (n == 3 && out[0] == 57 && out[1] == 64 && out[2] == 69);
            n = voice (am, Voicing::Stab, 57, nullptr, 0, out, 8);
            expect (n == 4 && out[2] == 69 && out[3] == 72);
            n = voice (am, Voicing::DeepHouse, 57, nullptr, 0, out, 8);
            expect (n == 5, "A C E G B stack");
            n = voice (am, Voicing::Spread, 57, nullptr, 0, out, 8);
            expect (n == 3 && out[0] == 45);
            n = voice (am, Voicing::Sus, 57, nullptr, 0, out, 8);
            expect (n == 3 && out[1] == 62, "Asus4");
            n = voice (diatonicChord (0, Scale::Major, 4), Voicing::Ninth, 55, nullptr, 0, out, 8);
            expect (n == 4 && out[3] == 55 + 14, "G9 has the 9th on top");
        }

        beginTest ("voice leading picks the smallest movement");
        {
            int prev[3] { 60, 64, 67 };        // C major
            int out[8];
            const int n = voice (diatonicChord (0, Scale::Major, 3), Voicing::Triad, 60, prev, 3, out, 8);  // F
            expect (n == 3 && out[0] == 60 && out[1] == 65 && out[2] == 69, "C F A (2nd inversion)");
            const int m = voice (diatonicChord (0, Scale::Major, 4), Voicing::Triad, 60, prev, 3, out, 8);  // G
            expect (m == 3 && out[0] == 59 && out[1] == 62 && out[2] == 67, "B D G (1st inversion)");
        }

        beginTest ("chord recognition from played notes");
        {
            Chord c;
            expect (identifyChord ((1 << 9) | (1 << 0) | (1 << 4), 57, c) && c.name() == "Am");
            expect (identifyChord ((1 << 5) | (1 << 9) | (1 << 0), 53, c) && c.name() == "F");
            expect (identifyChord ((1 << 7) | (1 << 11) | (1 << 2) | (1 << 5), 55, c) && c.root == 7, "G7 -> G");
            expect (! identifyChord ((1 << 0) | (1 << 1), 60, c) || c.root == 0);
        }

        beginTest ("next-chord guide: after Am in A minor, F and G / Em are near the top, with tags");
        {
            const auto am = diatonicChord (9, Scale::Minor, 0);
            const auto s = suggestNext (9, Scale::Minor, { am }, vf::Genre::Generic, 5);
            expectEquals ((int) s.size(), 5);
            juce::StringArray names;
            for (auto& x : s) { names.add (x.name); expect (! x.tags.isEmpty(), x.name + " has tags"); }
            logMessage ("after Am: " + names.joinIntoString (", "));
            expect (names.contains ("F"));
            expect (names.contains ("G") || names.contains ("Em"));
            expect (! names.contains ("Am") || names.indexOf ("Am") > 2, "staying put is not a top idea");

            // Reggaeton: after Am -> F the classic next moves are C (i-VI-III-VII) or G (i-VI-VII).
            const auto f = diatonicChord (9, Scale::Minor, 5);
            const auto r = suggestNext (9, Scale::Minor, { am, f }, vf::Genre::Reggaeton, 3);
            expect (r.front().name == "C" || r.front().name == "G", r.front().name);
            expect (r.front().tags.contains ("classic reggaeton move"));

            // In major, a G (V) resolves home.
            const auto g = diatonicChord (0, Scale::Major, 4);
            const auto home = suggestNext (0, Scale::Major, { g }, vf::Genre::Generic, 3);
            expectEquals (home.front().name, juce::String ("C"));
            expect (home.front().tags.contains ("resolve"));
        }

        beginTest ("progression templates stay in the key");
        {
            const auto p = progressionFor (9, Scale::Minor, vf::Genre::Reggaeton, 4, 1);
            expectEquals ((int) p.size(), 4);
            for (const auto& c : p)
                for (int t = 0; t < 3; ++t)
                    expect (inScale (c.root + c.tones[(size_t) t], 9, Scale::Minor), c.name() + " is diatonic");
            // Minor-mode template in a major key uses the relative minor (same notes).
            const auto m = progressionFor (0, Scale::Major, vf::Genre::Reggaeton, 4, 1);
            expectEquals (m.front().name(), juce::String ("Am"));
        }

        beginTest ("key parsing from descriptions");
        {
            int key = -1;
            Scale sc = Scale::Major;
            expect (parseKey ("dark reggaeton in F# minor", key, sc) && key == 6 && sc == Scale::Minor);
            expect (parseKey ("melodic techno in Am", key, sc) && key == 9 && sc == Scale::Minor);
            expect (parseKey ("C dorian groove", key, sc) && key == 0 && sc == Scale::Dorian);
            expect (parseKey ("house chords in the key of Eb", key, sc) && key == 3 && sc == Scale::Major);
            expect (parseKey ("bb minor trap", key, sc) && key == 10 && sc == Scale::Minor);
            expect (parseKey ("en la menor", key, sc) == false || sc == Scale::Minor);
            expect (! parseKey ("I am making a dark track", key, sc));
            expect (! parseKey ("a big room drop", key, sc));
            expect (parseKey ("a minor", key, sc) && key == 9 && sc == Scale::Minor);
        }
    }
};

static TheoryTests theoryTests;
