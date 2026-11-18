// AL-06: pattern language. Acceptance: 50 grammar cases including errors; a compiled line plays sample-accurately
// against the host grid.
#include "TestHelpers.h"
#include "theory/DrumMachine.h"
#include "theory/MidiExport.h"
#include "theory/MiniNotation.h"
#include "theory/Pattern.h"

using namespace vf;
using namespace vf::vibe;

namespace
{
    // "beat:voice" for every hit of a line, rounded to 1/1000 beat (voice -1 = the line's own row).
    juce::String hitsOf (const CompiledLine& line)
    {
        juce::StringArray out;
        for (int i = 0; i < line.count; ++i)
        {
            const auto& h = line.hits[(size_t) i];
            out.add (juce::String (std::round (h.beat * 1000.0) / 1000.0) + ":" + juce::String ((int) h.voice));
        }
        return out.joinIntoString (" ");
    }
}

class PatternLanguageTests final : public juce::UnitTest
{
public:
    PatternLanguageTests() : juce::UnitTest ("Pattern language (AL-06)", "Prismatic") {}

    void runTest() override
    {
        int cases = 0;
        auto ok = [&] (const char* text, const juce::String& expectedHits, int cycles = 1)
        {
            ++cases;
            const auto r = compileLine (text);
            expect (r.ok, juce::String (text) + ": " + r.error + " (col " + juce::String (r.column) + ")");
            if (! r.ok) return;
            expectEquals (hitsOf (r.line), expectedHits, text);
            expectEquals (r.line.cycles, cycles, juce::String (text) + ": cycles");
        };
        auto error = [&] (const char* text, int column, const char* about)
        {
            ++cases;
            const auto r = compileLine (text);
            expect (! r.ok, juce::String (text) + " should fail");
            expectEquals (r.column, column, juce::String (text) + ": column (" + r.error + ")");
            expect (r.error.containsIgnoreCase (about), juce::String (text) + ": \"" + r.error + "\" should mention " + about);
        };

        beginTest ("sequences, rests, subdivision (one cycle = one bar of 4 beats)");
        ok ("kick", "0:0");
        ok ("kick snare", "0:0 2:1");
        ok ("kick ~ snare ~", "0:0 2:1");
        ok ("kick ~ [~ kick] ~", "0:0 2.5:0");
        ok ("[kick snare] hat", "0:0 1:1 2:3");
        ok ("bd sd cp hh oh rim", "0:0 0.667:1 1.333:2 2:3 2.667:4 3.333:5");
        ok ("  kick   snare  ", "0:0 2:1");
        ok ("[[kick ~] snare]", "0:0 2:1");
        ok ("~ ~ ~ hat", "3:3");
        ok ("perc", "0:5");

        beginTest ("repeat, slow, Euclid, half the time, velocity");
        ok ("hat*4", "0:3 1:3 2:3 3:3");
        ok ("hat*3", "0:3 1.333:3 2.667:3");
        ok ("kick*2 snare", "0:0 1:0 2:1");
        ok ("[kick snare]*2", "0:0 1:1 2:0 3:1");
        ok ("kick/2", "0:0", 2);
        ok ("[kick snare]/2", "0:0 4:1", 2);
        ok ("rim(3,8)", "0:5 1.5:5 3:5");
        ok ("rim(3,8,2)", "0.5:5 2:5 3:5");          // x..x..x. rotated left by 2: .x..x.x.
        ok ("kick(4,16)", "0:0 1:0 2:0 3:0");
        ok ("hat(5,8)", "0:3 1:3 1.5:3 2.5:3 3:3");  // x.xx.xx. (cinquillo)
        {
            ++cases;
            const auto r = compileLine ("hat? snare:60");
            expect (r.ok && r.line.count == 2);
            if (r.ok && r.line.count == 2)
            {
                expect (std::abs (r.line.hits[0].probability - 0.5f) < 1.0e-6f && r.line.hits[0].velocity == 100);
                expect (std::abs (r.line.hits[1].probability - 1.0f) < 1.0e-6f && r.line.hits[1].velocity == 60);
            }
        }
        ok ("hat*2?", "0:3 2:3");
        ok ("kick:127*2", "0:0 2:0");

        beginTest ("alternation and polymeter");
        ok ("<snare clap>", "0:1 4:2", 2);
        ok ("kick <snare clap>", "0:0 2:1 4:0 6:2", 2);
        ok ("<kick snare hat>", "0:0 4:1 8:3", 3);
        ok ("<[kick kick] snare>", "0:0 2:0 4:1", 2);
        ok ("{kick snare hat}%4", "0:0 1:1 2:3 3:0 4:1 5:3 6:0 7:1 8:3 9:0 10:1 11:3", 3);
        ok ("{kick snare}%4", "0:0 1:1 2:0 3:1");
        ok ("<kick <snare clap>>", "0:0 4:1 8:0 12:2", 4);

        beginTest ("notes and numbers are hits of the line's own row");
        {
            ++cases;
            const auto r = compileLine ("c4 eb3 f#2 36 c-1 127");
            expect (r.ok && r.line.count == 6, r.error);
            if (r.ok && r.line.count == 6)
            {
                const int notes[] { 60, 51, 42, 36, 0, 127 };
                for (int i = 0; i < 6; ++i)
                    expect (r.line.hits[(size_t) i].note == notes[i] && r.line.hits[(size_t) i].voice == -1, juce::String (i));
            }
        }
        ok ("bb3 a0", "0:-1 2:-1");
        ok ("", "", 0);

        beginTest ("errors show what is wrong and where");
        error ("kick [snare", 12, "missing");
        error ("kick snare]", 11, "closes nothing");
        error ("kick <snare", 12, "missing");
        error ("{kick snare}", 13, "%steps");
        error ("{kick snare}%", 14, "number");
        error ("kick*", 6, "number");
        error ("kick*0", 6, "1..16");
        error ("kick/17", 6, "1..16");
        error ("rim(3)", 6, "comma");
        error ("rim(3,8", 8, "missing");
        error ("rim(9,8)", 9, "more hits");
        error ("kick:0", 6, "1..127");
        error ("kick:200", 6, "1..127");
        error ("snare boom", 7, "unknown word");
        error ("kick, snare", 5, "unexpected");
        error ("[]", 1, "empty");
        error ("<>", 1, "empty");
        error ("128", 1, "0..127");
        error ("kick/16 <kick snare hat>/16", 1, "more than 16 bars");
        expect (cases >= 50, juce::String (cases) + " cases");

        beginTest ("limits: nested repeats, deep brackets and long text are refused quickly (review 2026-10-06 I3)");
        {
            for (const char* text : { "[[[[[[kick*16/2]*16/2]*16/2]*16/2]*16/2]*16/2]*16/2",
                                      "[[[[[[[[kick*16/2]*16/2]*16/2]*16/2]*16/2]*16/2]*16/2]*16/2]*16/2",
                                      "[[[[[[~*16]*16]*16]*16]*16]*16]*16" })
            {
                const auto started = juce::Time::getMillisecondCounterHiRes();
                const auto r = compileLine (text);
                const double took = juce::Time::getMillisecondCounterHiRes() - started;
                expect (! r.ok && r.error.containsIgnoreCase ("too many"), juce::String (text) + ": " + r.error);
                expect (took < 100.0, juce::String (text) + ": " + juce::String (took, 1) + " ms");
            }
            const auto deep = compileLine (juce::String::repeatedString ("[", 13) + "kick" + juce::String::repeatedString ("]", 13));
            expect (! deep.ok && deep.error.contains ("12") && deep.column == 13, deep.error + " col " + juce::String (deep.column));
            expect (compileLine (juce::String::repeatedString ("[", 12) + "kick" + juce::String::repeatedString ("]", 12)).ok);
            const auto pasted = compileLine (juce::String::repeatedString ("[", 100000));
            expect (! pasted.ok);
            const auto longText = compileLine (juce::String::repeatedString ("kick ", 60), 1);     // grammar 1: 256 characters
            expect (! longText.ok && longText.column == kLineMaxChars + 1, longText.error);
            expect (compileLine (juce::String::repeatedString ("kick ", 60)).ok);                // grammar 2 (SEQ-4): 1024
            const auto longer = compileLine (juce::String::repeatedString ("kick ", 210));
            expect (! longer.ok && longer.column == kLineMaxChars2 + 1, longer.error);
            expect (compileLine ("hat*16 [kick snare]*4 <rim(3,8) clap(5,8,2)>").ok);
        }

        beginTest ("a compiled line plays sample-accurately against the host grid (and a new style keeps it)");
        {
            DrumLane lane;
            lane.enabled = true;
            lane.vel[3].fill (0);
            lane.vel[0][0] = 100;                              // the kick's grid hit: replaced by its line
            const auto compiled = compileLine ("kick*3 [~ snare]");
            expect (compiled.ok);
            lane.lineText[0] = "kick*3 [~ snare]";
            lane.lines[0] = compiled.line;
            // 120 BPM, 48 kHz: a bar = 96000 samples. kick at 0, 1/6, 2/6 bar; snare at 3/4 bar. Odd blocks.
            DrumMachine dm;
            dm.prepare (48000.0);
            Transport t;
            t.sampleRate = 48000.0;
            t.bpm = 120.0;
            t.playing = true;
            EventList midi;
            std::vector<std::pair<int64_t, int>> hits;
            for (int pos = 0; pos < 2 * 96000; pos += 333)
            {
                t.ppqAtStart = pos / t.samplesPerBeat();
                midi.clear();
                dm.process (lane, 0.0f, t, std::min (333, 2 * 96000 - pos), true, midi);
                for (int i = 0; i < dm.numHits(); ++i)
                    hits.push_back ({ pos + dm.hit (i).sample, (int) dm.hit (i).voice });
            }
            const std::vector<std::pair<int64_t, int>> expected { { 0, 0 }, { 16000, 0 }, { 32000, 0 }, { 72000, 1 },
                                                                  { 96000, 0 }, { 112000, 0 }, { 128000, 0 }, { 168000, 1 } };
            expect (hits == expected, [&] { juce::String s; for (auto& [at, v] : hits) s << at << ":" << v << " "; return s; }());
            // Line hits, grid hits and rolls of two rows in one block reach the kit in time order (review 2026-10-06 I1).
            {
                DrumLane mixed = lane;
                mixed.vel[3].fill (0);
                for (int k = 0; k < 16; ++k) mixed.vel[3][(size_t) k] = 90;            // hats on every 16th
                mixed.roll[3][2] = 4;
                mixed.vel[1][2] = 90;
                mixed.roll[1][2] = 3;                                                  // two rows rolling in one step
                vibe::Groove late;
                late.length = 16;
                late.offsetMs.fill (10.0f);
                for (int block : { 512, 1024, 2048 })
                {
                    DrumMachine order;
                    order.prepare (48000.0);
                    bool sorted = true;
                    int count = 0;
                    for (int pos = 0; pos < 96000; pos += block)
                    {
                        t.ppqAtStart = pos / t.samplesPerBeat();
                        midi.clear();
                        order.process (mixed, 0.5f, t, std::min (block, 96000 - pos), true, midi, late);
                        for (int i = 1; i < order.numHits(); ++i)
                            sorted = sorted && order.hit (i).sample >= order.hit (i - 1).sample;
                        count += order.numHits();
                    }
                    expect (sorted && count > 20, "block " + juce::String (block) + ": " + juce::String (count) + " hits");
                }
            }
            // The MIDI clip has the same hits.
            const auto clip = midiexport::renderDrumClip (lane, 1);
            expectEquals ((int) clip.size(), 4);
            // A new drum style keeps the user's lines; the set keeps them as text.
            expect (makeDrumStyle (5, lane).lines[0] == lane.lines[0]);
            Sequencer s;
            s.drums = lane;
            const auto back = sequencerFromXml (*toXml (s));
            expect (back.drums.lineText[0] == lane.lineText[0] && back.drums.lines[0] == lane.lines[0]);
        }
    }
};

static PatternLanguageTests patternLanguageTests;
