// SEQ-4: the drum editor on the drum lane (spec 2026-10-14 §4.5). Acceptance: line -> grid conversion keeps the compiled hit
// times of every convertible line; unconvertible lines stay lines; old sets with lines render bit-identically; chips (cells),
// fills and chance covered on the drum lane. Also: the Text view's lines, grammar 2's "?NN%", Capture of the drum lane and
// the tracks column's level and pan.
#include <juce_audio_processors/juce_audio_processors.h>
#include "TestHelpers.h"
#include "SetFixtures.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "theory/DrumEdit.h"
#include "theory/DrumMachine.h"
#include "theory/MidiExport.h"
#include "theory/SeqHistory.h"
#include "ui/Help.h"
#include "ui/VibePage.h"
#include <map>
#include <set>

using namespace vf;
using namespace vf::vibe;

namespace
{
    // Hits as written: (time in millionths of a beat, drum row) -> (velocity it plays at, chance in percent). Two hits at one
    // time on one row count once, the louder (as the grid keeps them).
    using Nominal = std::map<std::pair<int64_t, int>, std::pair<int, int>>;
    void add (Nominal& out, int64_t at, int row, int vel, int chance)
    {
        auto& slot = out[{ at, row }];
        if (vel > slot.first) slot = { vel, chance };
    }

    // What the lane plays over `bars` bars before any dice: grid rows without a line (rolls evenly inside their step, their
    // repeats kRollRepeat as loud, as with no swing or groove), then each line at its exact beats and velocities.
    Nominal nominal (const DrumLane& d, int bars)
    {
        Nominal out;
        const double sb = drumStepBeats (d), end = bars * 4.0;
        const int length = juce::jlimit (1, kMaxSteps, d.length);
        for (int k = 0; (double) k * sb < end - 1.0e-9; ++k)
            for (int v = 0; v < kDrumVoices; ++v)
            {
                const int step = k % length;
                if (d.lines[(size_t) v].active() || d.vel[(size_t) v][(size_t) step] == 0)
                    continue;
                const int rolls = std::max (1, (int) d.roll[(size_t) v][(size_t) step]);
                const int vel = d.vel[(size_t) v][(size_t) step];
                for (int j = 0; j < rolls; ++j)
                    add (out, std::llround (((double) k * sb + sb * j / rolls) * 1.0e6), v,
                         j == 0 ? vel : juce::jlimit (1, 127, (int) std::lround ((float) vel * kRollRepeat)), (int) d.chance[(size_t) v][(size_t) step]);
            }
        for (int row = 0; row < kDrumVoices; ++row)
        {
            const auto& line = d.lines[(size_t) row];
            if (! line.active())
                continue;
            const double period = 4.0 * line.cycles;
            for (int m = 0; (double) m * period < end - 1.0e-9; ++m)
                for (int i = 0; i < line.count; ++i)
                {
                    const auto& h = line.hits[(size_t) i];
                    if ((double) m * period + h.beat < end - 1.0e-9)
                        add (out, std::llround (((double) m * period + h.beat) * 1.0e6), h.voice >= 0 ? (int) h.voice : row, h.velocity,
                             (int) std::lround (h.probability * 100.0f));
                }
        }
        return out;
    }

    // The kit hits DrumMachine plays, (sample, row) -> velocity (the louder of two at once), over `bars` bars at 120 BPM /
    // 48 kHz, no swing or groove, in odd blocks.
    std::map<std::pair<int64_t, int>, int> played (DrumLane d, int bars)
    {
        d.enabled = true;
        DrumMachine dm;
        dm.prepare (48000.0);
        Transport t;
        t.sampleRate = 48000.0;
        t.bpm = 120.0;
        t.playing = true;
        EventList midi;
        std::map<std::pair<int64_t, int>, int> out;
        const int total = bars * 96000;
        for (int pos = 0; pos < total; pos += 333)
        {
            t.ppqAtStart = pos / t.samplesPerBeat();
            midi.clear();
            dm.process (d, 0.0f, t, std::min (333, total - pos), true, midi);
            for (int i = 0; i < dm.numHits(); ++i)
            {
                auto& vel = out[{ pos + dm.hit (i).sample, (int) dm.hit (i).voice }];
                vel = std::max (vel, (int) dm.hit (i).velocity);
            }
        }
        return out;
    }

    DrumLane withLine (DrumLane d, int row, const juce::String& text)
    {
        d.lineText[(size_t) row] = text;
        d.lines[(size_t) row] = compileLine (text).line;
        return d;
    }

    bool sameRows (const DrumLane& a, const DrumLane& b)
    {
        if (a.length != b.length) return false;
        for (int v = 0; v < kDrumVoices; ++v)
            for (int k = 0; k < a.length; ++k)
                if (a.vel[(size_t) v][(size_t) k] != b.vel[(size_t) v][(size_t) k]       // roll and chance count where there is a hit
                    || (a.vel[(size_t) v][(size_t) k] > 0 && (std::max (1, (int) a.roll[(size_t) v][(size_t) k]) != std::max (1, (int) b.roll[(size_t) v][(size_t) k])
                                                             || a.chance[(size_t) v][(size_t) k] != b.chance[(size_t) v][(size_t) k])))
                    return false;
        return true;
    }

    struct Head final : juce::AudioPlayHead
    {
        double ppq = 0.0;
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying (true);
            info.setBpm (120.0);
            info.setPpqPosition (ppq);
            info.setTimeSignature (TimeSignature { 4, 4 });
            return info;
        }
    };

    template <typename T>
    T* findChild (juce::Component& c)
    {
        for (auto* child : c.getChildren())
        {
            if (auto* t = dynamic_cast<T*> (child)) return t;
            if (auto* found = findChild<T> (*child)) return found;
        }
        return nullptr;
    }
}

class DrumEditorTests final : public juce::UnitTest
{
public:
    DrumEditorTests() : juce::UnitTest ("Drum editor (SEQ-4)", "Prismatic") {}

    void runTest() override
    {
        beginTest ("grammar 2: \"?NN%\" is a chance; grammar 1 compiles every line as before (an old error stays an error)");
        {
            const auto r = compileLine ("hat?75% snare?25%:60");
            expect (r.ok && r.line.count == 2, r.error);
            if (r.ok && r.line.count == 2)
            {
                expect (std::abs (r.line.hits[0].probability - 0.75f) < 1.0e-6f);
                expect (std::abs (r.line.hits[1].probability - 0.25f) < 1.0e-6f && r.line.hits[1].velocity == 60);
            }
            const auto old = compileLine ("hat?75%", 1);
            expect (! old.ok && old.column == 7 && old.error.contains ("unexpected"), old.error);
            expect (! compileLine ("hat?0%").ok && compileLine ("hat?0%").error.contains ("1..100"));
            expect (! compileLine ("hat?101%").ok);
            // "hat?3" is hat (half the time) and note 3 in both grammars; "??" is still half the time.
            for (int g : { 1, 2 })
            {
                const auto three = compileLine ("hat?3", g);
                expect (three.ok && three.line.count == 2 && std::abs (three.line.hits[0].probability - 0.5f) < 1.0e-6f
                        && three.line.hits[1].note == 3, "grammar " + juce::String (g));
                expect (std::abs (compileLine ("hat??", g).line.hits[0].probability - 0.5f) < 1.0e-6f);
            }
            const auto nested = compileLine ("[hat hat]?50%");
            expect (nested.ok && nested.line.count == 2 && std::abs (nested.line.hits[1].probability - 0.5f) < 1.0e-6f);
            for (const char* text : { "kick ~ [~ kick] ~", "hat*16 [kick snare]*4 <rim(3,8) clap(5,8,2)>", "hat? snare:60", "kick/2",
                                      "{kick snare hat}%4", "<kick <snare clap>>", "c4 eb3 f#2 36 c-1 127", "hat(5,8)", "hat*2?",
                                      "kick:127*2", "rim(3,8,2)", "[[kick ~] snare]", "bd sd cp hh oh rim", "kick snare]", "snare boom" })
            {
                const auto a = compileLine (text, 1), b = compileLine (text, 2);
                expect (a.ok == b.ok && a.line == b.line && a.error == b.error && a.column == b.column, text);
            }
        }

        beginTest ("a line the grid holds goes on the grid: the compiled hit times stay the same (and playback, at 100 % chance)");
        {
            struct Case { int row; const char* text; int length; };
            const Case cases[] {
                { 0, "kick ~ [~ kick] ~", 16 }, { 3, "hat*8", 16 }, { 3, "hat*16", 16 }, { 5, "rim(3,8)", 16 },
                { 0, "[kick snare]*2", 16 }, { 1, "<snare clap>", 32 }, { 0, "kick/2", 32 }, { 0, "{kick snare hat}%4", 48 },
                { 3, "[[hat hat:88 hat:88] ~ ~ ~]*4", 16 }, { 3, "[hat:90 hat:79]*16", 16 }, { 0, "kick:80 ~ snare:120 ~", 16 }, { 5, "c2 ~ 36 ~", 16 },
                { 3, "hat*8?", 16 }, { 3, "hat*4?75%", 16 }, { 4, "ohat*4?25%", 16 }, { 2, "<clap ~ ~ ~>", 64 },
            };
            for (const auto& c : cases)
            {
                const auto base = makeDrumStyle (3);                         // trap: hats with rolls, 16 steps
                const auto before = withLine (base, c.row, c.text);
                expect (before.lines[(size_t) c.row].active(), c.text);
                const auto fit = lineFit (base, c.row, before.lines[(size_t) c.row]);
                expect (fit.fits && fit.length == c.length, juce::String (c.text) + ": " + fit.why + " length " + juce::String (fit.length));
                auto after = base;                                           // typed on the row (re-applying a line's own text changes nothing)
                const auto result = applyRowText (after, c.row, c.text);
                expect (result.ok && result.converted && ! after.lines[(size_t) c.row].active() && after.lineText[(size_t) c.row].isEmpty(), c.text);
                expectEquals (after.length, c.length, c.text);
                const int bars = 12;                                         // every period here divides 12 bars
                expect (nominal (before, bars) == nominal (after, bars), juce::String ("nominal hits and velocities: ") + c.text);
                if (! juce::String (c.text).contains ("?"))
                    expect (played (before, bars) == played (after, bars), juce::String ("played hits and velocities: ") + c.text);
            }
            // A hit already on the grid where the line puts one: the louder stays (one hit, not two at the same time).
            auto lane = makeDrumStyle (0);                                   // four on the floor: clap on steps 4 and 12
            const auto merged = applyRowText (lane, 0, "kick clap:60 kick clap:120");
            expect (merged.converted && merged.grid.dropped == 2);
            expect (lane.vel[2][4] == 100 && lane.vel[2][12] == 120 && lane.vel[0][0] == 100 && lane.vel[0][8] == 100);
        }

        beginTest ("a line the grid cannot hold stays a line row (the row's grid kept under it); Convert to grid rounds it");
        {
            // Equal-velocity rolls (hat*2 inside a step) too: the grid plays a roll's repeats softer (review I1).
            for (const char* text : { "rim(5,12)", "[hat hat hat] ~", "kick/5", "hat*8?12%", "hat*5", "[hat*5 ~ ~ ~]*4", "[hat*2]*16",
                                      "[[hat*3] ~ ~ ~]*4" })
            {
                auto lane = makeDrumStyle (3);
                const auto gridBefore = lane.vel[3];
                const auto r = applyRowText (lane, 3, text);
                expect (r.ok && r.changed && ! r.converted && r.why.isNotEmpty(), text);
                expect (lane.lines[3].active() && lane.lineText[3] == text && lane.vel[3] == gridBefore, text);
            }
            // Hits for a row that plays its own line.
            auto lane = withLine (makeDrumStyle (3), 1, "[snare snare snare] ~");
            const auto r = applyRowText (lane, 0, "kick snare");
            expect (! r.converted && lane.lines[0].active() && r.why.contains ("Snare"), r.why);

            auto off = withLine (makeDrumStyle (3), 5, "rim(5,12)");
            const auto rounded = putLineOnGrid (off, 5, off.lines[5], true);
            expect (rounded.done && rounded.moved > 0 && ! off.lines[5].active() && off.length == 16);
            int hits = 0;
            for (int k = 0; k < 16; ++k) hits += off.vel[5][(size_t) k] > 0 ? 1 : 0;
            expect (hits >= 4 && hits <= 5, juce::String (hits));
            auto five = withLine (makeDrumStyle (3), 0, "kick/5");
            const auto cut = putLineOnGrid (five, 0, five.lines[0], true);
            expect (cut.done && cut.shortened && five.length == 64 && cut.dropped == 0 && five.vel[0][0] == 100);
            auto fiveBars = withLine (makeDrumStyle (3), 0, "<kick ~ ~ ~ snare>");
            const auto dropped = putLineOnGrid (fiveBars, 0, fiveBars.lines[0], true);
            expect (dropped.done && fiveBars.length == 64 && dropped.dropped == 1, juce::String (dropped.dropped));
        }

        beginTest ("the Text view's line for a row goes back on the grid exactly (every style, rolls, chance, 16 / 32 / 64 steps, 1/8 and 1/16T)");
        {
            std::vector<DrumLane> lanes;
            for (int style = 0; style < drumStyleNames().size(); ++style)
                lanes.push_back (makeDrumStyle (style));
            auto odd = makeDrumStyle (3);
            odd.chance[3][1] = 75; odd.chance[3][5] = 50; odd.chance[0][6] = 25;
            odd.vel[1][13] = 1; odd.roll[1][13] = 4;
            lanes.push_back (odd);
            auto long64 = odd;
            for (int k = 16; k < 64; ++k)
                for (int v = 0; v < kDrumVoices; ++v)
                {
                    long64.vel[(size_t) v][(size_t) k] = (uint8_t) ((k * 7 + v * 13) % 3 == 0 ? 40 + (k % 80) : 0);
                    long64.roll[(size_t) v][(size_t) k] = (uint8_t) (k % 5 == 0 ? 4 : 0);
                    long64.chance[(size_t) v][(size_t) k] = (uint8_t) (k % 7 == 0 ? 25 : 100);
                }
            long64.length = 64;
            lanes.push_back (long64);
            auto eighths = makeDrumStyle (6);
            eighths.rate = 1;                                                // 1/8: 8 steps a bar
            lanes.push_back (eighths);
            auto triplets = makeDrumStyle (4);
            triplets.rate = 4;                                               // 1/16T: 24 steps a bar
            triplets.length = 12;
            lanes.push_back (triplets);
            int rows = 0;
            for (const auto& lane : lanes)
                for (int row = 0; row < kDrumVoices; ++row)
                {
                    const auto text = rowText (lane, row);
                    auto same = lane;
                    expect (! applyRowText (same, row, text).changed, text);    // committing it unchanged does nothing
                    if (text.isEmpty())
                        continue;
                    const auto compiled = compileLine (text);
                    expect (compiled.ok, text + ": " + compiled.error);
                    const auto fit = lineFit (lane, row, compiled.line);
                    expect (fit.fits && fit.length == lane.length, text + ": " + fit.why);
                    auto again = lane;
                    expect (putLineOnGrid (again, row, compiled.line, false).done && sameRows (again, lane), text);
                    ++rows;
                }
            logMessage (juce::String (rows) + " rows through text and back");
            expect (rowText (makeDrumStyle (0), 0) == "kick ~ ~ ~ kick ~ ~ ~ kick ~ ~ ~ kick ~ ~ ~");
            expect (rowText (odd, 3).startsWith ("hat:90 hat:55?75% hat:90"), rowText (odd, 3));
            expect (rowText (eighths, 0).startsWith ("{") && rowText (eighths, 0).endsWith ("}%8"));
            auto cleared = makeDrumStyle (0);
            expect (applyRowText (cleared, 0, "").changed && rowText (cleared, 0).isEmpty());
            expect (! applyRowText (cleared, 0, "kick [").ok);
        }

        beginTest ("chips and fills on the drum lane");
        {
            DrumLane d;
            setCell (d, 1, 4, 100);
            expect (d.vel[1][4] == 100 && d.roll[1][4] == 0 && d.chance[1][4] == 100 && d.edited);
            d.roll[1][4] = 3;
            d.chance[1][4] = 50;
            setCell (d, 1, 4, 80);                                           // a velocity change keeps roll and chance
            expect (d.vel[1][4] == 80 && d.roll[1][4] == 3 && d.chance[1][4] == 50);
            setCell (d, 1, 4, 0);                                            // the Eraser
            expect (d.vel[1][4] == 0 && d.roll[1][4] == 0 && d.chance[1][4] == 100);

            auto steps = [] (const DrumLane& lane, int row)
            {
                juce::StringArray on;
                for (int k = 0; k < lane.length; ++k)
                    if (lane.vel[(size_t) row][(size_t) k] > 0) on.add (juce::String (k));
                return on.joinIntoString (" ");
            };
            using F = DrumFill;
            auto lane = withLine (makeDrumStyle (3), 3, "rim(5,12)");
            expect (fillRow (lane, 3, F::EveryBeat) && steps (lane, 3) == "0 4 8 12" && ! lane.lines[3].active() && lane.lineText[3].isEmpty());
            fillRow (lane, 3, F::Backbeat);  expectEquals (steps (lane, 3), juce::String ("4 12"));
            fillRow (lane, 3, F::OffBeats);  expectEquals (steps (lane, 3), juce::String ("2 6 10 14"));
            fillRow (lane, 3, F::Every8th);  expectEquals (steps (lane, 3), juce::String ("0 2 4 6 8 10 12 14"));
            fillRow (lane, 3, F::Every16th); expectEquals (steps (lane, 3), juce::String ("0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15"));
            fillRow (lane, 3, F::Spread, 3, 8); expectEquals (steps (lane, 3), juce::String ("0 3 6 8 11 14"));   // the tresillo, twice
            fillRow (lane, 3, F::Spread, 5, 16); expectEquals (steps (lane, 3), juce::String ("0 3 6 9 12"));
            expect (! fillRow (lane, 3, F::CopyBar1));                       // one bar: nothing to copy
            fillRow (lane, 3, F::Clear);     expect (steps (lane, 3).isEmpty());
            for (int k = 0; k < 16; ++k) expect (lane.roll[3][(size_t) k] == 0 && lane.chance[3][(size_t) k] == 100);

            auto two = makeDrumStyle (6);
            two.length = 32;
            two.vel[0][20] = 90;
            two.chance[0][7] = 50;
            expect (fillRow (two, 0, F::CopyBar1) && two.vel[0][20] == 0 && two.vel[0][16] == two.vel[0][0] && two.chance[0][23] == 50);
            auto lineRow = withLine (two, 5, "<rim(5,12) rim(3,8)>");
            expect (! fillRow (lineRow, 5, F::CopyBar1) && lineRow.lines[5].active());   // its grid is not what plays (review I4)

            // Painting with a chip, the Eraser and a dropped chip (paintCell): a hit already there stays as it is, the Eraser
            // clears only hits, a row that plays a line refuses.
            auto paint = withLine (makeDrumStyle (0), 5, "rim(5,12)");
            paint.vel[3][2] = 40;
            expect (! paintCell (paint, 3, 2, false) && paint.vel[3][2] == 40);
            expect (paintCell (paint, 3, 3, false) && paint.vel[3][3] == 100 && paint.chance[3][3] == 100);
            expect (! paintCell (paint, 1, 5, true));
            expect (paintCell (paint, 3, 2, true) && paint.vel[3][2] == 0);
            expect (! paintCell (paint, 5, 0, false) && ! paintCell (paint, 5, 0, true) && paint.lines[5].active());
            auto eighths = makeDrumStyle (0);
            eighths.rate = 1;                                                // 1/8 steps: a beat is 2 steps
            fillRow (eighths, 1, F::Backbeat); expectEquals (steps (eighths, 1), juce::String ("2 6 10 14"));
            fillRow (eighths, 1, F::Every16th); expectEquals (steps (eighths, 1), juce::String ("0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15"));
        }

        beginTest ("per-step chance: decided like a melodic step's probability, the same every time; MIDI export agrees; saved only when used");
        {
            auto lane = makeDrumStyle (0);
            for (int k = 0; k < 16; ++k) lane.vel[3][(size_t) k] = 90;
            lane.chance[3].fill (50);
            const auto a = played (lane, 32), b = played (lane, 32);
            expect (a == b);
            int hats = 0, expected = 0;
            std::set<int64_t> expectedAt;
            for (const auto& [hit, vel] : a) if (hit.second == 3) ++hats;
            for (int64_t k = 0; k < 32 * 16; ++k)
                if (VibeEngine::stepPlays (0.5f, k, 16, (uint32_t) (kLanes + 3), 1u))   // the lane's seed (1)
                {
                    ++expected;
                    expectedAt.insert (k * 6000);                            // a 16th at 120 BPM / 48 kHz
                }
            expectEquals (hats, expected);
            expect (hats > 32 * 16 * 35 / 100 && hats < 32 * 16 * 65 / 100, juce::String (hats));
            std::set<int64_t> hatAt;
            for (const auto& [hit, vel] : a) if (hit.second == 3) hatAt.insert (hit.first);
            expect (hatAt == expectedAt);
            const auto clip = midiexport::renderDrumClip (lane, 4);
            int clipHats = 0;
            for (const auto& n : clip) if (n.note == drumNote (3)) { ++clipHats; expect (expectedAt.count (std::llround (n.start * 24000.0)) == 1); }
            int firstFour = 0;
            for (auto at : expectedAt) if (at < 4 * 96000) ++firstFour;
            expectEquals (clipHats, firstFour);

            Sequencer s;
            expect (! toXml (s)->toString().contains ("chance="));
            s.drums.chance[2][5] = 75;
            const auto xml = toXml (s);
            expect (xml->toString().contains ("chance="));
            expect (sequencerFromXml (*xml).drums.chance == s.drums.chance);
        }

        beginTest ("lines and their grammar in the set: an old line (no grammar) compiles with grammar 1; a line using ?NN% says grammar 2");
        {
            Sequencer s;
            s.drums.lineText[4] = "ohat?75%";                                // an error before SEQ-4: the grid row played
            auto xml = toXml (s);
            xml->getChildByName ("Drums")->getChildElement (4)->removeAttribute ("grammar");   // as main saved it
            auto loaded = sequencerFromXml (*xml);
            expect (! loaded.drums.lines[4].active() && loaded.drums.lineText[4] == "ohat?75%" && loaded.drums.lineGrammar[4] == 1);
            expect (! toXml (loaded)->toString().contains ("grammar="));
            // Undo / redo compile it with its own grammar too.
            expect (! History::expand (History::compact (loaded)).drums.lines[4].active());

            auto typed = makeDrumStyle (3);
            expect (applyRowText (typed, 5, "rim(5,12)?75%").changed && typed.lines[5].active());
            Sequencer withTyped;
            withTyped.drums = typed;
            const auto saved = toXml (withTyped);
            expect (saved->toString().contains ("grammar=\"2\""));
            const auto back = sequencerFromXml (*saved);
            expect (back.drums.lines[5].active() && back.drums.lines[5] == typed.lines[5]);
            expect (History::expand (History::compact (back)).drums.lines[5] == typed.lines[5]);
            auto plain = makeDrumStyle (3);
            applyRowText (plain, 5, "rim(5,12)");
            Sequencer withPlain;
            withPlain.drums = plain;
            expect (! toXml (withPlain)->toString().contains ("grammar="));  // compiles with grammar 1: written as before
        }

        beginTest ("a set saved by main with pattern lines loads as line rows and renders bit-identically (main 1577ca9's render)");
        {
            const auto file = juce::File (VIBEFORGE_FIXTURES_DIR).getChildFile ("seq4").getChildFile ("old_lines.state");
            juce::MemoryBlock state;
            juce::String error;
            expect (vftest::sets::loadState (file, state, error), error);
            const auto r = vftest::sets::render (state, {});
            // FIX-04 (approved by the maintainer 2026-11-04): the drums now wait the reported latency (9 samples); main 1577ca9 rendered b360ebe389e77d38.
            expectEquals (vftest::sets::hashString (r.hash), juce::String ("15092d25966c46eb"));
            expectEquals (vftest::sets::resave (state).digest, juce::String ("6ba003e8941213b5"));
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.setStateInformation (state.getData(), (int) state.getSize());
            proc.tickForTests();
            const auto& d = proc.getSequencer().drums;
            expect (d.lines[0].active() && d.lines[1].active() && d.lines[3].active() && d.lines[5].active());
            expect (! d.lines[4].active() && d.lineText[4] == "ohat?75%");    // its old error: the grid row plays, as on main
        }

        beginTest ("Capture: Selected lane with Drums captures the drum hits (General MIDI notes)");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            Head head;
            proc.setPlayConfigDetails (0, 2, 48000.0, 512);
            proc.prepareToPlay (48000.0, 512);
            proc.setPlayHead (&head);
            auto s = proc.getSequencer();
            s.drums = makeDrumStyle (0);
            s.drums.enabled = true;
            proc.setSequencer (s);
            juce::AudioBuffer<float> buffer (2, 512);
            juce::MidiBuffer midi;
            for (int b = 0; b < 370; ++b)                                    // 7.9 beats: the last kick is on beat 8 (bar 2)
            {
                midi.clear();
                proc.processBlock (buffer, midi);
                head.ppq += 512.0 / 24000.0;
            }
            proc.tickForTests();
            const auto notes = midiexport::fromCaptured (proc.getCaptured(), 1, 4.0, midiexport::laneBit (kLanes));
            juce::StringArray kicks;                                         // in hundredths of a beat
            for (const auto& n : notes) if (n.note == 36) kicks.add (juce::String (juce::roundToInt (n.start * 100.0)));
            expectEquals (kicks.joinIntoString (" "), juce::String ("0 100 200 300"));
            for (const auto& n : midiexport::fromCaptured (proc.getCaptured(), 2, 4.0, midiexport::kResult))   // Result has no drums
                expect (n.note != 36 && n.note != 42, "drum notes in Result");
        }

        beginTest ("a paint drag, a fill, a typed line and a converted line are one undo step each");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            auto s = proc.getSequencer();
            s.drums = makeDrumStyle (3);
            proc.setSequencer (s);
            const auto start = proc.getSequencer().drums;
            proc.beginVibeGesture();                                         // DrumGridView: a paint drag across 4 steps
            for (int step : { 1, 2, 3, 5 })
            {
                auto painted = proc.getSequencer();
                expect (paintCell (painted.drums, 0, step, false));
                proc.editSequencer (painted, "Paint kick");
            }
            proc.endVibeGesture();
            expect (proc.vibeHistory().size() == 1 && proc.undoVibe() && proc.getSequencer().drums == start);
            auto filled = proc.getSequencer();
            fillRow (filled.drums, 0, DrumFill::EveryBeat);
            proc.editSequencer (filled, "Drums kick fill: every beat");
            auto typed = proc.getSequencer();
            applyRowText (typed.drums, 5, "rim(5,12)");
            proc.editSequencer (typed, "Drums Perc text");
            expect (proc.getSequencer().drums.lines[5].active());
            auto converted = proc.getSequencer();
            putLineOnGrid (converted.drums, 5, converted.drums.lines[5], true);
            proc.editSequencer (converted, "Drums Perc line to grid");
            expect (proc.undoVibe() && proc.getSequencer().drums.lines[5].active());
            expect (proc.undoVibe() && ! proc.getSequencer().drums.lines[5].active());
            expect (proc.undoVibe() && proc.getSequencer().drums == start);
        }

        beginTest ("the drum editor and the tracks column on the VIBE page (chips, Text view, level and pan), and their Help");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            auto bass = proc.laneSoundFromMain();
            bass.name = "Test Bass";
            proc.setLaneSound (1, bass);
            std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditor());
            editor->setSize (1180, 802);
            auto* page = findChild<ui::VibePage> (*editor);
            expect (page != nullptr);
            if (page != nullptr)
            {
                page->selectLane (ui::kDrumsLane);
                auto& drums = page->laneEditor().drumEditor();
                drums.pick (0);
                expectEquals (drums.picked(), 0);
                drums.setTextView (true);
                expect (drums.textView() && drums.picked() == -1);           // the chips paint the grid only
                drums.pick (2);
                expectEquals (drums.picked(), -1);
                drums.setTextView (false);
                expect (page->laneEditor().drumRowHeight() >= 28.0f, juce::String (page->laneEditor().drumRowHeight()));

                auto* tracks = findChild<ui::TrackList> (*page);
                expect (tracks != nullptr);
                juce::Slider* bassLevel = nullptr;
                juce::Slider* bassPan = nullptr;
                juce::Slider* drumsLevel = nullptr;
                if (tracks != nullptr)
                    for (auto* c : tracks->getChildren())
                        if (auto* sl = dynamic_cast<juce::Slider*> (c))
                        {
                            if (sl->getTooltip().startsWith ("Bass level")) bassLevel = sl;
                            if (sl->getTooltip().startsWith ("Bass pan")) bassPan = sl;
                            if (sl->getTooltip().startsWith ("Drums level")) drumsLevel = sl;
                        }
                expect (bassLevel != nullptr && bassPan != nullptr && drumsLevel != nullptr);
                if (bassLevel != nullptr && bassPan != nullptr && drumsLevel != nullptr)
                {
                    expect (bassLevel->isVisible() && bassPan->isVisible());
                    bassLevel->setValue (0.5, juce::sendNotificationSync);
                    expect (std::abs (proc.getLaneSounds().lanes[1].level - 0.5f) < 1.0e-6f);
                    expectEquals (proc.vibeHistory().undoName(), juce::String ("Bass level"));
                    bassPan->setValue (-0.4, juce::sendNotificationSync);
                    expect (std::abs (proc.getLaneSounds().lanes[1].pan + 0.4f) < 1.0e-6f);
                    drumsLevel->setValue (0.3, juce::sendNotificationSync);
                    expect (std::abs (proc.getSequencer().drums.level - 0.3f) < 1.0e-6f);
                    expect (proc.undoVibe() && std::abs (proc.getSequencer().drums.level - 0.8f) < 1.0e-6f);
                }
            }
            for (const char* topic : { "drum_editor", "drum_chips", "drum_fill", "drum_text", "pattern_lines", "track_mix" })
            {
                const auto h = help::forTopic (topic);
                expect (h.has_value() && h->what.isNotEmpty() && h->how.isNotEmpty(), topic);
            }
        }
    }
};

static DrumEditorTests drumEditorTests;
