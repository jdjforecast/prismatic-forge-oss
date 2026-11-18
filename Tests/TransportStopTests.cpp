// PF-010: the host's transport stop leaves no hanging sound (SPEC 7.4).
#include <juce_audio_processors/juce_audio_processors.h>
#include "TestHelpers.h"
#include "PluginProcessor.h"

using namespace vf;
using namespace vftest;

namespace
{
    struct FakePlayHead final : juce::AudioPlayHead
    {
        bool hasPosition = true, playing = true;
        double ppq = 0.0, bpm = 120.0;

        juce::Optional<PositionInfo> getPosition() const override
        {
            if (! hasPosition)
                return {};
            PositionInfo info;
            info.setIsPlaying (playing);
            info.setBpm (bpm);
            info.setPpqPosition (ppq);
            info.setTimeSignature (TimeSignature { 4, 4 });
            return info;
        }
    };

    struct Rig
    {
        static constexpr double sr = 48000.0;
        static constexpr int block = 256;

        std::unique_ptr<VibeForgeProcessor> procOwner = std::make_unique<VibeForgeProcessor>();
        VibeForgeProcessor& proc = *procOwner;
        FakePlayHead head;
        juce::AudioBuffer<float> buffer { 2, block };
        juce::MidiBuffer midi;
        std::array<std::array<int, 128>, 16> midiOutOn {};   // note-ons minus note-offs sent by the plugin

        Rig()
        {
            proc.setPlayConfigDetails (0, 2, sr, block);
            proc.prepareToPlay (sr, block);
            proc.setPlayHead (&head);
            midi.ensureSize (4096);
            set (P::RevOn, 0.0f);          // voices only, unless a test turns the effects on
            set (P::DlyOn, 0.0f);
            set (P::AmpA, 0.001f);
            set (P::AmpS, 1.0f);
            set (P::AmpR, 8.0f);           // a long release: a note-off alone would ring for seconds
        }

        void set (P p, float real) { proc.getParam (p)->setValueNotifyingHost (spec (p).normalise (real)); }

        // Renders `blocks` blocks; returns the peak of the whole run. Input MIDI goes into the first block.
        float run (int blocks, std::initializer_list<juce::MidiMessage> in = {})
        {
            float peak = 0.0f;
            for (int b = 0; b < blocks; ++b)
            {
                midi.clear();
                if (b == 0)
                    for (const auto& m : in)
                        midi.addEvent (m, 0);
                proc.processBlock (buffer, midi);
                for (const auto meta : midi)
                {
                    const auto m = meta.getMessage();
                    if (m.isNoteOn()) ++midiOutOn[(size_t) m.getChannel() - 1][(size_t) m.getNoteNumber()];
                    else if (m.isNoteOff()) --midiOutOn[(size_t) m.getChannel() - 1][(size_t) m.getNoteNumber()];
                }
                peak = std::max (peak, buffer.getMagnitude (0, block));
                if (head.playing)
                    head.ppq += block / (sr * 60.0 / head.bpm);
            }
            return peak;
        }

        // Peak of one block rendered `afterMs` after the current position.
        float peakAfter (double afterMs)
        {
            run (std::max (0, (int) (afterMs * 0.001 * sr) / block));
            return run (1);
        }

        bool midiBalanced() const
        {
            for (const auto& ch : midiOutOn)
                for (auto n : ch)
                    if (n > 0) return false;
            return true;
        }
    };

    juce::MidiMessage on (int note) { return juce::MidiMessage::noteOn (1, note, (juce::uint8) 110); }
    juce::MidiMessage off (int note) { return juce::MidiMessage::noteOff (1, note); }
}

class TransportStopTests final : public juce::UnitTest
{
public:
    TransportStopTests() : juce::UnitTest ("Transport stop (PF-010)", "Prismatic") {}

    void runTest() override
    {
        juce::ScopedJuceInitialiser_GUI gui;

        beginTest ("On Stop is an appended session parameter with version hint 2, default Fade Voices");
        {
            expect (spec (P::OnStop).id == "on_stop");
            expectEquals (spec (P::OnStop).versionHint, 2);
            expect (spec (P::OnStop).scope == Scope::Session);
            expectEquals ((int) spec (P::OnStop).def, (int) OnStop::FadeVoices);
            expect (! spec (P::OnStop).automatable);
        }

        beginTest ("stop fades held and releasing voices out within ~5 ms");
        {
            Rig rig;
            expect (rig.run (40, { on (48), on (55), on (60) }) > 0.05f);
            rig.run (2, { off (60) });                          // one note already in its long release
            expect (rig.run (1) > 0.05f);
            rig.head.playing = false;
            const float firstBlock = rig.run (1);               // the fade starts here
            expect (firstBlock > 0.0f);
            const float later = rig.peakAfter (10.0);
            expect (later < 1.0e-3f, "10 ms after stop: " + juce::String (later));
            expect (rig.peakAfter (500.0) < 1.0e-5f);
        }

        beginTest ("without a stop the long release keeps ringing (control)");
        {
            Rig rig;
            rig.run (20, { on (48) });
            rig.run (1, { off (48) });
            expect (rig.peakAfter (200.0) > 0.01f);
        }

        beginTest ("Let Ring: voices release with their own envelope, then end");
        {
            Rig rig;
            rig.set (P::AmpR, 0.4f);
            rig.set (P::OnStop, (float) OnStop::LetRing);
            rig.run (40, { on (48), on (55) });
            rig.head.playing = false;
            rig.run (1);
            expect (rig.peakAfter (20.0) > 0.01f);              // still ringing: no fast fade
            expect (rig.peakAfter (4000.0) < 1.0e-4f);          // but nothing hangs
        }

        beginTest ("Fade Voices keeps the reverb tail; Fade Voices + Clear FX cuts it without a click");
        for (auto mode : { OnStop::FadeVoices, OnStop::FadeVoicesClearFx })
        {
            Rig rig;
            rig.set (P::RevOn, 1.0f);
            rig.set (P::RevMix, 1.0f);
            rig.set (P::RevDecay, 10.0f);
            rig.set (P::OnStop, (float) mode);
            rig.run (80, { on (48), on (60) });
            rig.head.playing = false;

            float maxStep = 0.0f, prev = rig.buffer.getSample (0, Rig::block - 1);
            for (int b = 0; b < 4; ++b)
            {
                rig.run (1);
                for (int i = 0; i < Rig::block; ++i)
                {
                    maxStep = std::max (maxStep, std::abs (rig.buffer.getSample (0, i) - prev));
                    prev = rig.buffer.getSample (0, i);
                }
            }
            const float tail = rig.peakAfter (50.0);
            if (mode == OnStop::FadeVoices)
                expect (tail > 1.0e-3f, "reverb tail rings: " + juce::String (tail));
            else
            {
                expect (tail < 1.0e-6f, "tail cleared: " + juce::String (tail));
                expect (maxStep < 0.2f, "no click: " + juce::String (maxStep));
            }
        }

        beginTest ("Jam chord and pattern lanes stop; MIDI out gets a note-off for every note it was sent");
        {
            Rig rig;
            rig.set (P::VibeOn, 1.0f);
            rig.set (P::PatOn, 1.0f);
            rig.set (P::VibeChords, 2.0f);
            rig.set (P::VibeJam, 1.0f);
            rig.set (P::MidiOut, 1.0f);                         // everything the synth plays goes out on ch 1
            rig.set (P::AmpR, 0.05f);
            auto seq = rig.proc.getSequencer();
            seq.settings[1].enabled = true;                     // bass lane to MIDI out on channel 2
            seq.settings[1].output = vibe::LaneOutput::MidiOut;
            rig.proc.setSequencer (seq);

            rig.run (4, { on (57) });
            rig.run (4, { off (57) });                          // Jam latches the chord
            expect (rig.run (100) > 0.02f, "Jam keeps playing after the key is released");
            rig.head.playing = false;
            rig.run (1);
            expect (rig.peakAfter (1000.0) < 1.0e-4f, "nothing plays after stop (free-running clock)");
            expect (rig.midiBalanced(), "every MIDI note-on sent has its note-off");

            // Playing live while stopped still works (and Jam starts again from the new chord).
            expect (rig.run (20, { on (60) }) > 0.02f);
            rig.run (4, { off (60) });
        }

        beginTest ("only the playing -> stopped edge acts: notes played while stopped keep sounding");
        {
            Rig rig;
            rig.head.playing = false;
            rig.run (4);
            rig.run (4, { on (60) });
            expect (rig.peakAfter (200.0) > 0.05f);
        }

        beginTest ("no position info from the host: nothing happens");
        {
            Rig rig;
            rig.head.hasPosition = false;
            rig.run (10, { on (60) });
            expect (rig.peakAfter (200.0) > 0.05f);
        }

        beginTest ("reset() and releaseResources() hard-clear voices and tails");
        for (int which = 0; which < 2; ++which)
        {
            Rig rig;
            rig.set (P::RevOn, 1.0f);
            rig.set (P::RevMix, 0.8f);
            rig.run (40, { on (48), on (60) });
            if (which == 0) rig.proc.reset();
            else rig.proc.releaseResources();
            expect (rig.run (1) < 1.0e-6f);
        }

        beginTest ("the stop block does not allocate");
        {
            Rig rig;
            rig.set (P::VibeOn, 1.0f);
            rig.set (P::PatOn, 1.0f);
            rig.set (P::VibeChords, 2.0f);
            rig.set (P::MidiOut, 1.0f);
            rig.set (P::OnStop, (float) OnStop::FadeVoicesClearFx);
            rig.run (8, { on (57), on (60) });
            long allocations = 0;
            {
                ScopedAllocCount counter;
                rig.head.playing = false;
                rig.run (4);
                allocations = counter.count();
            }
            expectEquals ((int) allocations, 0);
        }

        beginTest ("state: an older state without on_stop loads the default, not this instance's value");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            juce::MemoryBlock saved;
            proc.getStateInformation (saved);
            auto xml = juce::AudioProcessor::getXmlFromBinary (saved.getData(), (int) saved.getSize());
            expect (xml != nullptr && xml->getIntAttribute ("vfStateVersion") == 2);
            for (auto* e : xml->getChildWithTagNameIterator ("PARAM"))
                if (e->getStringAttribute ("id") == "on_stop")
                {
                    xml->removeChildElement (e, true);
                    break;
                }
            xml->setAttribute ("vfStateVersion", 1);
            juce::MemoryBlock old;
            juce::AudioProcessor::copyXmlToBinary (*xml, old);

            auto otherOwner = std::make_unique<VibeForgeProcessor>(); auto& other = *otherOwner;
            other.getParam (P::OnStop)->setValueNotifyingHost (spec (P::OnStop).normalise ((float) OnStop::LetRing));
            other.setStateInformation (old.getData(), (int) old.getSize());
            expectEquals ((int) other.getApvts().getRawParameterValue ("on_stop")->load(), (int) OnStop::FadeVoices);
        }
    }
};

static TransportStopTests transportStopTests;
