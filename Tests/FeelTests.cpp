// PF-062: 64-step patterns, drum rolls and human feel (strum, velocity / timing jitter, timing shift).
#include "TestHelpers.h"
#include "theory/DrumMachine.h"
#include "theory/MidiExport.h"
#include "theory/Pattern.h"
#include "theory/VibeEngine.h"

using namespace vf;
using namespace vf::vibe;

namespace
{
    struct Played { int64_t sample; int voice; int velocity; };

    // Every drum hit over `beats` at 120 BPM, 48 kHz (6000 samples per 1/16).
    std::vector<Played> drumHits (const DrumLane& lane, double beats, int block = 256, const Feel& feel = {})
    {
        DrumMachine dm;
        dm.prepare (48000.0);
        Transport t;
        t.sampleRate = 48000.0;
        t.bpm = 120.0;
        t.playing = true;
        EventList midi;
        std::vector<Played> out;
        const int total = (int) (beats * t.samplesPerBeat());
        for (int pos = 0; pos < total; pos += block)
        {
            t.ppqAtStart = pos / t.samplesPerBeat();
            midi.clear();
            dm.process (lane, 0.0f, t, std::min (block, total - pos), true, midi, {}, 3, feel);
            for (int i = 0; i < dm.numHits(); ++i)
                out.push_back ({ pos + dm.hit (i).sample, dm.hit (i).voice, dm.hit (i).velocity });
        }
        return out;
    }

    DrumLane hatsOn (std::initializer_list<int> steps)
    {
        DrumLane lane;
        lane.enabled = true;
        lane.length = 16;
        for (int k : steps) lane.vel[(size_t) DrumVoice::ClosedHat][(size_t) k] = 100;
        return lane;
    }
}

class FeelTests final : public juce::UnitTest
{
public:
    FeelTests() : juce::UnitTest ("Steps, rolls and human feel (PF-062)", "Prismatic") {}

    void runTest() override
    {
        beginTest ("a 64-step drum lane plays all 64 steps before it repeats");
        {
            DrumLane lane;
            lane.enabled = true;
            lane.length = 64;
            for (int k = 0; k < 64; ++k) lane.vel[(size_t) DrumVoice::Kick][(size_t) k] = (uint8_t) (1 + k);   // its step in the velocity
            const auto hits = drumHits (lane, 32.0);                           // two passes of 64 sixteenths
            expectEquals ((int) hits.size(), 128);
            for (size_t i = 0; i < hits.size(); ++i)
                expectEquals (hits[i].velocity, 1 + (int) (i % 64));
        }

        beginTest ("a roll repeats the hit evenly inside its step, a touch softer, whatever the block size");
        {
            auto lane = hatsOn ({ 4 });
            lane.roll[(size_t) DrumVoice::ClosedHat][4] = 3;
            for (int block : { 512, 256, 64, 7 })
            {
                const auto hits = drumHits (lane, 4.0, block);
                expectEquals ((int) hits.size(), 3, "block " + juce::String (block));
                if (hits.size() == 3)
                {
                    expectEquals (hits[0].sample, (int64_t) 24000);
                    expect (std::abs (hits[1].sample - 26000) <= 1 && std::abs (hits[2].sample - 28000) <= 1,
                            juce::String (hits[1].sample) + ", " + juce::String (hits[2].sample));
                    expect (hits[0].velocity == 100 && hits[1].velocity == 88 && hits[2].velocity == 88);
                }
            }
            // The MIDI clip carries it.
            int rolled = 0;
            for (const auto& n : midiexport::renderDrumClip (lane, 1))
                rolled += std::abs (n.start - (1.0 + 1.0 / 12.0)) < 1.0e-6 || std::abs (n.start - (1.0 + 2.0 / 12.0)) < 1.0e-6 ? 1 : 0;
            expectEquals (rolled, 2);
            // The trap and drill styles come with hat rolls; the set keeps them.
            const auto trap = makeDrumStyle (drumStyleNames().indexOf ("Trap"));
            expect (trap.roll[(size_t) DrumVoice::ClosedHat][13] == 3);
            Sequencer s;
            s.drums = trap;
            s.drums.length = 64;
            s.drums.vel[(size_t) DrumVoice::Perc][60] = 77;
            const auto back = sequencerFromXml (*toXml (s));
            expect (back.drums.roll == trap.roll && back.drums.length == 64 && back.drums.vel[(size_t) DrumVoice::Perc][60] == 77);
        }

        beginTest ("timing shift moves every hit; timing and velocity jitter stay in bounds and repeat");
        {
            const auto lane = hatsOn ({ 0, 2, 4, 6, 8, 10, 12, 14 });
            Feel shift;
            shift.shiftMs = 10.0f;
            const auto plain = drumHits (lane, 4.0), shifted = drumHits (lane, 4.0, 256, shift);
            expect (plain.size() == shifted.size() && ! plain.empty());
            for (size_t i = 0; i < plain.size() && i < shifted.size(); ++i)
                expectEquals (shifted[i].sample - plain[i].sample, (int64_t) 480, "10 ms = 480 samples");

            // A push (negative shift) moves every hit earlier; the first after play, pushed before the start, plays at
            // the start rather than never (review 2026-10-06 I2).
            Feel push;
            push.shiftMs = -10.0f;
            const auto pushed = drumHits (lane, 4.0, 256, push);               // the next bar's downbeat is pushed into it
            expect (pushed.size() == plain.size() + 1 && pushed[0].sample == 0 && pushed.back().sample == 96000 - 480,
                    juce::String ((int) pushed.size()) + " hits, the first at " + juce::String (pushed.empty() ? -1 : pushed[0].sample));
            for (size_t i = 1; i < plain.size() && i < pushed.size(); ++i)
                expectEquals (plain[i].sample - pushed[i].sample, (int64_t) 480, "pushed 10 ms");
            {
                VibeEngine::Settings st;
                st.key = 9; st.scale = theory::Scale::Minor; st.voicing = theory::Voicing::Triad; st.gate = 0.5f;
                Sequencer seq;
                seq.lanes[0] = makeStyle (16);                // Chord Pump (offbeat chords), plus one on the downbeat
                seq.lanes[0].numSlots = 4;
                seq.lanes[0].steps[0] = seq.lanes[0].steps[2];
                for (int l = 1; l < kLanes; ++l) seq.settings[(size_t) l].enabled = false;
                const auto onTime = midiexport::renderClip (st, seq, 1, true, 120.0, midiexport::laneBit (0));
                st.feel.shiftMs = -10.0f;
                const auto early = midiexport::renderClip (st, seq, 1, true, 120.0, midiexport::laneBit (0));
                // The clip ends before the next bar's pushed downbeat (it is the next bar's), so the notes match one to one.
                expect (! onTime.empty() && early.size() >= onTime.size(), juce::String ((int) early.size()) + " of " + juce::String ((int) onTime.size()) + " notes");
                expect (! early.empty() && early.front().start < 1.0e-9, "the Chords lane's downbeat plays");
                for (size_t i = 0; i < onTime.size() && i < early.size(); ++i)
                    expect (early[i].note == onTime[i].note, "the same chord, pushed: note " + juce::String ((int) i));
            }

            Feel loose;
            loose.timingJitter = 1.0f;
            loose.velocityJitter = 1.0f;
            const auto a = drumHits (lane, 8.0, 256, loose), b = drumHits (lane, 8.0, 256, loose);
            expect (a.size() == b.size());
            expectEquals ((int) a.size(), 16, "every hat plays, a jitter before the start included");
            int moved = 0, louder = 0, softer = 0;
            for (size_t i = 0; i < a.size() && i < b.size(); ++i)
            {
                expect (a[i].sample == b[i].sample && a[i].velocity == b[i].velocity, "deterministic");
                const auto nominal = (int64_t) std::llround ((double) a[i].sample / 12000.0) * 12000;   // its own step
                expect (std::llabs (a[i].sample - nominal) <= 577, juce::String (a[i].sample - nominal) + " samples (12 ms = 576)");
                moved += a[i].sample != nominal ? 1 : 0;
                expect (a[i].velocity >= 70 && a[i].velocity <= 127, juce::String (a[i].velocity));
                louder += a[i].velocity > 100 ? 1 : 0;
                softer += a[i].velocity < 100 ? 1 : 0;
            }
            expect (moved > (int) a.size() / 2 && louder > 0 && softer > 0);
        }

        beginTest ("strum plays a chord step's notes low to high, the strum apart");
        {
            VibeEngine::Settings st;
            st.key = 9; st.scale = theory::Scale::Minor; st.voicing = theory::Voicing::Triad; st.gate = 0.5f;
            Sequencer seq;
            seq.lanes[0] = makeStyle (16);                   // Chord Pump: a chord on every beat
            seq.lanes[0].numSlots = 4;
            for (int l = 1; l < kLanes; ++l) seq.settings[(size_t) l].enabled = false;
            const auto plain = midiexport::renderClip (st, seq, 1, true, 120.0, midiexport::laneBit (0));
            st.feel.strumMs = 20.0f;                         // 0.04 beats at 120 BPM
            const auto strummed = midiexport::renderClip (st, seq, 1, true, 120.0, midiexport::laneBit (0));
            expect (! plain.empty() && plain.size() == strummed.size());
            std::map<double, std::vector<std::pair<int, double>>> chords;   // plain start -> (note, strummed start)
            auto byNote = [] (const std::vector<midiexport::NoteEvent>& v)
            {
                std::map<std::pair<int, int>, double> m;   // (beat, note) -> start
                for (const auto& n : v) m[{ (int) std::floor (n.start + 1.0e-6), n.note }] = n.start;
                return m;
            };
            const auto p = byNote (plain), q = byNote (strummed);
            for (const auto& [key, start] : p)
            {
                const auto it = q.find (key);
                expect (it != q.end());
                if (it != q.end()) chords[start].push_back ({ key.second, it->second - start });
            }
            for (auto& [start, notes] : chords)
            {
                std::sort (notes.begin(), notes.end());
                for (size_t i = 0; i < notes.size(); ++i)
                    expect (std::abs (notes[i].second - 0.04 * (double) i) < 2.0e-3,
                            "beat " + juce::String (start, 2) + " note " + juce::String ((int) i) + ": +" + juce::String (notes[i].second, 4));
            }
        }

        beginTest ("a 64-step melodic pattern keeps steps 33-64 in the set");
        {
            Pattern p = makeStyle (0);
            p.length = 64;
            p.steps[61].on = true;
            p.steps[61].note = 3;
            p.steps[61].velocity = 66;
            const auto back = fromXml (*toXml (p));
            expect (back.length == 64 && back.steps[61].on && back.steps[61].note == 3 && back.steps[61].velocity == 66);
        }
    }
};

static FeelTests feelTests;
