// PF-052: grooves (SPEC 11.3) on the sequencer - swing, micro-timing, velocity, probability.
#include "TestHelpers.h"
#include "theory/DrumMachine.h"
#include "theory/Grooves.h"
#include "theory/MidiExport.h"
#include "theory/Pattern.h"
#include "theory/VibeEngine.h"

using namespace vf;
using namespace vf::vibe;

namespace
{
    // Kick hits (absolute sample) the drum clock plays over `beats` at 120 BPM, 48 kHz, 256-sample blocks.
    std::vector<int64_t> kickHits (const DrumLane& lane, const Groove& groove, double beats)
    {
        DrumMachine dm;
        dm.prepare (48000.0);
        Transport t;
        t.sampleRate = 48000.0;
        t.bpm = 120.0;
        t.playing = true;
        EventList midi;
        std::vector<int64_t> hits;
        const int total = (int) (beats * t.samplesPerBeat());
        for (int pos = 0; pos < total; pos += 256)
        {
            t.ppqAtStart = pos / t.samplesPerBeat();
            midi.clear();
            dm.process (lane, 0.0f, t, 256, true, midi, groove, 7);
            for (int i = 0; i < dm.numHits(); ++i)
                if (dm.hit (i).voice == 0)
                    hits.push_back (pos + dm.hit (i).sample);
        }
        return hits;
    }

    DrumLane kickEverySixteenth()
    {
        DrumLane lane;
        lane.enabled = true;
        lane.length = 16;
        for (auto& v : lane.vel[0]) v = 100;
        return lane;
    }
}

class GrooveTests final : public juce::UnitTest
{
public:
    GrooveTests() : juce::UnitTest ("Grooves (PF-052)", "Prismatic") {}

    void runTest() override
    {
        beginTest ("the built-in grooves load");
        {
            const auto& g = builtInGrooves();
            expectEquals ((int) g.size(), 10);
            juce::StringArray ids;
            for (const auto& f : g)
            {
                expect (! ids.contains (f.id) && f.name.isNotEmpty() && f.groove.length > 0, f.id);
                ids.add (f.id);
            }
            expect (findGroove ("lazy_boom_bap") >= 0 && findGroove ("human_feel") >= 0);
            const auto& swing62 = g[(size_t) findGroove ("swing_62")].groove;
            expect (std::abs (swing62.swing - 0.48f) < 1.0e-4f, "62 % = 0.48 on the Swing control");
            expectEquals (g[(size_t) findGroove ("human_feel")].groove.length, 32, "two bars");
        }

        beginTest ("validation (SPEC 11.3 / 11.4): out-of-range steps refuse the file with the reason");
        {
            auto json = [] (const juce::String& step, const juce::String& extra = {})
            {
                return R"({ "schemaVersion": 1, "grooveId": "test_groove", )" + extra + R"( "steps": [ )" + step + " ] }";
            };
            const auto ok = parseGroove (json (R"({ "index": 20, "velocity": 0.5, "microTimingMs": -12, "probability": 0.25 })",
                                               R"("swingPercent": 56,)"));
            expect (ok.has_value());
            if (ok)
            {
                expectEquals (ok->groove.length, 32, "index 20 makes it two bars");
                expect (std::abs (ok->groove.offsetMs[20] + 12.0f) < 1.0e-4f && std::abs (ok->groove.velocity[20] - 0.5f) < 1.0e-4f
                        && std::abs (ok->groove.probability[20] - 0.25f) < 1.0e-4f);
                expect (std::abs (ok->groove.velocity[3] - 1.0f) < 1.0e-6f && std::abs (ok->groove.offsetMs[3]) < 1.0e-6f, "unlisted steps unchanged");
                expect (std::abs (ok->groove.swing - 0.24f) < 1.0e-4f);
            }
            juce::String why;
            expect (! parseGroove (json (R"({ "index": 64, "velocity": 1 })"), &why) && why.contains ("index"), why);
            expect (! parseGroove (json (R"({ "index": 2.5, "velocity": 1 })"), &why), "fractional index");
            expect (! parseGroove (json (R"({ "index": 2, "velocity": 1.2 })"), &why) && why.contains ("velocity"), why);
            expect (! parseGroove (json (R"({ "index": 2, "velocity": 1, "microTimingMs": 30 })"), &why) && why.contains ("microTiming"), why);
            expect (! parseGroove (json (R"({ "index": 2, "velocity": 1 })", R"("swingPercent": 80,)"), &why) && why.contains ("swing"), why);
            expect (! parseGroove (R"({ "schemaVersion": 1, "grooveId": "x" , "steps": [] })", &why), "short id");
            expect (! parseGroove (R"({ "schemaVersion": 1, "grooveId": "no_steps" })", &why) && why.contains ("steps"), why);
        }

        beginTest ("timing offsets (acceptance): each hit lands at its step + the groove's micro-timing, to the sample");
        {
            Groove g;
            g.length = 16;
            g.offsetMs[2] = -10.0f;                          // early
            g.offsetMs[4] = 10.0f;                           // late
            g.offsetMs[6] = 25.0f;                           // a 1/16 at 120 BPM is 125 ms: inside the 45 % limit
            const auto hits = kickHits (kickEverySixteenth(), g, 4.0);
            expectEquals ((int) hits.size(), 16);
            for (int k = 0; k < (int) hits.size() && k < 16; ++k)
            {
                const double expected = k * 6000.0 + g.offsetMs[(size_t) k] * 48.0;     // 6000 samples per 1/16, 48 per ms
                expect (std::abs ((double) hits[(size_t) k] - expected) <= 1.0,
                        "step " + juce::String (k) + ": " + juce::String (hits[(size_t) k]) + " vs " + juce::String (expected));
            }
            // An offset larger than 45 % of a step is held there: steps never change places.
            const auto s = grooveAt ([] { Groove x; x.length = 16; x.offsetMs[1] = 25.0f; return x; }(), 0.25, 0.25, 240.0);
            expect (std::abs (s.offsetBeats - 0.1) < 1.0e-9, juce::String (s.offsetBeats, 5) + " beats (25 ms at 240 BPM = 0.1)");
            const auto c = grooveAt ([] { Groove x; x.length = 16; x.offsetMs[1] = 25.0f; return x; }(), 0.25, 0.125, 240.0);
            expect (std::abs (c.offsetBeats - 0.45 * 0.125) < 1.0e-9, "clamped to 45 % of a 1/32 step");
        }

        beginTest ("the melodic lanes play the groove too (offline clip through the Vibe engine)");
        {
            VibeEngine::Settings st;
            st.key = 9; st.scale = theory::Scale::Minor; st.voicing = theory::Voicing::Triad; st.gate = 0.5f;
            Sequencer seq;
            seq.lanes[0] = makeStyle (16);                   // Chord Pump: a hit on every beat
            seq.lanes[0].numSlots = 4;
            for (int l = 1; l < kLanes; ++l) seq.settings[(size_t) l].enabled = false;
            seq.numSlots = 4;
            const auto plain = midiexport::renderClip (st, seq, 2, true, 120.0, midiexport::laneBit (0));
            seq.groove.length = 16;
            seq.groove.offsetMs.fill (10.0f);                // 10 ms late = 0.02 beats at 120 BPM
            seq.groove.velocity.fill (0.5f);
            const auto grooved = midiexport::renderClip (st, seq, 2, true, 120.0, midiexport::laneBit (0));
            expect (! plain.empty() && plain.size() == grooved.size(), juce::String ((int) plain.size()) + " / " + juce::String ((int) grooved.size()));
            for (size_t i = 0; i < plain.size() && i < grooved.size(); ++i)
            {
                expect (std::abs (grooved[i].start - plain[i].start - 0.02) < 1.0e-3,
                        juce::String (plain[i].start, 4) + " -> " + juce::String (grooved[i].start, 4));
                expect (std::abs (grooved[i].velocity - plain[i].velocity * 0.5) <= 1.0,
                        juce::String (plain[i].velocity) + " -> " + juce::String (grooved[i].velocity));
            }
        }

        beginTest ("the groove's 16th follows the bar, whatever the lane's rate");
        {
            Groove g;
            g.length = 16;
            g.velocity[8] = 0.5f;
            expect (std::abs (grooveAt (g, 2.0, 0.5, 120.0).velocity - 0.5f) < 1.0e-6f, "an 1/8 lane's step at beat 2 is the 9th 16th");
            expect (std::abs (grooveAt (g, 6.0, 0.25, 120.0).velocity - 0.5f) < 1.0e-6f, "next bar, same 16th");
            expect (std::abs (grooveAt (g, 2.25, 0.25, 120.0).velocity - 1.0f) < 1.0e-6f);
            expect (std::abs (grooveAt (Groove {}, 2.0, 0.5, 120.0).velocity - 1.0f) < 1.0e-6f, "no groove: unchanged");
        }

        beginTest ("velocity and probability on the drum lane; probability is the same every time it plays");
        {
            Groove g;
            g.length = 16;
            for (int i = 1; i < 16; i += 2) { g.probability[(size_t) i] = 0.5f; g.velocity[(size_t) i] = 0.5f; }
            const auto a = kickHits (kickEverySixteenth(), g, 16.0), b = kickHits (kickEverySixteenth(), g, 16.0);
            expect (a == b, "deterministic");
            expect (a.size() > 40 && a.size() < 56, juce::String ((int) a.size()) + " of 64 (32 sure + about half of 32)");
            const auto clip = midiexport::renderDrumClip (kickEverySixteenth(), 4, 0.0f, g, 120.0, 7);
            int soft = 0;
            for (const auto& n : clip)
                soft += n.velocity == 50 ? 1 : 0;
            expectEquals ((int) clip.size(), (int) a.size(), "the MIDI clip drops the same steps");
            expectEquals (soft, (int) a.size() - 32);
            expect (groovePlays (1.0f, 3, 0, 1) && ! groovePlays (0.0f, 3, 0, 1));
        }

        beginTest ("the set keeps the groove by id; a set without one has none");
        {
            Sequencer s;
            expectEquals ((int) s.grooveIndex, -1);
            const int i = findGroove ("dembow_push");
            s.grooveIndex = (int16_t) i;
            s.groove = builtInGrooves()[(size_t) i].groove;
            auto xml = toXml (s);
            expectEquals (xml->getStringAttribute ("groove"), juce::String ("dembow_push"));
            const auto back = sequencerFromXml (*xml);
            expect (back.grooveIndex == i && back.groove == s.groove);
            xml->setAttribute ("groove", "not_a_groove");
            expect (sequencerFromXml (*xml).grooveIndex == -1 && ! sequencerFromXml (*xml).groove.active());
            xml->removeAttribute ("groove");
            expectEquals ((int) sequencerFromXml (*xml).grooveIndex, -1);
        }
    }
};

static GrooveTests grooveTests;
