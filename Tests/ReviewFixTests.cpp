// Regression tests for the M1 review findings (docs/reviews/2026-09-24-M1.md).
#include <juce_core/juce_core.h>
#include "TestHelpers.h"
#include "core/PatchApplier.h"
#include "midi/MidiLearn.h"

using namespace vf;
using namespace vftest;

class ReviewFixTests final : public juce::UnitTest
{
public:
    ReviewFixTests() : juce::UnitTest ("M1 review fixes", "M1") {}

    static float sineGainDb (float freq, float depth)
    {
        auto p = Patch::defaults();
        p[P::SqOn] = 1.0f;
        p[P::SqDepth] = depth;
        Squash sq;
        sq.prepare (48000.0, 64);
        std::vector<float> l (64), r (64);
        double inSum = 0, outSum = 0;
        for (int block = 0; block < 1500; ++block)
        {
            for (int i = 0; i < 64; ++i)
            {
                const float x = 0.0316f * std::sin (2.0f * 3.14159265f * freq * (float) (block * 64 + i) / 48000.0f); // -30 dBFS
                l[(size_t) i] = r[(size_t) i] = x;
                if (block > 750) inSum += (double) x * x;
            }
            sq.process (l.data(), r.data(), 64, p);
            if (block > 750)
                for (int i = 0; i < 64; ++i) outSum += (double) l[(size_t) i] * l[(size_t) i];
        }
        return (float) (10.0 * std::log10 (outSum / inSum));
    }

    void runTest() override
    {
        beginTest ("C1: Squash depth never notches the crossovers");
        for (float f : { 60.0f, 120.0f, 400.0f, 2500.0f, 8000.0f })
        {
            const float ref = sineGainDb (f, 0.0f);
            for (float d : { 0.25f, 0.4f, 0.5f, 0.75f, 1.0f })
            {
                const float g = sineGainDb (f, d);
                expect (g - ref > -1.0f, juce::String (f) + " Hz at depth " + juce::String (d) + ": " + juce::String (g - ref) + " dB");
            }
        }

        beginTest ("I3: relative encoder ticks accumulate within and across blocks");
        {
            MidiLearn ml;
            ControlLayer layer;
            Patch cur = Patch::defaults();
            ml.arm (P::MacroTone, CcMode::RelativeTwos);
            {
                juce::MidiBuffer learn;
                learn.addEvent (juce::MidiMessage::controllerEvent (1, 40, 0), 0);   // learn with a zero step
                ml.process (learn, cur, layer);
            }
            for (int block = 1; block <= 3; ++block)
            {
                Patch t = Patch::defaults();
                layer.applyTo (t);                          // processor order: control layer first
                juce::MidiBuffer mb;
                for (int k = 0; k < 10; ++k)
                    mb.addEvent (juce::MidiMessage::controllerEvent (1, 40, 1), k);
                ml.process (mb, t, layer);
                expectWithinAbsoluteError (layer.value[(size_t) idx (P::MacroTone)].load(), 0.5f + 0.1f * (float) block, 1e-3f);
            }
        }

        beginTest ("I5: legato glides only between overlapping notes");
        {
            auto p = Patch::defaults();
            p[P::VoiceMode] = (float) VoiceMode::Legato;
            p[P::Glide] = 0.2f;
            p[P::APos] = 0.0f;                      // sine
            p[P::RevOn] = 0.0f;
            p[P::FltCutoff] = 20000.0f;
            p[P::AmpR] = 0.01f;
            SynthEngine engine;
            engine.prepare (48000.0, 256);
            auto t = makeTransport();
            Stereo out (48000 + 4800);
            engine.noteOn (45, 1.0f, p);           // A2, then released
            engine.render (out.l.data(), out.r.data(), 4800, p, t);
            engine.noteOff (45, p);
            engine.render (out.l.data() + 4800, out.r.data() + 4800, 9600, p, t);
            engine.noteOn (69, 1.0f, p);           // detached A4
            const int start = 14400;
            engine.render (out.l.data() + start, out.r.data() + start, 4800, p, t);
            int crossings = 0;
            for (int i = start + 1; i < start + 4800; ++i)
                if (out.l[(size_t) i - 1] < 0.0f && out.l[(size_t) i] >= 0.0f) ++crossings;
            expect (std::abs (crossings - 44) <= 2, "first 100 ms should be ~440 Hz, crossings: " + juce::String (crossings));
        }

        beginTest ("I6: SVF resonance peak stays within +15 dB");
        for (auto type : { FilterType::LP12, FilterType::LP24, FilterType::HP })
        {
            VoiceFilter f;
            f.prepare (48000.0);
            double inE = 0, outE = 0;
            std::vector<float> l (32), r (32);
            for (int block = 0; block < 1500; ++block)
            {
                for (int i = 0; i < 32; ++i)
                {
                    const float x = 0.1f * std::sin (2.0f * 3.14159265f * 1000.0f * (float) (block * 32 + i) / 48000.0f);
                    l[(size_t) i] = r[(size_t) i] = x;
                    if (block > 750) inE += (double) x * x;
                }
                f.setup (type, 1000.0f, 1.0f, 0.0f);
                f.process (l.data(), r.data(), 32);
                if (block > 750)
                    for (int i = 0; i < 32; ++i) outE += (double) l[(size_t) i] * l[(size_t) i];
            }
            const double peakDb = 10.0 * std::log10 (outE / inE);
            expect (peakDb < 15.0, "filter " + juce::String ((int) type) + " peak " + juce::String (peakDb) + " dB");
        }

        beginTest ("I1/I2: patch applier swaps only at gain 0, per sub-block, seq carried in the slot");
        {
            juce::ScopedJuceInitialiser_GUI gui;     // message-thread assertions need a MessageManager
            PatchApplier a;
            Patch wanted = Patch::defaults();
            wanted[P::FltCutoff] = 321.0f;
            expect (a.request (wanted));
            float lastGain = 1.0f;
            bool swapped = false;
            for (int sb = 0; sb < 100 && ! swapped; ++sb)
            {
                a.audioBeginBlock();
                swapped = a.audioBeginSubBlock (64, 48000.0);
                if (swapped)
                    expectEquals (a.fadeStartGain(), 0.0f);
                else
                    lastGain = a.fadeEndGain();
            }
            expect (swapped);
            expectEquals (lastGain, 0.0f);
            Patch t = Patch::defaults();
            a.audioApplyOverride (t);
            expectEquals (t[P::FltCutoff], 321.0f);

            // cancel: no host sync of the abandoned patch
            PatchApplier b;
            expect (b.request (wanted));
            b.cancel();
            bool synced = false;
            b.messageTick ([&] (const Patch&) { synced = true; });
            expect (! synced);
            b.audioBeginBlock();
            Patch t2 = Patch::defaults();
            b.audioApplyOverride (t2);
            expectEquals (t2[P::FltCutoff], Patch::defaults()[P::FltCutoff]);
            expect (! b.busy());
        }
    }
};

static ReviewFixTests reviewFixTests;
