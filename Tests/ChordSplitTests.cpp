// AL-04: chord splitter ("Vibe Projection"). Acceptance: 30 chord shapes (triads, 7ths, inversions, two-hand voicings) at
// a 25-key and an 88-key range.
#include "TestHelpers.h"
#include "theory/ChordSplit.h"
#include "theory/MidiExport.h"
#include "theory/Pattern.h"
#include "theory/VibeEngine.h"
#include <map>
#include <set>

using namespace vf;
using namespace vf::theory;

namespace
{
    struct Shape { const char* name; std::vector<int> notes; };

    // C3 = 48, C4 = 60.
    const std::vector<Shape>& shapes()
    {
        static const std::vector<Shape> s {
            { "C major", { 60, 64, 67 } },          { "C major 1st inv", { 64, 67, 72 } },   { "C major 2nd inv", { 67, 72, 76 } },
            { "A minor", { 57, 60, 64 } },          { "A minor 1st inv", { 60, 64, 69 } },   { "A minor 2nd inv", { 64, 69, 72 } },
            { "B dim", { 59, 62, 65 } },            { "C aug", { 60, 64, 68 } },             { "D sus2", { 62, 64, 69 } },
            { "G sus4", { 55, 60, 62 } },           { "C maj7", { 60, 64, 67, 71 } },        { "D m7", { 62, 65, 69, 72 } },
            { "G 7", { 55, 59, 62, 65 } },          { "B m7b5", { 59, 62, 65, 69 } },        { "C dim7", { 60, 63, 66, 69 } },
            { "F maj7 3rd inv", { 64, 65, 69, 72 } }, { "E m7 1st inv", { 55, 59, 62, 64 } }, { "C add9", { 60, 62, 64, 67 } },
            { "A 6", { 57, 61, 64, 66 } },          { "C 9 spread", { 48, 64, 70, 74 } },
            { "two hands: C3 + C maj", { 36, 60, 64, 67 } },              { "two hands: bass, chord, lead", { 36, 60, 64, 67, 84 } },
            { "lead far above A m", { 45, 57, 60, 64, 81 } },             { "lead close above (no lead)", { 48, 60, 64, 67, 72 } },
            { "wide shell: C E B", { 48, 64, 71 } },                      { "dyad: fifth", { 48, 55 } },
            { "single note", { 52 } },                                    { "cluster", { 60, 61, 62, 63 } },
            { "octaves only", { 48, 60, 72 } },                           { "bass + dyad + lead", { 40, 59, 62, 88 } },
        };
        return s;
    }

    std::set<int> pcsOf (const int* v, int n) { std::set<int> s; for (int i = 0; i < n; ++i) s.insert (v[i] % 12); return s; }
}

class ChordSplitTests final : public juce::UnitTest
{
public:
    ChordSplitTests() : juce::UnitTest ("Chord splitter (AL-04)", "Prismatic") {}

    void runTest() override
    {
        beginTest ("30 chord shapes at the 25-key and 88-key ranges: bass, lead, a close voicing of the rest inside the range");
        expectEquals ((int) shapes().size(), 30);
        for (const auto range : { SplitRange { 48, 72 }, SplitRange { 36, 96 } })
            for (const auto& shape : shapes())
            {
                const auto& notes = shape.notes;
                const auto r = splitChord (notes.data(), (int) notes.size(), nullptr, 0, range, true);
                const juce::String name = juce::String (shape.name) + " (" + juce::String (range.lo) + "-" + juce::String (range.hi) + ")";
                auto sorted = notes;
                std::sort (sorted.begin(), sorted.end());
                expectEquals (r.bass, sorted.front(), name + ": bass");
                expectEquals (r.sub, sorted.front() - 12, name + ": sub");
                const bool farTop = sorted.size() >= 3 && sorted.back() - sorted[sorted.size() - 2] > 12;
                expectEquals (r.lead, farTop ? sorted.back() : -1, name + ": lead");

                // The chord's classes: the notes between bass and lead, or all of them when fewer than two are left.
                std::set<int> middle;
                for (size_t i = 1; i < sorted.size() - (farTop ? 1 : 0); ++i) middle.insert (sorted[i] % 12);
                const auto expected = middle.size() >= 2 ? middle : pcsOf (sorted.data(), (int) sorted.size());
                expect (pcsOf (r.chord, r.chordCount) == expected, name + ": classes");
                expectEquals (r.chordCount, (int) expected.size(), name);
                // Above the bass always; under the range's top when the room above the bass holds an octave.
                const int lo = std::max (range.lo, r.bass + 1);
                for (int i = 0; i < r.chordCount; ++i)
                {
                    expect (r.chord[i] >= lo, name + ": note " + juce::String (r.chord[i]) + " under the bass or the range");
                    if (range.hi - lo >= 11)
                        expect (r.chord[i] <= range.hi, name + ": note " + juce::String (r.chord[i]) + " over the range");
                    if (i > 0)
                        expect (r.chord[i] > r.chord[i - 1] && r.chord[i] - r.chord[i - 1] < 12, name + ": close, ascending");
                }
                if (r.chordCount > 0)
                    expect (r.chord[r.chordCount - 1] - r.chord[0] < 12, name + ": inside an octave");
            }

        beginTest ("voice leading: each chord moves as little as possible from the last one");
        {
            // C - F - G - C in root position, as held; the chord part keeps common tones and steps by seconds.
            const std::vector<std::vector<int>> progression { { 48, 60, 64, 67 }, { 53, 65, 69, 72 }, { 55, 67, 71, 74 }, { 48, 60, 64, 67 } };
            ChordSplit last;
            int total = 0, rootPosition = 0;
            std::vector<int> previousRoot;
            for (const auto& held : progression)
            {
                const auto r = splitChord (held.data(), (int) held.size(), last.chord, last.chordCount, { 48, 72 }, false);
                if (last.chordCount > 0)
                {
                    for (int i = 0; i < r.chordCount; ++i) total += std::abs (r.chord[i] - last.chord[i]);
                    std::vector<int> root (held.begin() + 1, held.end());
                    for (size_t i = 0; i < root.size(); ++i) rootPosition += std::abs (root[i] - previousRoot[i]);
                }
                previousRoot.assign (held.begin() + 1, held.end());
                last = r;
            }
            expect (total <= 12 && total < rootPosition, juce::String (total) + " semitones moved vs " + juce::String (rootPosition) + " in root position");

            // C major (60 64 67) to F: C-F-A (60 65 69), three semitones, not root position F-A-C (65 69 72).
            const int c[] { 60, 64, 67 }, f[] { 41, 53, 57, 60 };
            const auto r = splitChord (f, 4, c, 3, { 48, 76 }, false);
            expect (r.chordCount == 3 && r.chord[0] == 60 && r.chord[1] == 65 && r.chord[2] == 69,
                    juce::String (r.chord[0]) + " " + juce::String (r.chord[1]) + " " + juce::String (r.chord[2]));
        }

        beginTest ("a range too narrow for the chord keeps it as low as it goes; nothing held splits to nothing");
        {
            const int c7[] { 48, 60, 64, 67, 70 };
            const auto r = splitChord (c7, 5, nullptr, 0, { 60, 66 }, false);
            expect (r.chordCount == 4 && r.chord[0] >= 60, juce::String (r.chord[0]));
            const auto none = splitChord (c7, 0, nullptr, 0, {}, false);
            expect (none.bass < 0 && none.lead < 0 && none.chordCount == 0);
        }

        beginTest ("in the engine: the Bass lane plays the bass and its sub, the Chords lane the voicing");
        {
            VibeEngine::Settings st;
            st.key = 0; st.scale = theory::Scale::Major; st.voicing = theory::Voicing::Seventh; st.gate = 0.5f;
            st.split = true; st.splitSub = true;
            vibe::Sequencer seq;
            seq.lanes[0] = vibe::makeStyle (16);                 // Chord Pump on the Chords lane
            seq.lanes[1] = vibe::makeStyle (16);                 // and on the Bass lane: it plays every note it is given
            seq.lanes[0].numSlots = 4;
            seq.settings[0] = {};
            seq.settings[1] = {};
            for (int l = 2; l < vibe::kLanes; ++l) seq.settings[(size_t) l].enabled = false;
            const auto bass = midiexport::renderClip (st, seq, 4, true, 120.0, midiexport::laneBit (1));
            const auto chords = midiexport::renderClip (st, seq, 4, true, 120.0, midiexport::laneBit (0));
            expect (! bass.empty() && ! chords.empty(), juce::String ((int) bass.size()) + " bass, " + juce::String ((int) chords.size()) + " chord notes");
            std::map<int, std::set<int>> bassByBeat, chordByBeat;
            for (const auto& n : bass) bassByBeat[(int) std::floor (n.start + 1.0e-6)].insert (n.note);
            for (const auto& n : chords) chordByBeat[(int) std::floor (n.start + 1.0e-6)].insert (n.note);
            for (const auto& [beat, notes] : bassByBeat)
            {
                expectEquals ((int) notes.size(), 2, "beat " + juce::String (beat) + ": bass + sub");
                if (notes.size() == 2) expectEquals (*notes.rbegin() - *notes.begin(), 12);
                if (chordByBeat.count (beat) > 0)
                    expect (*notes.rbegin() < *chordByBeat[beat].begin(), "the bass sits under the chord");
            }
            for (const auto& [beat, notes] : chordByBeat)
                expect (*notes.rbegin() - *notes.begin() < 12, "beat " + juce::String (beat) + ": a close voicing");
        }

        beginTest ("the chord track's split puts each chord's root in the bass; Split Sub follows its switch while a chord holds");
        {
            VibeEngine::Settings st;
            st.key = 0; st.scale = theory::Scale::Major; st.voicing = theory::Voicing::Seventh; st.gate = 0.5f;
            st.split = true;
            st.source = VibeEngine::Source::ChordTrack;
            st.on = true;
            st.patternOn = true;
            vibe::Sequencer seq;                                 // the chord track: I vi IV V, a bar each
            seq.lanes[1] = vibe::makeStyle (16);
            seq.settings[1] = {};                                // on (a new set has only the Chords lane on)
            seq.settings[0].enabled = false;
            for (int l = 2; l < vibe::kLanes; ++l) seq.settings[(size_t) l].enabled = false;
            VibeEngine engine;
            engine.prepare (48000.0);
            Transport t;
            t.sampleRate = 48000.0;
            t.bpm = 120.0;
            t.playing = true;
            EventList none, out, midiOut;
            std::map<int, std::set<int>> bassByBar;
            std::vector<std::pair<double, int>> bassOns;
            const int bar = 96000;
            for (int pos = 0; pos < 6 * bar; pos += 512)
            {
                st.splitSub = pos >= 4 * bar + bar / 2;          // switched on halfway through bar 5, its chord held
                t.ppqAtStart = pos / t.samplesPerBeat();
                out.clear();
                midiOut.clear();
                engine.process (none, out, midiOut, st, t, 512, &seq);
                VibeEngine::CapturedNote buf[512];
                for (int n; (n = engine.popCaptured (buf, 512)) > 0;)
                    for (int i = 0; i < n; ++i)
                        if (buf[i].on && buf[i].lane == 1)
                            bassOns.push_back ({ buf[i].ppq, buf[i].note });
            }
            const int roots[] { 0, 9, 5, 7 };
            for (const auto& [ppq, note] : bassOns)
                if (ppq < 16.0 - 1.0e-6)
                    bassByBar[(int) std::floor (ppq / 4.0 + 1.0e-9)].insert (note % 12);
            for (int b = 0; b < 4; ++b)
                expect (bassByBar[b].size() == 1 && *bassByBar[b].begin() == roots[b],
                        "bar " + juce::String (b + 1) + ": the root in the bass");
            std::map<double, std::set<int>> fifthBar;
            for (const auto& [ppq, note] : bassOns)
                if (ppq >= 18.0 + 1.0e-6 && ppq < 20.0 - 1.0e-6) fifthBar[ppq].insert (note);
            bool sub = ! fifthBar.empty();
            for (const auto& [ppq, notes] : fifthBar)
                sub = sub && notes.size() == 2 && *notes.rbegin() - *notes.begin() == 12;
            expect (sub, "Split Sub switched on mid-chord: the sub plays at once");
        }
    }
};

static ChordSplitTests chordSplitTests;
