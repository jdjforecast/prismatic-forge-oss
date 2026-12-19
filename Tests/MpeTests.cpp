// PF-045: MPE mode (SPEC 13.2). Lower zone: channel 1 is the master, channels 2-16 carry one finger each. Acceptance:
// an MPE MIDI file's per-note bend has no crosstalk.
#include "TestHelpers.h"
#include "midi/MidiLearn.h"
#include "theory/VibeEngine.h"
#if ! VF_HEADLESS
#include "PluginProcessor.h"
#endif

using namespace vf;

namespace
{
    constexpr double kRate = 48000.0;
    constexpr int kBlock = 256;

    int bendValue (double semitones, double range) { return juce::jlimit (0, 16383, 8192 + (int) std::lround (semitones / range * 8191.0)); }

    // The test file: finger A (note 48) on channel 2 bends up 5 semitones and presses; finger B (note 61, a minor ninth
    // above, so no harmonic of one sits on the other) on channel 3 slides CC 74 down. Both release at 0.6 s.
    // A finger left out leaves an unused controller (CC 3 on channel 16) at each of its times: the engine updates its
    // voices in chunks that start at every MIDI event, so all renders must break at the same samples to add up exactly.
    juce::MidiFile mpeFile (bool withA, bool withB, bool bendA = true, bool pressA = false, bool slideB = false)
    {
        juce::MidiMessageSequence seq;
        bool real = true;
        auto at = [&seq, &real] (juce::MidiMessage m, double seconds)       // 960 ticks / beat at 120 bpm
        {
            if (! real) m = juce::MidiMessage::controllerEvent (16, 3, 0);
            m.setTimeStamp (seconds * 1920.0);
            seq.addEvent (m);
        };
        real = withA;
        {
            at (juce::MidiMessage::pitchWheel (2, 8192), 0.0);
            at (juce::MidiMessage::channelPressureChange (2, 0), 0.0);
            at (juce::MidiMessage::noteOn (2, 48, (juce::uint8) 100), 0.0);
            for (int i = 0; i <= 20; ++i)
            {
                const double t = 0.1 + 0.01 * i;
                if (bendA) at (juce::MidiMessage::pitchWheel (2, bendValue (5.0 * i / 20.0, 48.0)), t);
                if (pressA) at (juce::MidiMessage::channelPressureChange (2, 127 * i / 20), t);
            }
            at (juce::MidiMessage::noteOff (2, 48), 0.6);
        }
        real = withB;
        {
            at (juce::MidiMessage::controllerEvent (3, 74, 64), 0.0);
            at (juce::MidiMessage::noteOn (3, 61, (juce::uint8) 100), 0.0);
            if (slideB)
                for (int i = 0; i <= 20; ++i)
                    at (juce::MidiMessage::controllerEvent (3, 74, 64 - 64 * i / 20), 0.1 + 0.01 * i);
            at (juce::MidiMessage::noteOff (3, 61), 0.6);
        }
        seq.sort();
        juce::MidiFile file;
        file.setTicksPerQuarterNote (960);
        file.addTrack (seq);
        // Through the file format and back, as a host would read it.
        juce::MemoryOutputStream out;
        file.writeTo (out);
        juce::MemoryInputStream in (out.getData(), out.getDataSize(), false);
        juce::MidiFile read;
        read.readFrom (in);
        read.convertTimestampTicksToSeconds();
        return read;
    }

    // Plays the file through the engine (no FX) for 0.8 s. seed: the first voice's seed (B alone takes A's place in a
    // render of both, so it starts at 2 there).
    vftest::Stereo play (const juce::MidiFile& file, const Patch& patch, uint32_t seed = 1)
    {
        SynthEngine engine;
        engine.prepare (kRate, kBlock);
        engine.setSeed (seed);
        const int total = (int) (0.8 * kRate);
        vftest::Stereo out (total);
        auto t = vftest::makeTransport (kRate);
        const auto* track = file.getTrack (0);
        int next = 0;
        juce::AudioBuffer<float> buffer (2, kBlock);
        for (int pos = 0; pos < total; pos += kBlock)
        {
            const int n = std::min (kBlock, total - pos);
            juce::MidiBuffer midi;
            for (; next < track->getNumEvents(); ++next)
            {
                const auto& m = track->getEventPointer (next)->message;
                const int sample = (int) std::lround (m.getTimeStamp() * kRate);
                if (sample >= pos + n)
                    break;
                if (! m.isMetaEvent())
                    midi.addEvent (m, sample - pos);
            }
            juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, n);
            t.ppqAtStart = pos / t.samplesPerBeat();
            engine.process (view, midi, patch, t);
            std::copy (view.getReadPointer (0), view.getReadPointer (0) + n, out.l.data() + pos);
            std::copy (view.getReadPointer (1), view.getReadPointer (1) + n, out.r.data() + pos);
        }
        return out;
    }

    float worstDifference (const vftest::Stereo& both, const vftest::Stereo& a, const vftest::Stereo& b)
    {
        float worst = 0.0f;
        for (size_t i = 0; i < both.l.size(); ++i)
            worst = std::max ({ worst, std::abs (both.l[i] - a.l[i] - b.l[i]), std::abs (both.r[i] - a.r[i] - b.r[i]) });
        return worst;
    }

    // The level of one frequency over [from, to) seconds (Goertzel on the left channel).
    double levelAt (const vftest::Stereo& s, double hz, double from, double to)
    {
        const int a = (int) (from * kRate), b = (int) (to * kRate);
        const double w = 2.0 * juce::MathConstants<double>::pi * hz / kRate, c = 2.0 * std::cos (w);
        double s1 = 0.0, s2 = 0.0;
        for (int i = a; i < b; ++i)
        {
            const double s0 = s.l[(size_t) i] + c * s1 - s2;
            s2 = s1;
            s1 = s0;
        }
        return std::sqrt (std::max (0.0, s1 * s1 + s2 * s2 - c * s1 * s2)) / (b - a);
    }

    double hzOf (double note) { return 440.0 * std::exp2 ((note - 69.0) / 12.0); }

    Patch mpePatch (bool on)
    {
        auto p = Patch::defaults();
        p[P::MpeOn] = on ? 1.0f : 0.0f;
        p[P::AmpR] = 0.05f;
        return p;
    }
}

class MpeTests final : public juce::UnitTest
{
public:
    MpeTests() : juce::UnitTest ("MPE (PF-045)", "Prismatic") {}

    void runTest() override
    {
        beginTest ("an MPE file: per-note bend has no crosstalk (both fingers = each alone, summed)");
        {
            const auto patch = mpePatch (true);
            const auto both = play (mpeFile (true, true), patch);
            const auto a = play (mpeFile (true, false), patch);
            const auto b = play (mpeFile (false, true), patch, 2);
            expect (both.peak() > 0.01f && both.finite());
            const float worst = worstDifference (both, a, b);
            expect (worst < 1.0e-5f, "largest difference " + juce::String (worst, 7));

            // Finger A really bends (48 -> 53) and B stays on 61.
            const double from = 0.35, to = 0.55;
            expect (levelAt (a, hzOf (53.0), from, to) > 10.0 * levelAt (a, hzOf (48.0), from, to), "A bent up 5 semitones");
            expect (levelAt (b, hzOf (61.0), from, to) > 10.0 * levelAt (b, hzOf (66.0), from, to), "B unbent");
        }

        beginTest ("MPE off: every channel is one instrument, so channel 2's bend moves both notes (as before)");
        {
            const auto patch = mpePatch (false);
            const auto both = play (mpeFile (true, true), patch);
            const auto a = play (mpeFile (true, false), patch);
            const auto b = play (mpeFile (false, true), patch, 2);
            expect (worstDifference (both, a, b) > 0.01f, "the bend reaches note B");
        }

        beginTest ("pressure and slide stay on their note; pressure opens that note's filter");
        {
            auto patch = mpePatch (true);
            patch[P::FltCutoff] = 400.0f;
            const auto file = mpeFile (true, true, false, true, true);
            const auto both = play (file, patch);
            const auto a = play (mpeFile (true, false, false, true, false), patch);
            const auto b = play (mpeFile (false, true, false, false, true), patch, 2);
            const float worst = worstDifference (both, a, b);
            expect (worst < 1.0e-5f, "largest difference " + juce::String (worst, 7));

            const auto pressed = play (mpeFile (true, false, false, true, false), patch);
            const auto plain = play (mpeFile (true, false, false, false, false), patch);
            // The fifth harmonic of note 48 (654 Hz) sits above the 400 Hz cutoff: full pressure (+2 octaves) lets it through.
            const double h = 5.0 * hzOf (48.0);
            expect (levelAt (pressed, h, 0.35, 0.55) > 2.0 * levelAt (plain, h, 0.35, 0.55), "pressure opens the filter");

            const auto slid = play (mpeFile (false, true, false, false, true), patch, 2);
            const auto still = play (mpeFile (false, true, false, false, false), patch, 2);
            float diff = 0.0f;
            for (size_t i = 0; i < slid.l.size(); ++i) diff = std::max (diff, std::abs (slid.l[i] - still.l[i]));
            expect (diff > 0.01f, "slide moves the wavetable");
        }

        beginTest ("the master channel bends every note; a member's note-off ends only its own note");
        {
            const auto patch = mpePatch (true);
            SynthEngine engine;
            engine.prepare (kRate, kBlock);
            engine.handleMidi (juce::MidiMessage::noteOn (2, 60, (juce::uint8) 100), patch);
            engine.handleMidi (juce::MidiMessage::noteOn (3, 60, (juce::uint8) 100), patch);   // two fingers on one pitch
            expectEquals (engine.activeVoiceCount(), 2);
            engine.handleMidi (juce::MidiMessage::noteOff (2, 60), patch);
            std::vector<float> l (kBlock), r (kBlock);
            for (int i = 0; i < 40; ++i) engine.render (l.data(), r.data(), kBlock, patch, vftest::makeTransport (kRate));
            expectEquals (engine.activeVoiceCount(), 1, "the channel 3 note still plays");

            // Turning MPE off while it plays: its note-off (any channel) still ends it.
            const auto off = mpePatch (false);
            engine.handleMidi (juce::MidiMessage::noteOff (1, 60), off);
            for (int i = 0; i < 40; ++i) engine.render (l.data(), r.data(), kBlock, off, vftest::makeTransport (kRate));
            expectEquals (engine.activeVoiceCount(), 0);

            // Channel 1 bends both fingers.
            auto bendBoth = [&] (bool masterBend)
            {
                juce::MidiFile f;
                juce::MidiMessageSequence seq;
                auto add = [&seq] (juce::MidiMessage m, double s) { m.setTimeStamp (s); seq.addEvent (m); };
                add (juce::MidiMessage::noteOn (2, 48, (juce::uint8) 100), 0.0);
                add (juce::MidiMessage::noteOn (3, 61, (juce::uint8) 100), 0.0);
                if (masterBend) add (juce::MidiMessage::pitchWheel (1, 16383), 0.1);
                add (juce::MidiMessage::noteOff (2, 48), 0.6);
                add (juce::MidiMessage::noteOff (3, 61), 0.6);
                f.addTrack (seq);
                return play (f, patch);
            };
            const auto bent = bendBoth (true);
            expect (levelAt (bent, hzOf (63.0), 0.3, 0.5) > 10.0 * levelAt (bent, hzOf (61.0), 0.3, 0.5), "B follows the master bend (+2)");
            expect (levelAt (bent, hzOf (50.0), 0.3, 0.5) > 10.0 * levelAt (bent, hzOf (48.0), 0.3, 0.5), "A follows the master bend (+2)");
        }

       #if ! VF_HEADLESS   // needs the processor (not in the headless build)
        beginTest ("through the plug-in: two fingers on one pitch are two notes; lifting one leaves the other (review I1)");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.setPlayConfigDetails (0, 2, kRate, kBlock);
            proc.prepareToPlay (kRate, kBlock);
            auto set = [&proc] (P p, float v) { auto* prm = proc.getParam (p); prm->setValueNotifyingHost (spec (p).normalise (v)); };
            set (P::MpeOn, 1.0f);
            set (P::AmpR, 0.01f);
            set (P::RevOn, 0.0f);                                                     // no tail: the voices alone
            juce::AudioBuffer<float> buffer (2, kBlock);
            auto block = [&] (std::initializer_list<juce::MidiMessage> msgs)
            {
                juce::MidiBuffer midi;
                for (const auto& m : msgs) midi.addEvent (m, 0);
                buffer.clear();
                proc.processBlock (buffer, midi);
                return buffer.getMagnitude (0, kBlock);
            };
            for (int i = 0; i < 8; ++i) block ({});                                   // parameters settle
            block ({ juce::MidiMessage::noteOn (2, 60, (juce::uint8) 100) });
            block ({ juce::MidiMessage::noteOn (3, 60, (juce::uint8) 100) });
            for (int i = 0; i < 10; ++i) block ({});
            block ({ juce::MidiMessage::noteOff (2, 60) });                           // finger A lifts
            float level = 0.0f;
            for (int i = 0; i < 40; ++i) level = block ({});                         // well past A's release
            expect (level > 0.01f, "finger B still sounds: " + juce::String (level, 4));
            block ({ juce::MidiMessage::noteOff (3, 60) });
            for (int i = 0; i < 40; ++i) level = block ({});
            expect (level < 1.0e-4f, "and stops when it lifts: " + juce::String (level, 6));
            proc.releaseResources();
        }
       #endif

        beginTest ("Mono + MPE: the note it falls back to plays its own finger's bend (review I2)");
        {
            auto patch = mpePatch (true);
            patch[P::VoiceMode] = (float) (int) VoiceMode::Mono;
            patch[P::Glide] = 0.0f;
            SynthEngine engine;
            engine.prepare (kRate, kBlock);
            vftest::Stereo out ((int) (0.6 * kRate));
            auto t = vftest::makeTransport (kRate);
            engine.handleMidi (juce::MidiMessage::noteOn (2, 48, (juce::uint8) 100), patch);              // A, unbent
            engine.handleMidi (juce::MidiMessage::pitchWheel (3, bendValue (5.0, 48.0)), patch);
            engine.handleMidi (juce::MidiMessage::noteOn (3, 52, (juce::uint8) 100), patch);              // B, bent +5
            for (int pos = 0; pos < out.size(); pos += kBlock)
            {
                if (pos == kBlock * 20)
                    engine.handleMidi (juce::MidiMessage::noteOff (3, 52), patch);                        // B lifts: back to A
                engine.render (out.l.data() + pos, out.r.data() + pos, std::min (kBlock, out.size() - pos), patch, t);
            }
            expect (levelAt (out, hzOf (48.0), 0.3, 0.55) > 10.0 * levelAt (out, hzOf (53.0), 0.3, 0.55), "A plays at 48, unbent");
        }

        beginTest ("the MPE bend range sets how far a note bends (12 semitones)");
        {
            auto patch = mpePatch (true);
            patch[P::MpeBendRange] = 1.0f;                                            // 12 semitones
            juce::MidiMessageSequence seq;
            auto add = [&seq] (juce::MidiMessage m, double sec) { m.setTimeStamp (sec); seq.addEvent (m); };
            add (juce::MidiMessage::pitchWheel (2, bendValue (12.0, 12.0)), 0.0);   // full up
            add (juce::MidiMessage::noteOn (2, 48, (juce::uint8) 100), 0.0);
            add (juce::MidiMessage::noteOff (2, 48), 0.6);
            juce::MidiFile f;
            f.addTrack (seq);
            const auto out = play (f, patch);
            expect (levelAt (out, hzOf (60.0), 0.2, 0.5) > 10.0 * levelAt (out, hzOf (48.0), 0.2, 0.5), "48 bent a full octave");
        }

        beginTest ("macros listen on channel 1 only with MPE on (CC 74 on a member channel is slide)");
        {
            MidiLearn learn;
            learn.arm (P::MacroEnergy);
            juce::MidiBuffer teach;
            teach.addEvent (juce::MidiMessage::controllerEvent (1, 74, 10), 0);
            auto patch = Patch::defaults();
            ControlLayer layer;
            learn.process (teach, patch, layer);
            expectEquals (learn.ccForParam (P::MacroEnergy), 74);

            auto valueAfter = [&] (int channel, bool mpe)
            {
                auto p = Patch::defaults();
                juce::MidiBuffer m;
                m.addEvent (juce::MidiMessage::controllerEvent (1, 74, 0), 0);        // pick the knob up at 0
                learn.process (m, p, layer, nullptr, mpe);
                juce::MidiBuffer move;
                move.addEvent (juce::MidiMessage::controllerEvent (channel, 74, 127), 0);
                learn.process (move, p, layer, nullptr, mpe);
                return p[P::MacroEnergy];
            };
            expectWithinAbsoluteError (valueAfter (2, true), 0.0f, 1.0e-6f, "MPE on: channel 2's CC 74 leaves the macro");
            expectWithinAbsoluteError (valueAfter (1, true), 1.0f, 1.0e-6f, "MPE on: channel 1 moves it");
            expectWithinAbsoluteError (valueAfter (2, false), 1.0f, 1.0e-6f, "MPE off: any channel moves it");
        }

        beginTest ("Vibe: a one-finger chord keeps the finger's channel with MPE on, channel 1 with it off");
        {
            for (bool mpe : { true, false })
            {
                VibeEngine e;
                e.prepare (kRate);
                VibeEngine::Settings s;
                s.on = true; s.key = 0; s.scale = theory::Scale::Major; s.chordMode = 1; s.voicing = theory::Voicing::Triad;
                s.voiceLead = false; s.mpe = mpe;
                Transport t;
                t.sampleRate = kRate;
                EventList in, out, mo;
                in.add (MidiEvent::noteOn (0, 60, 100, 5));
                e.process (in, out, mo, s, t, kBlock, nullptr);
                int ons = 0;
                for (int i = 0; i < out.size(); ++i)
                    if (out[i].isNoteOn())
                    {
                        ++ons;
                        expectEquals ((out[i].bytes[0] & 15) + 1, mpe ? 5 : 1);
                    }
                expectEquals (ons, 3);
                EventList in2, out2;
                in2.add (MidiEvent::noteOff (0, 60, 5));
                e.process (in2, out2, mo, s, t, kBlock, nullptr);
                int offs = 0;
                for (int i = 0; i < out2.size(); ++i)
                    if (out2[i].isNoteOff())
                    {
                        ++offs;
                        expectEquals ((out2[i].bytes[0] & 15) + 1, mpe ? 5 : 1, "the note-off goes where the note went");
                    }
                expectEquals (offs, 3);
            }
        }
    }
};

static MpeTests mpeTests;
