// PF-041: the drum lane wired into the processor, the VIBE sequencer, Jam and MIDI export.
#include <juce_audio_processors/juce_audio_processors.h>
#include "TestHelpers.h"
#include "PluginProcessor.h"
#include "theory/Jam.h"
#include "theory/MidiExport.h"

using namespace vf;
using namespace vftest;

namespace
{
    struct Head final : juce::AudioPlayHead
    {
        bool playing = true;
        double ppq = 0.0, bpm = 120.0;
        juce::Optional<PositionInfo> getPosition() const override
        {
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
        Head head;
        juce::AudioBuffer<float> buffer { 2, block };
        juce::MidiBuffer midi;
        int64_t clock = 0;
        std::vector<std::pair<int64_t, juce::MidiMessage>> midiOut;
        std::array<std::array<int, 128>, 16> balance {};

        Rig()
        {
            proc.setPlayConfigDetails (0, 2, sr, block);
            proc.prepareToPlay (sr, block);
            proc.setPlayHead (&head);
            midi.ensureSize (4096);
            set (P::RevOn, 0.0f);
        }
        void set (P p, float real) { proc.getParam (p)->setValueNotifyingHost (spec (p).normalise (real)); }
        void drums (std::function<void (vibe::DrumLane&)> change)
        {
            auto s = proc.getSequencer();
            change (s.drums);
            proc.setSequencer (s);
        }
        float run (int blocks)
        {
            float peak = 0.0f;
            for (int b = 0; b < blocks; ++b)
            {
                midi.clear();
                proc.processBlock (buffer, midi);
                for (const auto meta : midi)
                {
                    const auto m = meta.getMessage();
                    midiOut.push_back ({ clock + meta.samplePosition, m });
                    if (m.isNoteOn()) ++balance[(size_t) m.getChannel() - 1][(size_t) m.getNoteNumber()];
                    else if (m.isNoteOff()) --balance[(size_t) m.getChannel() - 1][(size_t) m.getNoteNumber()];
                }
                peak = std::max (peak, buffer.getMagnitude (0, block));
                clock += block;
                if (head.playing)
                    head.ppq += block / (sr * 60.0 / head.bpm);
            }
            return peak;
        }
        bool balanced() const
        {
            for (const auto& ch : balance) for (auto n : ch) if (n != 0) return false;
            return true;
        }
    };
}

class DrumLaneTests final : public juce::UnitTest
{
public:
    DrumLaneTests() : juce::UnitTest ("Drum lane (PF-041)", "Prismatic") {}

    void runTest() override
    {
        juce::ScopedJuceInitialiser_GUI gui;

        beginTest ("the drum lane plays in sync with the host: kicks exactly on every beat (MIDI ch 10) and audible from the kit");
        {
            Rig rig;
            rig.drums ([] (vibe::DrumLane& d) { d = vibe::makeDrumStyle (0, d); d.enabled = true; d.output = vibe::DrumOutput::Both; });
            const float peak = rig.run ((int) (2.0 * Rig::sr / Rig::block));        // 2 s = 4 beats at 120 BPM
            expect (peak > 0.05f, "kit audible, peak " + juce::String (peak));
            std::vector<int64_t> kicks;
            for (const auto& [at, m] : rig.midiOut)
                if (m.isNoteOn() && m.getChannel() == 10 && m.getNoteNumber() == 36)
                    kicks.push_back (at);
            expect (kicks.size() >= 4, "kicks " + juce::String ((int) kicks.size()));
            const int64_t beat = (int64_t) (Rig::sr * 60.0 / 120.0);
            for (size_t i = 0; i < std::min<size_t> (kicks.size(), 4); ++i)
                expectEquals ((int) kicks[i], (int) ((int64_t) i * beat), "kick " + juce::String ((int) i));
        }

        beginTest ("transport stopped and no keys held: the drums stay silent");
        {
            Rig rig;
            rig.head.playing = false;
            rig.drums ([] (vibe::DrumLane& d) { d = vibe::makeDrumStyle (0, d); d.enabled = true; d.output = vibe::DrumOutput::Both; });
            expect (rig.run (100) < 1.0e-6f);
            expect (rig.midiOut.empty());
        }

        beginTest ("stop: the drums fade out and every drum MIDI note gets its note-off");
        {
            Rig rig;
            rig.drums ([] (vibe::DrumLane& d) { d = vibe::makeDrumStyle (1, d); d.enabled = true; d.output = vibe::DrumOutput::Both; });
            rig.run (40);
            rig.head.playing = false;
            rig.run (1);
            rig.run ((int) (0.02 * Rig::sr / Rig::block) + 1);
            expect (rig.run (2) < 1.0e-4f, "silent after the stop fade");
            expect (rig.balanced());
        }

        beginTest ("level and FX send: level 0 is silent; the send puts the drums through the synth's effects");
        {
            Rig silent;
            silent.drums ([] (vibe::DrumLane& d) { d = vibe::makeDrumStyle (0, d); d.enabled = true; d.level = 0.0f; });
            expect (silent.run (100) < 1.0e-6f);

            // Reverb fully wet: with send 0 the drums are dry; with send 1 they come back reverberated.
            float dry = 0.0f, wet = 0.0f;
            for (float send : { 0.0f, 1.0f })
            {
                Rig rig;
                rig.set (P::RevOn, 1.0f);
                rig.set (P::RevMix, 1.0f);
                rig.set (P::RevDecay, 6.0f);
                rig.drums ([send] (vibe::DrumLane& d) { d = vibe::makeDrumStyle (13, d); d.enabled = true; d.fxSend = send; });
                rig.run ((int) (2.3 * Rig::sr / Rig::block));        // one-drop: a hit at beat 2 (1.0 s)
                // Level 0.8 s after that hit: dry kick is gone, the reverb tail is not.
                (send == 0.0f ? dry : wet) = rig.run (4);
            }
            expect (wet > 10.0f * dry + 1.0e-4f, "wet " + juce::String (wet, 5) + " vs dry " + juce::String (dry, 5));
        }

        beginTest ("drum lane saved in the set: level, FX send, grid");
        {
            vibe::Sequencer s;
            s.drums = vibe::makeDrumStyle (5, s.drums);
            s.drums.enabled = true;
            s.drums.fxSend = 0.4f;
            s.drums.level = 0.6f;
            s.drums.vel[2][7] = 50;
            s.drums.edited = true;
            const auto back = vibe::sequencerFromXml (*vibe::toXml (s));
            expect (back.drums == s.drums);
        }

        beginTest ("Jam picks the drum style from tempo and genre; a drawn grid is kept");
        {
            jam::Context c;
            c.genre = Genre::Reggaeton;
            c.bpm = 95.0;
            expectEquals (jam::plan (c).drumStyle, 5);                   // Dembow
            c.genre = Genre::Generic;
            c.bpm = 124.0;
            expectEquals (jam::plan (c).drumStyle, 2);                   // House
            c.bpm = 140.0;
            expectEquals (jam::plan (c).drumStyle, 1);                   // Techno
            vibe::Sequencer s;
            s.drums.vel[0][3] = 99;
            s.drums.edited = true;
            jam::configure (s, c);
            expectEquals ((int) s.drums.vel[0][3], 99);
            expect (jam::plan (c).summary.contains ("drums: Techno"));
        }

        beginTest ("MIDI export: the drum lane on its own track (channel 10), round trip");
        {
            auto d = vibe::makeDrumStyle (0, {});
            const auto notes = midiexport::renderDrumClip (d, 1);
            int kicks = 0;
            for (const auto& n : notes)
                if (n.note == 36) { expectWithinAbsoluteError (std::fmod (n.start, 1.0), 0.0, 1.0e-9); ++kicks; }
            expectEquals (kicks, 4);

            const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("pf041-test");
            dir.createDirectory();
            const auto file = midiexport::writeTracks ({ { "Chords", { { 0.0, 1.0, 60, 100 } }, 1 }, { "Drums", notes, 10 } },
                                                       120.0, "test", dir);
            juce::FileInputStream in (file);
            juce::MidiFile mf;
            expect (in.openedOk() && mf.readFrom (in));
            expectEquals (mf.getNumTracks(), 2);
            int drumChannelNotes = 0;
            for (int i = 0; i < mf.getTrack (1)->getNumEvents(); ++i)
                if (const auto& m = mf.getTrack (1)->getEventPointer (i)->message; m.isNoteOn() && m.getChannel() == 10)
                    ++drumChannelNotes;
            expectEquals (drumChannelNotes, (int) notes.size());
            expectEquals ((int) midiexport::read (file).size(), (int) notes.size() + 1);
            dir.deleteRecursively();
        }

        beginTest ("drums playing: processBlock does not allocate");
        {
            Rig rig;
            rig.drums ([] (vibe::DrumLane& d) { d = vibe::makeDrumStyle (3, d); d.enabled = true; d.output = vibe::DrumOutput::Both; d.fxSend = 0.5f; });
            rig.run (8);
            rig.midiOut.reserve (100000);
            long allocations = 0;
            {
                ScopedAllocCount counter;
                rig.run (60);
                allocations = counter.count();
            }
            expectEquals ((int) allocations, 0);
        }
    }
};

static DrumLaneTests drumLaneTests;
