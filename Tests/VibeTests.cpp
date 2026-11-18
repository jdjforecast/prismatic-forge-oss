#include <juce_core/juce_core.h>
#include "TestHelpers.h"
#include "theory/VibeEngine.h"
#include "theory/VibeDescriber.h"
#include "theory/MidiExport.h"
#include "theory/Jam.h"
#include "theory/ChordSuggester.h"

using namespace vf;
using namespace vftest;

namespace
{
    struct Note { int sample, note; bool on; int channel = 1; };

    std::vector<Note> notesOf (const EventList& list, int offset = 0)
    {
        std::vector<Note> v;
        for (int i = 0; i < list.size(); ++i)
            if (list[i].isNoteOn() || list[i].isNoteOff())
                v.push_back ({ list[i].sample + offset, list[i].note(), list[i].isNoteOn(), (list[i].bytes[0] & 15) + 1 });
        return v;
    }

    // A sequencer that plays one pattern on the Chords lane (the other lanes off), with its chord track.
    vibe::Sequencer single (const vibe::Pattern& p)
    {
        vibe::Sequencer s;
        s.lanes[0] = p;
        s.settings[0] = {};
        for (int l = 1; l < vibe::kLanes; ++l) s.settings[(size_t) l].enabled = false;
        s.numSlots = p.numSlots;
        s.slotBeats = p.slotBeats;
        s.slots = p.slots;
        s.seed = p.seed;
        return s;
    }

    Transport transportAt (double ppq, bool playing = true, double bpm = 120.0, double sr = 44100.0)
    {
        Transport t;
        t.sampleRate = sr;
        t.bpm = bpm;
        t.ppqAtStart = ppq;
        t.playing = playing;
        return t;
    }

    // Runs blocks of `block` samples from ppq 0 for `seconds`, with the given input events per block.
    struct Runner
    {
        VibeEngine engine;
        double sr = 44100.0, bpm = 120.0, ppq = 0.0;
        int block = 512;
        bool exactPpq = false;         // the host reports position from its sample clock (as Live does)
        int64_t clock = 0;
        std::vector<Note> out, midi;
        std::deque<VibeEngine::CapturedNote> captured;

        Runner() { engine.prepare (sr); }

        void run (const VibeEngine::Settings& s, const vibe::Sequencer* seq, int blocks, std::vector<MidiEvent> input = {})
        {
            for (int b = 0; b < blocks; ++b)
            {
                EventList in, o, mo;
                for (auto e : input)
                    if (e.sample >= clock && e.sample < clock + block) { e.sample -= (int) clock; in.add (e); }
                engine.process (in, o, mo, s, transportAt (ppq, true, bpm, sr), block, seq);
                for (auto n : notesOf (o, (int) clock)) out.push_back (n);
                for (auto n : notesOf (mo, (int) clock)) midi.push_back (n);
                VibeEngine::CapturedNote buf[256];
                for (int n; (n = engine.popCaptured (buf, 256)) > 0;)
                    captured.insert (captured.end(), buf, buf + n);
                clock += block;
                ppq = exactPpq ? (double) clock / (sr * 60.0 / bpm) : ppq + block / (sr * 60.0 / bpm);
            }
        }
        void run (const VibeEngine::Settings& s, const vibe::Pattern* p, int blocks, std::vector<MidiEvent> input = {})
        {
            const auto seq = single (*p);
            run (s, &seq, blocks, std::move (input));
        }
    };
}

class VibeTests final : public juce::UnitTest
{
public:
    VibeTests() : juce::UnitTest ("Vibe engine", "M5") {}

    void runTest() override
    {
        beginTest ("exact host positions: triplet and swung steps are never dropped at block edges (review I1)");
        for (double bpm : { 125.0, 100.0, 128.0 })
            for (int rate : { 2, 4 })                     // 1/8T, 1/16T
                for (float swing : { 0.0f, 0.5f })
                {
                    std::vector<std::vector<Note>> results;
                    for (int block : { 32, 64, 128, 256, 512 })
                    {
                        vibe::Pattern p;
                        p.length = 16;
                        for (auto& st : p.steps) { st = {}; st.on = true; st.note = 0; st.gate = 0.5f; }
                        const auto seq = single (p);
                        VibeEngine::Settings s;
                        s.on = true; s.patternOn = true; s.lock = false; s.stepBeats = VibeEngine::rateToBeats (rate);
                        s.swing = swing; s.gate = 1.0f;
                        Runner r;
                        r.sr = 48000.0; r.bpm = bpm; r.block = block; r.exactPpq = true;
                        r.engine.prepare (r.sr);
                        const double beats = 32.0;                            // 8 bars
                        const int total = (int) (beats * r.sr * 60.0 / bpm);
                        r.run (s, &seq, total / block, { MidiEvent::noteOn (0, 60, 100) });
                        std::vector<Note> ons;
                        for (auto n : r.out) if (n.on && n.sample < (total / block) * block) ons.push_back (n);
                        results.push_back (ons);
                    }
                    const auto sb = VibeEngine::rateToBeats (rate);
                    const auto lastBlockEnd = [&] (int block) { return (int) (32.0 * 48000.0 * 60.0 / bpm) / block * block; };
                    for (size_t i = 0; i < results.size(); ++i)
                    {
                        const int block = std::array<int, 5> { 32, 64, 128, 256, 512 }[i];
                        // Steps whose (swung) time falls before the end of the last block.
                        int expected = 0;
                        for (int64_t k = 0;; ++k)
                        {
                            const double time = (double) k * sb + ((k & 1) != 0 ? swing * 0.5 * sb : 0.0);
                            if ((int64_t) std::llround (time * 48000.0 * 60.0 / bpm) >= lastBlockEnd (block)) break;
                            ++expected;
                        }
                        expectEquals ((int) results[i].size(), expected, juce::String (bpm) + " BPM rate " + juce::String (rate) + " swing "
                                                                             + juce::String (swing) + " block " + juce::String (block));
                    }
                    // The same notes at the same samples whatever the block size (over the common span).
                    const size_t common = results.back().size();
                    for (size_t i = 0; i + 1 < results.size(); ++i)
                        for (size_t k = 0; k < std::min (common, results[i].size()); ++k)
                            if (results[i][k].sample != results.back()[k].sample || results[i][k].note != results.back()[k].note)
                            {
                                expect (false, "sequence differs at note " + juce::String ((int) k) + " (block index " + juce::String ((int) i) + ")");
                                break;
                            }
                }

        beginTest ("swing keeps ties: Sustain holds the chord, slides stay legato (review I3)");
        for (float swing : { 0.0f, 0.3f, 0.6f })
        {
            const auto p = vibe::makeStyle (18);           // Sustain
            const auto seq = single (p);
            VibeEngine::Settings s;
            s.on = true; s.patternOn = true; s.lock = false; s.swing = swing; s.stepBeats = 0.25;
            Runner r;
            r.bpm = 124.0;
            r.run (s, &seq, (int) (16.0 * 44100.0 * 60.0 / 124.0) / 512,
                   { MidiEvent::noteOn (0, 57, 100), MidiEvent::noteOn (0, 60, 100), MidiEvent::noteOn (0, 64, 100) });
            int ons = 0;
            for (auto n : r.out) ons += n.on ? 1 : 0;
            expectEquals (ons, 3, "swing " + juce::String (swing));
        }

        beginTest ("off: notes pass through untouched");
        {
            VibeEngine e;
            e.prepare (44100.0);
            EventList in, out, mo;
            in.add (MidiEvent::noteOn (10, 61, 100));
            in.add (MidiEvent::noteOff (300, 61));
            e.process (in, out, mo, {}, transportAt (0.0), 512, nullptr);
            const auto n = notesOf (out);
            expect (n.size() == 2 && n[0].note == 61 && n[0].sample == 10 && ! n[1].on && n[1].sample == 300);
        }

        beginTest ("scale lock snaps to the key");
        {
            VibeEngine e;
            e.prepare (44100.0);
            VibeEngine::Settings s;
            s.on = true; s.key = 9; s.scale = theory::Scale::Minor; s.lock = true;
            EventList in, out, mo;
            in.add (MidiEvent::noteOn (0, 68, 100));       // G# -> G in A minor
            e.process (in, out, mo, s, transportAt (0.0), 512, nullptr);
            const auto n = notesOf (out);
            expect (n.size() == 1 && n[0].note == 67);
        }

        beginTest ("one-finger chords release exactly what they played, even after a key change");
        {
            VibeEngine e;
            e.prepare (44100.0);
            VibeEngine::Settings s;
            s.on = true; s.key = 9; s.scale = theory::Scale::Minor; s.chordMode = 1; s.voicing = theory::Voicing::Triad; s.voiceLead = false;
            EventList in, out, mo;
            in.add (MidiEvent::noteOn (0, 57, 100));       // A -> Am
            e.process (in, out, mo, s, transportAt (0.0), 512, nullptr);
            auto on = notesOf (out);
            expectEquals ((int) on.size(), 3);
            std::set<int> played;
            for (auto& n : on) played.insert (n.note);
            expect (played == std::set<int> { 57, 60, 64 });

            s.key = 0; s.scale = theory::Scale::Major;    // key changes while the key is held
            EventList in2, out2;
            in2.add (MidiEvent::noteOff (5, 57));
            e.process (in2, out2, mo, s, transportAt (0.0), 512, nullptr);
            std::set<int> released;
            for (auto& n : notesOf (out2)) if (! n.on) released.insert (n.note);
            expect (released == played, "every generated note is released, nothing else");
        }

        beginTest ("white keys play the degrees of the key");
        {
            VibeEngine e;
            e.prepare (44100.0);
            VibeEngine::Settings s;
            s.on = true; s.key = 9; s.scale = theory::Scale::Minor; s.chordMode = 2; s.voicing = theory::Voicing::Triad; s.voiceLead = false;
            EventList in, out, mo;
            in.add (MidiEvent::noteOn (0, 65, 100));       // F = 4th white key = degree iv (Dm)
            e.process (in, out, mo, s, transportAt (0.0), 512, nullptr);
            std::set<int> pcs;
            for (auto& n : notesOf (out)) pcs.insert (n.note % 12);
            expect (pcs == std::set<int> { 2, 5, 9 }, "D F A");
        }

        beginTest ("two keys sharing a note don't cut each other");
        {
            VibeEngine e;
            e.prepare (44100.0);
            VibeEngine::Settings s;
            s.on = true; s.key = 0; s.scale = theory::Scale::Major; s.chordMode = 1; s.voicing = theory::Voicing::Triad; s.voiceLead = false;
            EventList in, out, mo;
            in.add (MidiEvent::noteOn (0, 60, 100));       // C E G
            in.add (MidiEvent::noteOn (10, 64, 100));      // E G B (shares E... voiced near 64)
            in.add (MidiEvent::noteOff (100, 60));
            e.process (in, out, mo, s, transportAt (0.0), 512, nullptr);
            // Whatever remains held by the second key must not have received a note-off.
            std::map<int, int> balance;
            for (auto& n : notesOf (out)) balance[n.note] += n.on ? 1 : -1;
            int sounding = 0;
            for (auto [note, b] : balance) sounding += b > 0 ? 1 : 0;
            expectEquals (sounding, 3);
        }

        beginTest ("pattern: steps land on exact sample offsets at 120 BPM / 44.1 kHz");
        {
            Runner r;
            auto p = vibe::makeStyle (0);                  // Arp Up, 16ths
            VibeEngine::Settings s;
            s.on = true; s.patternOn = true; s.stepBeats = 0.25; s.gate = 0.5f; s.lock = false;
            r.run (s, &p, 150, { MidiEvent::noteOn (0, 60, 100), MidiEvent::noteOn (0, 64, 100), MidiEvent::noteOn (0, 67, 100) });
            // A 16th at 120 BPM = 5512.5 samples.
            std::vector<Note> ons;
            for (auto& n : r.out) if (n.on) ons.push_back (n);
            expect (ons.size() >= 6);
            for (size_t i = 0; i < std::min<size_t> (ons.size(), 12); ++i)
                expect (std::abs (ons[i].sample - (int) ((double) i * 5512.5)) <= 1, "step " + juce::String ((int) i) + " at " + juce::String (ons[i].sample));
            expect (ons[0].note == 60 && ons[1].note == 64 && ons[2].note == 67 && ons[3].note == 60, "arp up");
            // Every note-on has its note-off after gate x step gate (0.5 x 0.8 of a 16th).
            for (size_t i = 0; i + 1 < r.out.size(); ++i)
                if (r.out[i].on)
                    for (size_t k = i + 1; k < r.out.size(); ++k)
                        if (! r.out[k].on && r.out[k].note == r.out[i].note)
                        {
                            expect (std::abs ((r.out[k].sample - r.out[i].sample) - 2205) <= 2);
                            break;
                        }
        }

        beginTest ("pattern: swing delays the odd steps");
        {
            Runner r;
            auto p = vibe::makeStyle (0);
            VibeEngine::Settings s;
            s.on = true; s.patternOn = true; s.stepBeats = 0.25; s.swing = 0.5f; s.lock = false;
            r.run (s, &p, 100, { MidiEvent::noteOn (0, 60, 100) });
            std::vector<int> ons;
            for (auto& n : r.out) if (n.on) ons.push_back (n.sample);
            expect (ons.size() >= 4);
            // swing 0.5 -> odd steps 25 % of a step late
            expect (std::abs (ons[1] - (int) (5512.5 * 1.25)) <= 1, juce::String (ons[1]));
            expect (std::abs (ons[2] - 11025) <= 1);
        }

        beginTest ("pattern: stops when the keys are released, loop wraps don't double-trigger");
        {
            VibeEngine e;
            e.prepare (44100.0);
            const auto p = single (vibe::makeStyle (0));
            VibeEngine::Settings s;
            s.on = true; s.patternOn = true; s.lock = false;
            EventList in, out, mo;
            in.add (MidiEvent::noteOn (0, 60, 100));
            e.process (in, out, mo, s, transportAt (0.0), 512, &p);
            int total = (int) notesOf (out).size();
            // Loop back to the start of the bar: the step at ppq 0 plays again.
            EventList none, o2;
            e.process (none, o2, mo, s, transportAt (4.0 - 512 / 22050.0), 512, &p);
            e.process (none, o2, mo, s, transportAt (0.0), 512, &p);
            int onsAtZero = 0;
            for (auto& n : notesOf (o2)) if (n.on && n.sample == 0) ++onsAtZero;
            expectEquals (onsAtZero, 1);
            EventList off, o3;
            off.add (MidiEvent::noteOff (100, 60));
            e.process (off, o3, mo, s, transportAt (0.1), 512, &p);
            // After the release, everything sounding is released and nothing new starts.
            EventList o4;
            e.process (none, o4, mo, s, transportAt (0.5), 512 * 20, &p);
            for (auto& n : notesOf (o4)) expect (! n.on);
            expect (total > 0);
        }

        beginTest ("pattern: slides overlap the next note (legato), probability is deterministic");
        {
            Runner r;
            auto p = vibe::makeStyle (14);                 // Acid Line: slides + accents
            VibeEngine::Settings s;
            s.on = true; s.patternOn = true; s.gate = 0.5f; s.lock = false;
            r.run (s, &p, 200, { MidiEvent::noteOn (0, 45, 100) });
            // Some note-on arrives while a different note is still sounding.
            std::map<int, bool> sounding;
            bool overlap = false;
            for (auto& n : r.out)
            {
                if (n.on) { for (auto& [k, v] : sounding) if (v && k != n.note) overlap = true; sounding[n.note] = true; }
                else sounding[n.note] = false;
            }
            expect (overlap, "slide steps overlap");

            auto prob = vibe::makeStyle (0);
            for (auto& st : prob.steps) st.probability = 0.5f;
            prob.seed = 42;
            Runner a, b;
            a.run (s, &prob, 172, { MidiEvent::noteOn (0, 60, 100) });   // one bar = 16 steps
            b.run (s, &prob, 172, { MidiEvent::noteOn (0, 60, 100) });
            expect (a.out.size() == b.out.size() && ! a.out.empty());
            int onsA = 0;
            for (auto& n : a.out) onsA += n.on ? 1 : 0;
            expect (onsA > 3 && onsA < 14, juce::String (onsA) + " of 16 steps played");
        }

        beginTest ("chord track: plays the slot chords with the transport, no keys needed");
        {
            Runner r;
            auto p = vibe::makeStyle (16);                 // Chord Pump
            p.numSlots = 2; p.slotBeats = 4.0f; p.slots = { 0, 5, -1, -1, -1, -1, -1, -1 };   // i, VI
            VibeEngine::Settings s;
            s.on = true; s.patternOn = true; s.source = VibeEngine::Source::ChordTrack;
            s.key = 9; s.scale = theory::Scale::Minor; s.voicing = theory::Voicing::Triad; s.lock = false;
            r.run (s, &p, 200);                             // ~2.3 s = more than one bar at 120
            std::set<int> first, second;
            for (auto& n : r.out)
                if (n.on) (n.sample < 88200 ? first : second).insert (n.note % 12);
            expect (first == std::set<int> { 9, 0, 4 }, "bar 1: Am");
            expect (second == std::set<int> { 5, 9, 0 }, "bar 2: F");
        }

        beginTest ("no allocation while processing");
        {
            VibeEngine e;
            e.prepare (44100.0);
            vibe::Sequencer p;                             // four lanes, two of them to MIDI out, Jam latch
            for (auto& ls : p.settings) ls.enabled = true;
            p.settings[1].output = vibe::LaneOutput::MidiOut;
            p.settings[2].output = vibe::LaneOutput::Both;
            p.settings[3].rate = 1;
            VibeEngine::Settings s;
            s.on = true; s.patternOn = true; s.chordMode = 1; s.jam = true;
            EventList in, out, mo;
            in.add (MidiEvent::noteOn (0, 60, 100));
            in.add (MidiEvent::noteOff (300, 60));
            e.process (in, out, mo, s, transportAt (0.0), 512, &p);
            ScopedAllocCount count;
            for (int b = 1; b < 50; ++b)
            {
                EventList none;
                e.process (none, out, mo, s, transportAt (b * 512 / 22050.0), 512, &p);
            }
            expectEquals ((int) count.count(), 0);
        }

        beginTest ("lanes: two lanes at different rates, one to the synth and one to MIDI out");
        {
            Runner r;
            vibe::Sequencer seq = single (vibe::makeStyle (0));   // Chords lane: Arp Up in 16ths on the synth
            seq.settings[1].enabled = true;                        // Bass lane: Offbeat Bass in 8ths, MIDI ch 2
            seq.settings[1].output = vibe::LaneOutput::MidiOut;
            seq.settings[1].channel = 2;
            seq.settings[1].rate = 1;
            VibeEngine::Settings s;
            s.on = true; s.patternOn = true; s.stepBeats = 0.25; s.gate = 0.5f; s.lock = false;
            r.run (s, &seq, 200, { MidiEvent::noteOn (0, 60, 100), MidiEvent::noteOn (0, 64, 100), MidiEvent::noteOn (0, 67, 100) });

            int synthOns = 0, midiOns = 0;
            for (auto& n : r.out)
                if (n.on)
                {
                    ++synthOns;
                    const double steps = n.sample / 5512.5;
                    expect (std::abs (steps - std::round (steps)) * 5512.5 <= 1.0, "synth on a 16th: " + juce::String (n.sample));
                    expectEquals (n.channel, 1);
                }
            std::map<int, int> balance;
            for (auto& n : r.midi)
            {
                expectEquals (n.channel, 2, "bass lane on its channel");
                balance[n.note] += n.on ? 1 : -1;
                if (! n.on) continue;
                ++midiOns;
                const double steps = n.sample / 11025.0;
                expect (std::abs (steps - std::round (steps)) * 11025.0 <= 1.0, "bass on an 8th: " + juce::String (n.sample));
            }
            expect (synthOns >= 12 && midiOns >= 2, juce::String (synthOns) + " / " + juce::String (midiOns));
            for (auto [note, b] : balance) expect (b == 0 || b == 1, "MIDI out note-ons and offs balance");

            // The same bass lane on the synth instead: it joins the synth events, MIDI out stays empty.
            Runner r2;
            seq.settings[1].output = vibe::LaneOutput::Synth;
            r2.run (s, &seq, 200, { MidiEvent::noteOn (0, 60, 100), MidiEvent::noteOn (0, 64, 100), MidiEvent::noteOn (0, 67, 100) });
            int ons2 = 0;
            for (auto& n : r2.out) ons2 += n.on ? 1 : 0;
            expect (r2.midi.empty() && ons2 > synthOns);
        }

        beginTest ("lanes: disabled lanes are silent, Both plays the synth and MIDI out together");
        {
            Runner r;
            vibe::Sequencer seq = single (vibe::makeStyle (0));
            seq.settings[0].enabled = false;
            seq.settings[2].enabled = true;
            seq.settings[2].output = vibe::LaneOutput::Both;
            seq.settings[2].channel = 3;
            seq.settings[2].octave = 1;
            VibeEngine::Settings s;
            s.on = true; s.patternOn = true; s.lock = false;
            r.run (s, &seq, 100, { MidiEvent::noteOn (0, 48, 100) });
            std::vector<std::pair<int, int>> synthOns, midiOns;
            for (auto& n : r.out) if (n.on) synthOns.push_back ({ n.sample, n.note });
            for (auto& n : r.midi) if (n.on) { midiOns.push_back ({ n.sample, n.note }); expectEquals (n.channel, 3); }
            expect (! synthOns.empty() && synthOns == midiOns, "Both = same notes, same time");
            for (auto& [t, note] : synthOns) expect (note >= 60, "lane octave +1");
        }

        beginTest ("default note lengths are musical (review I4): 125 BPM, Gate at its default");
        {
            struct Want { int style; double minMs, maxMs; const char* name; };
            const Want wants[] { { 10, 55, 100, "Techno Stab" }, { 9, 90, 160, "UK Garage" }, { 16, 150, 240, "Chord Pump" },
                                 { 7, 90, 160, "Dembow" }, { 6, 55, 100, "Trance Gate" }, { 13, 70, 110, "Pluck Sequence" },
                                 { 4, 140, 240, "Offbeat Bass" }, { 0, 80, 120, "Arp Up" } };
            for (const auto& w : wants)
            {
                Runner r;
                r.bpm = 125.0;
                const auto seq = single (vibe::makeStyle (w.style));
                VibeEngine::Settings s;                                      // gate = the default (1.0)
                s.on = true; s.patternOn = true; s.lock = false;
                r.run (s, &seq, 200, { MidiEvent::noteOn (0, 57, 100), MidiEvent::noteOn (0, 60, 100), MidiEvent::noteOn (0, 64, 100) });
                std::map<int, int> startOf;
                double shortest = 1.0e9, longest = 0.0;
                for (auto& n : r.out)
                {
                    if (n.on) startOf[n.note] = n.sample;
                    else if (startOf.count (n.note))
                    {
                        const double ms = (n.sample - startOf[n.note]) * 1000.0 / 44100.0;
                        shortest = std::min (shortest, ms);
                        longest = std::max (longest, ms);
                        startOf.erase (n.note);
                    }
                }
                expect (shortest >= w.minMs && longest <= w.maxMs,
                        juce::String (w.name) + ": " + juce::String (shortest, 0) + "-" + juce::String (longest, 0) + " ms");
            }
        }

        beginTest ("one key, chords off: the pattern plays its chord from the scale, not octaves (review I5)");
        {
            Runner r;
            const auto seq = single (vibe::makeStyle (13));                   // Pluck Sequence
            VibeEngine::Settings s;
            s.on = true; s.patternOn = true; s.lock = true; s.key = 9; s.scale = theory::Scale::Minor;
            r.run (s, &seq, 180, { MidiEvent::noteOn (0, 45, 100) });           // A2
            std::set<int> pcs;
            int lowest = 128, highest = 0;
            for (auto& n : r.out)
                if (n.on) { pcs.insert (n.note % 12); lowest = std::min (lowest, n.note); highest = std::max (highest, n.note); }
            expect (pcs == std::set<int> { 9, 0, 4 }, "A C E");
            expect (highest - lowest <= 24 + 7, "within 2 octaves and a 5th");

            Runner outside;                                                     // a note outside the scale
            auto s2 = s;
            s2.lock = false;
            outside.run (s2, &seq, 180, { MidiEvent::noteOn (0, 46, 100) });  // A#2 in A minor
            std::set<int> pcs2;
            for (auto& n : outside.out) if (n.on) pcs2.insert (n.note % 12);
            expect (pcs2 == std::set<int> { 10, 5 }, "root and 5th");
        }

        beginTest ("long notes: a lane's notes last (almost) the whole step");
        {
            auto lengths = [] (float minGate)
            {
                Runner r;
                auto seq = single (vibe::makeStyle (13));                  // Pluck Sequence: short notes
                seq.settings[0].minGate = minGate;
                VibeEngine::Settings s;
                s.on = true; s.patternOn = true; s.gate = 0.5f; s.lock = false;
                r.run (s, &seq, 100, { MidiEvent::noteOn (0, 57, 100), MidiEvent::noteOn (0, 60, 100), MidiEvent::noteOn (0, 64, 100) });
                std::vector<int> out;
                std::map<int, int> startOf;
                for (auto& n : r.out)
                {
                    if (n.on) startOf[n.note] = n.sample;
                    else if (startOf.count (n.note)) { out.push_back (n.sample - startOf[n.note]); startOf.erase (n.note); }
                }
                return out;
            };
            const double step = 5512.5;                                    // a 16th at 120 BPM
            const auto shortNotes = lengths (0.0f), longNotes = lengths (0.9f);
            expect (! shortNotes.empty() && ! longNotes.empty());
            for (auto l : shortNotes) expect (l < 0.5 * step, "pattern length " + juce::String (l));
            for (auto l : longNotes)  expect (l >= 0.85 * step && l <= step, "long note " + juce::String (l));
        }

        beginTest ("jam gives slow sounds room: long notes for leads, slower lanes for slow attacks");
        {
            const auto lead = jam::plan ({ Role::Lead, Genre::Generic, 124.0, 0.005f });
            expectEquals (lead.synthLane, 2);
            expectWithinAbsoluteError (lead.minGates[2], 0.9f, 1.0e-6f);
            expectEquals (lead.rates[2], -1);
            expect (lead.summary.contains ("long notes"), lead.summary);
            expectWithinAbsoluteError (lead.minGates[1], 0.0f, 1.0e-6f, "the MIDI companion keeps its pattern lengths");

            const auto pluck = jam::plan ({ Role::Pluck, Genre::Generic, 124.0, 0.002f });
            expectWithinAbsoluteError (pluck.minGates[2], 0.0f, 1.0e-6f, "plucks stay short");

            // 1/16 at 124 BPM = 121 ms: a 100 ms attack needs 1/8, a 400 ms attack needs 1/4.
            const auto swell = jam::plan ({ Role::Pluck, Genre::Generic, 124.0, 0.1f });
            expectEquals (swell.rates[2], 1);
            expect (swell.minGates[2] > 0.9f);
            expect (swell.summary.contains ("1/8"), swell.summary);
            expectEquals (jam::plan ({ Role::Keys, Genre::Generic, 124.0, 0.4f }).rates[0], 0);
            expect (jam::plan ({ Role::Keys, Genre::Generic, 124.0, 0.04f }).minGates[0] > 0.0f, "a 40 ms attack gets long notes");

            const auto pad = jam::plan ({ Role::Pad, Genre::Generic, 124.0, 0.8f });
            expectEquals (pad.styles[0], 18);                              // Sustain already holds the chord
            expectEquals (pad.rates[0], -1);
            expectWithinAbsoluteError (jam::plan ({ Role::Kick, Genre::Generic, 124.0, 0.3f }).minGates[3], 0.0f, 1.0e-6f);

            // The attack re-plans only when it changes class, not on every small knob move.
            expect (jam::Context { Role::Lead, Genre::Generic, 124.0, 0.003f } == jam::Context { Role::Lead, Genre::Generic, 124.0, 0.01f });
            expect (! (jam::Context { Role::Lead, Genre::Generic, 124.0, 0.003f } == jam::Context { Role::Lead, Genre::Generic, 124.0, 0.3f }));

            vibe::Sequencer seq;
            jam::configure (seq, { Role::Lead, Genre::Generic, 124.0, 0.003f });
            expectWithinAbsoluteError (seq.settings[2].minGate, 0.9f, 1.0e-6f);
            jam::configure (seq, { Role::Pluck, Genre::Generic, 124.0, 0.003f });
            expectWithinAbsoluteError (seq.settings[2].minGate, 0.0f, 1.0e-6f, "a new sound resets it");
        }

        beginTest ("bass lane follows the chord roots, not the lowest voiced note");
        {
            Runner r;
            vibe::Sequencer seq = single (vibe::makeStyle (16));
            seq.settings[0].enabled = false;
            seq.settings[1].enabled = true;                        // Offbeat Bass: chord note 0, one octave down
            seq.numSlots = 4;
            seq.slots = { 0, 5, 3, 4, -1, -1, -1, -1 };            // Am F Dm Em
            VibeEngine::Settings s;
            s.on = true; s.patternOn = true; s.source = VibeEngine::Source::ChordTrack; s.voiceLead = true;
            s.key = 9; s.scale = theory::Scale::Minor; s.voicing = theory::Voicing::Seventh; s.lock = false;
            r.run (s, &seq, 4 * 172);                               // 4 bars at 120 BPM (172 blocks < 1 bar)
            std::array<std::set<int>, 4> perBar;
            for (auto& n : r.out)
                if (n.on) perBar[(size_t) juce::jlimit (0, 3, n.sample / 88200)].insert (n.note % 12);
            expect (perBar[0] == std::set<int> { 9 }, "bar 1: A");
            expect (perBar[1] == std::set<int> { 5 }, "bar 2: F");
            expect (perBar[2] == std::set<int> { 2 }, "bar 3: D");
            expect (perBar[3] == std::set<int> { 4 }, "bar 4: E");

            // Held chord keys: the root of the chord key, wherever the voicing puts it.
            Runner k;
            auto held = seq;
            VibeEngine::Settings hs = s;
            hs.source = VibeEngine::Source::HeldKeys;
            hs.chordMode = 2;
            k.run (hs, &held, 173, { MidiEvent::noteOn (0, 65, 100) });        // F key = iv = Dm
            std::set<int> bassPcs;
            for (auto& n : k.out) if (n.on) bassPcs.insert (n.note % 12);
            expect (bassPcs == std::set<int> { 2 }, "Dm key -> D bass");
        }

        beginTest ("changing the rate (1/32 -> 1/4 -> 1/16) never stalls the pattern");
        {
            Runner r;
            const auto seq = single (vibe::makeStyle (0));
            VibeEngine::Settings s;
            s.on = true; s.patternOn = true; s.lock = false; s.jam = true;
            s.stepBeats = VibeEngine::rateToBeats (5);                        // 1/32
            r.run (s, &seq, 400, { MidiEvent::noteOn (0, 60, 100), MidiEvent::noteOff (1000, 60) });
            for (int rate : { 0, 3 })                                         // 1/4, then 1/16
            {
                s.stepBeats = VibeEngine::rateToBeats (rate);
                r.out.clear();
                r.run (s, &seq, 200);                                         // ~2.3 s
                int ons = 0;
                for (auto& n : r.out) ons += n.on ? 1 : 0;
                expect (ons >= (rate == 0 ? 3 : 12), "rate " + juce::String (rate) + ": " + juce::String (ons) + " notes");
            }
        }

        beginTest ("ties and timing are identical at every block size (64 ... 2048)");
        {
            auto seq = single (vibe::makeStyle (14));              // Acid Line: slides, ties, accents
            seq.settings[1].enabled = true;
            seq.lanes[1] = vibe::makeStyle (18);                   // Sustain: a tie on every step
            seq.settings[1].output = vibe::LaneOutput::MidiOut;
            VibeEngine::Settings s;
            s.on = true; s.patternOn = true; s.gate = 0.5f; s.lock = false; s.chordMode = 1;
            s.key = 9; s.scale = theory::Scale::Minor; s.voicing = theory::Voicing::Triad;
            std::vector<Note> reference, referenceMidi;
            for (int block : { 64, 256, 512, 1024, 2048 })
            {
                Runner r;
                r.block = block;
                r.run (s, &seq, 176400 / block, { MidiEvent::noteOn (0, 57, 100), MidiEvent::noteOn (100000, 62, 100),
                                                  MidiEvent::noteOff (99000, 57), MidiEvent::noteOff (170000, 62) });
                // No note shorter than the 4 ms minimum (a tie cut short by an early note-off).
                std::map<int, int> startOf;
                for (auto& n : r.out)
                {
                    if (n.on) startOf[n.note] = n.sample;
                    else if (startOf.count (n.note))
                    {
                        expect (n.sample - startOf[n.note] >= 176, "block " + juce::String (block) + ": note " + juce::String (n.note)
                                                                 + " lasted " + juce::String (n.sample - startOf[n.note]) + " samples");
                        startOf.erase (n.note);
                    }
                }
                // The sustained lane holds each chord: one note-on per chord tone per chord.
                int midiOns = 0;
                for (auto& n : r.midi) midiOns += n.on ? 1 : 0;
                expectEquals (midiOns, 6, "block " + juce::String (block));
                if (reference.empty()) { reference = r.out; referenceMidi = r.midi; continue; }
                expectEquals ((int) r.out.size(), (int) reference.size(), "block " + juce::String (block));
                for (size_t i = 0; i < std::min (r.out.size(), reference.size()); ++i)
                    expect (r.out[i].note == reference[i].note && r.out[i].on == reference[i].on
                            && std::abs (r.out[i].sample - reference[i].sample) <= 1, "block " + juce::String (block) + " event " + juce::String ((int) i));
            }
        }

        beginTest ("jam: a chord keeps playing after release until the next chord");
        {
            Runner r;
            const auto seq = single (vibe::makeStyle (16));      // Chord Pump
            VibeEngine::Settings s;
            s.on = true; s.patternOn = true; s.lock = false; s.jam = true;
            s.chordMode = 1; s.key = 9; s.scale = theory::Scale::Minor; s.voicing = theory::Voicing::Triad; s.voiceLead = false;
            // Am pressed briefly, then (2 s later) Dm.
            r.run (s, &seq, 400, { MidiEvent::noteOn (0, 57, 100), MidiEvent::noteOff (2000, 57),
                                   MidiEvent::noteOn (88200, 62, 100), MidiEvent::noteOff (90000, 62) });
            std::set<int> early, late;
            int laterOns = 0;
            for (auto& n : r.out)
            {
                if (! n.on) continue;
                if (n.sample > 20000 && n.sample < 88200) { early.insert (n.note % 12); ++laterOns; }
                if (n.sample > 100000) late.insert (n.note % 12);
            }
            expect (laterOns > 3, "Am kept looping after release");
            expect (early == std::set<int> { 9, 0, 4 }, "Am");
            expect (late == std::set<int> { 2, 5, 9 }, "Dm replaced it");

            // Jam off: the latched chord stops.
            auto off = s;
            off.jam = false;
            r.out.clear();
            r.run (off, &seq, 100);
            int onsAfter = 0;
            for (auto& n : r.out) onsAfter += n.on ? 1 : 0;
            expectEquals (onsAfter, 0);
        }

        beginTest ("capture: keys played, the result, or one lane");
        {
            Runner r;
            vibe::Sequencer seq = single (vibe::makeStyle (16));
            seq.settings[1].enabled = true;
            seq.settings[1].output = vibe::LaneOutput::MidiOut;
            VibeEngine::Settings s;
            s.on = true; s.patternOn = true; s.lock = false; s.chordMode = 1;
            s.key = 9; s.scale = theory::Scale::Minor; s.voicing = theory::Voicing::Triad; s.voiceLead = false;
            r.run (s, &seq, 360, { MidiEvent::noteOn (0, 57, 100), MidiEvent::noteOff (170000, 57) });   // ~2 bars held
            const auto keys = midiexport::fromCaptured (r.captured, 4, 4.0, midiexport::kKeysPlayed);
            expectEquals ((int) keys.size(), 1);
            expect (! keys.empty() && keys[0].note == 57, "exactly the key pressed");
            const auto result = midiexport::fromCaptured (r.captured, 4, 4.0, midiexport::kResult);
            const auto chords = midiexport::fromCaptured (r.captured, 4, 4.0, midiexport::laneBit (0));
            const auto bass = midiexport::fromCaptured (r.captured, 4, 4.0, midiexport::laneBit (1));
            expect (! chords.empty() && ! bass.empty());
            expectEquals ((int) result.size(), (int) (chords.size() + bass.size()));
            for (const auto& n : result) expect (n.length > 0.0 && n.length < 4.0);
        }

        beginTest ("jam plans lanes from the sound, tempo and genre");
        {
            const auto pad = jam::plan ({ Role::Pad, Genre::Generic, 124.0 });
            expectEquals (pad.synthLane, 0);
            expectEquals (pad.companionLane, 1);
            expectEquals (pad.styles[0], 18);                         // Sustain: pads hold the chord
            expectEquals (pad.styles[1], 4);                          // Offbeat Bass
            expectEquals (jam::plan ({ Role::Keys, Genre::Generic, 124.0 }).styles[0], 16);   // Chord Pump
            const auto reese = jam::plan ({ Role::Reese, Genre::Generic, 174.0 });
            expectEquals (reese.synthLane, 1);
            expectEquals (reese.companionLane, 0);
            expectEquals (reese.styles[1], 15);                       // Reese Roll
            const auto pluck = jam::plan ({ Role::Pluck, Genre::Reggaeton, 95.0 });
            expectEquals (pluck.synthLane, 2);
            expectEquals (pluck.styles[0], 7);                        // Dembow
            expectEquals (jam::plan ({ Role::AcidBass, Genre::Generic, 132.0 }).styles[1], 14);
            expect (pad.summary.contains ("124 BPM") && pad.summary.contains ("Chords"), pad.summary);
            expect (pad.summary.startsWith (juce::String::fromUTF8 ("Jam \xc2\xb7 124")), "middle dot is UTF-8: " + pad.summary);

            vibe::Sequencer seq;
            auto custom = vibe::makeStyle (0);
            custom.steps[1].on = ! custom.steps[1].on;
            custom.edited = true;
            seq.lanes[1] = custom;
            const auto r = jam::configure (seq, { Role::Pad, Genre::Generic, 174.0 });
            expect (seq.lanes[1] == custom, "edited grids are kept");
            expect (r.summary.contains ("Bass (your grid)"), "the summary names the user's grid: " + r.summary);
            for (int l = 0; l < vibe::kLanes; ++l)
                expect (seq.settings[(size_t) l].enabled == (l == r.synthLane || l == r.companionLane));
            expect (seq.settings[0].output == vibe::LaneOutput::Synth && seq.settings[1].output == vibe::LaneOutput::MidiOut);
            expect (seq.settings[2].output == vibe::LaneOutput::Synth && seq.settings[3].output == vibe::LaneOutput::Synth,
                    "lanes Jam turns off keep their output");
            expectEquals ((int) seq.settings[0].rate, 1, "half-time chords at 174");
            expect (jam::Context { Role::Pad, Genre::Generic, 124.0 } == jam::Context { Role::Pad, Genre::Generic, 126.0 }, "same band");
            expect (! (jam::Context { Role::Pad, Genre::Generic, 124.0 } == jam::Context { Role::Pad, Genre::Generic, 140.0 }));
        }

        beginTest ("white keys: a black key plays a borrowed chord (C# = the major V in A minor)");
        {
            VibeEngine e;
            e.prepare (44100.0);
            VibeEngine::Settings s;
            s.on = true; s.key = 9; s.scale = theory::Scale::Minor; s.chordMode = 2; s.voicing = theory::Voicing::Triad; s.voiceLead = false;
            EventList in, out, mo;
            in.add (MidiEvent::noteOn (0, 61, 100));
            e.process (in, out, mo, s, transportAt (0.0), 512, nullptr);
            std::set<int> pcs;
            for (auto& n : notesOf (out)) pcs.insert (n.note % 12);
            expect (pcs == std::set<int> { 4, 8, 11 }, "E G# B");
        }

        beginTest ("describe the vibe: the chord track plays exactly the chords the summary names (30 descriptions)");
        {
            const char* texts[] {
                "dark reggaeton in F# minor", "happy house chords", "dreamy ambient pads", "mysterious techno", "epic cinematic trance",
                "sad lofi chords", "soulful deep house in F", "uk garage 2 step", "liquid dnb", "melodic techno in A minor",
                "phonk", "trap in C# minor", "afro house groove", "amapiano log drum vibes", "jazzy boom bap",
                "epic dramatic progression", "sunny summer house", "villain theme in D minor", "trance arp", "acid line in A",
                "progressive house pluck", "hard techno stabs", "future bass chords", "dembow", "drill in G minor",
                "chill lofi in E dorian", "big room anthem", "moody deep house", "uplifting trance in F major", "cinematic ambient",
            };
            int bad = 0;
            for (auto* text : texts)
            {
                const auto d = theory::describeVibe (text, 7);
                VibeEngine::Settings s;
                s.key = d.key; s.scale = d.scale; s.voicing = theory::Voicing::Triad; s.voiceLead = false; s.gate = 1.0f;
                vibe::Sequencer seq;
                seq.numSlots = d.pattern.numSlots; seq.slotBeats = 4.0f; seq.slots = d.pattern.slots;
                const auto notes = midiexport::renderClip (s, seq, d.pattern.numSlots, false);
                for (int bar = 0; bar < d.pattern.numSlots; ++bar)
                {
                    uint16_t mask = 0;
                    int lowest = 128;
                    for (const auto& n : notes)
                        if (n.start >= bar * 4.0 - 1.0e-6 && n.start < bar * 4.0 + 1.0)
                        {
                            mask |= (uint16_t) (1u << (n.note % 12));
                            lowest = std::min (lowest, n.note);
                        }
                    theory::Chord heard;
                    const bool known = theory::identifyChord (mask, lowest, heard);
                    const auto named = theory::slotChord (d.key, d.scale, d.pattern.slots[(size_t) bar]);
                    const bool match = known && heard.root == named.root && heard.isMinor() == named.isMinor();
                    if (! match) ++bad;
                    expect (match, juce::String (text) + " bar " + juce::String (bar + 1) + ": summary " + named.name()
                                   + ", heard " + (known ? heard.name() : juce::String ("?")));
                    // (summaries list chords when the text asks for a progression or a pattern)
                    const bool listsChords = d.summary.contains (theory::slotChord (d.key, d.scale, d.pattern.slots[0]).nameIn (d.key, d.scale) + " ");
                    if (listsChords)
                        expect (d.summary.contains (named.nameIn (d.key, d.scale)), d.summary);
                }
            }
            expectEquals (bad, 0);

            // "Epic" is natural minor with a major V - no augmented III+ from harmonic minor.
            const auto epic = theory::describeVibe ("epic cinematic trance", 3);
            expect (epic.scale == theory::Scale::Minor, epic.summary);
            expect (! epic.summary.contains ("aug"), epic.summary);
        }

        beginTest ("styles and describer details (review m5, m6, m14)");
        {
            const auto dembow = vibe::makeStyle (7);
            std::vector<int> on;
            for (int i = 0; i < dembow.length; ++i) if (dembow.steps[(size_t) i].on) on.push_back (i);
            expect (on == std::vector<int> { 0, 3, 4, 6, 8, 11, 12, 14 }, "dembow on 0 3 4 6 / 8 11 12 14");
            expectEquals (theory::describeVibe ("uk drill in G minor").rate, 3, "16 steps at 1/16, not 1/16T");
            expectEquals (theory::describeVibe ("melodic techno bassline").patternStyle, 5, "a bass style when a bassline is asked for");
            expectEquals (theory::describeVibe ("acid bassline").patternStyle, 14);
        }

        beginTest ("describe the vibe");
        {
            auto d = theory::describeVibe ("dark reggaeton in F# minor");
            expect (d.key == 6 && d.scale == theory::Scale::Minor && d.keyFromText);
            expect (d.genre == Genre::Reggaeton);
            expectEquals (d.patternStyle, 7);                                // Dembow
            expectEquals ((int) d.progression.size(), 4);
            for (const auto& c : d.progression)
                expect (theory::inScale (c.root + c.third(), 6, theory::Scale::Minor), c.name());
            expect (d.summary.startsWith ("F# minor"), d.summary);
            logMessage (d.summary);

            auto happy = theory::describeVibe ("happy house chords");
            expect (happy.scale == theory::Scale::Major, happy.summary);
            expect (happy.genre == Genre::DeepHouse || happy.genre == Genre::TechHouse);

            expect (theory::describeVibe ("dreamy ambient pads").scale == theory::Scale::Lydian);
            expect (theory::describeVibe ("mysterious techno").scale == theory::Scale::Phrygian);
            expectEquals (theory::describeVibe ("acid line in A").patternStyle, 14);
            expectEquals (theory::describeVibe ("trance arp").patternStyle, 0);
            const auto dnb = theory::describeVibe ("liquid dnb");
            expect (dnb.bpmHint == 174 && dnb.pattern.numSlots == 4);
        }

        beginTest ("generate clip: pattern over the chord track, and held chords");
        {
            VibeEngine::Settings s;
            s.key = 9; s.scale = theory::Scale::Minor; s.voicing = theory::Voicing::Triad; s.gate = 0.5f;
            auto p = vibe::makeStyle (16);                  // Chord Pump: 4 hits per bar
            p.numSlots = 4; p.slots = { 0, 5, 3, 4, -1, -1, -1, -1 };       // Am F Dm Em
            const auto notes = midiexport::renderClip (s, single (p), 4, true);
            expectEquals ((int) notes.size(), 4 * 4 * 3);
            for (const auto& n : notes)
                expect (n.start >= 0.0 && n.start + n.length <= 16.0 + 1.0e-6);
            std::set<int> bar2;
            for (const auto& n : notes) if (n.start >= 4.0 && n.start < 8.0) bar2.insert (n.note % 12);
            expect (bar2 == std::set<int> { 5, 9, 0 }, "bar 2 is F");

            const auto held = midiexport::renderClip (s, single (p), 4, false);
            expectEquals ((int) held.size(), 4 * 3);
            for (const auto& n : held) expect (n.length > 3.5 && n.length <= 4.0, juce::String (n.length));
        }

        beginTest ("MIDI file round trip and capture window");
        {
            std::vector<midiexport::NoteEvent> notes { { 0.0, 1.0, 57, 100 }, { 0.0, 1.0, 60, 90 }, { 1.5, 0.25, 64, 127 }, { 3.0, 0.5, 69, 80 } };
            const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("vf-midi-test");
            dir.deleteRecursively();
            const auto file = midiexport::write (notes, 124.0, "Test Clip", dir);
            expect (file.existsAsFile() && file.hasFileExtension ("mid"));
            const auto back = midiexport::read (file);
            expectEquals ((int) back.size(), 4);
            for (size_t i = 0; i < std::min (back.size(), notes.size()); ++i)
            {
                expectWithinAbsoluteError (back[i].start, notes[i].start, 1.0 / 960.0);
                expectWithinAbsoluteError (back[i].length, notes[i].length, 3.0 / 960.0);
                expectEquals (back[i].note, notes[i].note);
                expectEquals (back[i].velocity, notes[i].velocity);
            }
            // A second export never overwrites the first.
            const auto file2 = midiexport::write (notes, 124.0, "Test Clip", dir);
            expect (file2 != file && file.existsAsFile());
            dir.deleteRecursively();

            // Capture: the last 4 bars, starting on a bar line.
            std::deque<VibeEngine::CapturedNote> cap;
            for (int beat = 0; beat < 40; ++beat)
            {
                cap.push_back ({ beat + 0.0, 60, 100, true });
                cap.push_back ({ beat + 0.5, 60, 0, false });
            }
            const auto last4 = midiexport::fromCaptured (cap, 4);
            expectEquals ((int) last4.size(), 16);
            expectWithinAbsoluteError (last4.front().start, 0.0, 1.0e-9);
            expectWithinAbsoluteError (last4.back().start, 15.0, 1.0e-9);
        }

        beginTest ("pattern XML round trip");
        {
            auto p = vibe::makeStyle (14);
            p.steps[3].probability = 0.3f;
            p.slots = { 0, 3, 4, 5, -1, -1, -1, -1 };
            p.edited = true;
            const auto back = vibe::fromXml (*vibe::toXml (p));
            expect (back == p);
        }

        beginTest ("sequencer XML round trip, and sets saved before lanes");
        {
            vibe::Sequencer seq;
            seq.lanes[2].steps[5].accent = true;
            seq.lanes[2].edited = true;
            seq.settings[1] = { true, vibe::LaneOutput::Both, 9, -1, 1, 0.9f };
            seq.settings[3].enabled = true;
            seq.numSlots = 3;
            seq.slotBeats = 2.0f;
            seq.slots = { 4, 3, 0, -1, -1, -1, -1, -1 };
            seq.seed = 77;
            expect (vibe::sequencerFromXml (*vibe::toXml (seq)) == seq);

            // An old single <Pattern> becomes the Chords lane plus the chord track.
            auto old = vibe::makeStyle (7);
            old.numSlots = 2;
            old.slots = { 0, 5, -1, -1, -1, -1, -1, -1 };
            const auto fromOld = vibe::sequencerFromXml (*vibe::toXml (old));
            expect (fromOld.lanes[0] == old);
            expect (fromOld.numSlots == 2 && fromOld.slots == old.slots);
            expect (fromOld.settings[0].enabled && ! fromOld.settings[1].enabled && ! fromOld.settings[2].enabled);
        }
    }
};

static VibeTests vibeTests;
