// XY morph and Dice (B4).
#include <juce_audio_processors/juce_audio_processors.h>
#include "TestHelpers.h"
#include "PluginProcessor.h"
#include "core/Morph.h"
#include "ai/PatchGenerator.h"

using namespace vf;
using namespace vftest;

class MorphTests final : public juce::UnitTest
{
public:
    MorphTests() : juce::UnitTest ("Morph and Dice", "M7b") {}

    static void setParam (VibeForgeProcessor& p, P param, float real)
    {
        p.getParam (param)->setValueNotifyingHost (spec (param).normalise (real));
    }

    static morph::Corners darkBright()
    {
        morph::Corners c;
        for (auto& p : c.p)
        {
            p = Patch::defaults();
            p[P::AmpS] = 1.0f; p[P::FltEnvAmt] = 0.0f; p[P::FltKeytrack] = 0.0f; p[P::RevOn] = 0.0f;
            p[P::FltType] = (float) FilterType::LP24;
        }
        c.p[0][P::FltCutoff] = 200.0f;
        c.p[1][P::FltCutoff] = 12000.0f;
        c.p[2][P::FltCutoff] = 200.0f;
        c.p[3][P::FltCutoff] = 12000.0f;
        return c;
    }

    // RMS of the first difference over the RMS of the signal: a simple brightness measure.
    static double brightness (const juce::AudioBuffer<float>& b, int from)
    {
        double d = 0.0, e = 0.0;
        const float* l = b.getReadPointer (0);
        for (int i = from + 1; i < b.getNumSamples(); ++i)
        {
            d += (double) (l[i] - l[i - 1]) * (l[i] - l[i - 1]);
            e += (double) l[i] * l[i];
        }
        return e > 0.0 ? std::sqrt (d / e) : 0.0;
    }

    void runTest() override
    {
        juce::ScopedJuceInitialiser_GUI gui;
        morph::warm();

        beginTest ("blend: corners exact, glides in normalised space, other params untouched");
        {
            for (float x : { 0.0f, 0.3f, 1.0f })
                for (float y : { 0.0f, 0.6f, 1.0f })
                {
                    const auto w = morph::weights (x, y);
                    expectWithinAbsoluteError (w[0] + w[1] + w[2] + w[3], 1.0f, 1.0e-6f);
                }
            auto c = darkBright();
            c.p[3][P::ATable] = 3.0f;
            Patch t = Patch::defaults();
            t[P::VibeKey] = 7.0f; t[P::MacroEnergy] = 0.9f;
            morph::blend (c, 1.0f, 1.0f, t);
            expectWithinAbsoluteError (t[P::FltCutoff], 12000.0f, 1.0f);
            expectEquals (t[P::ATable], 3.0f);
            expectEquals (t[P::VibeKey], 7.0f);
            expectEquals (t[P::MacroEnergy], 0.9f);
            morph::blend (c, 0.5f, 0.0f, t);
            expect (t[P::FltCutoff] > 400.0f && t[P::FltCutoff] < 4000.0f, "log-ish midpoint: " + juce::String (t[P::FltCutoff]));
            expectEquals (t[P::ATable], c.p[1][P::ATable]);          // nearest corner (B)
        }

        beginTest ("blend: effects fade through their mix, modulation routes through their amount");
        {
            morph::Corners c;
            c.p.fill (Patch::defaults());
            c.p[0][P::RevOn] = 1.0f; c.p[0][P::RevMix] = 0.4f;
            c.p[1][P::RevOn] = 0.0f; c.p[1][P::RevMix] = 0.9f;
            c.p[0][P::M1Src] = (float) ModSrc::Lfo1; c.p[0][P::M1Dst] = (float) ModDst::Cutoff; c.p[0][P::M1Amt] = 0.8f;
            Patch t = Patch::defaults();
            morph::blend (c, 0.5f, 0.0f, t);
            expect (t.on (P::RevOn));
            expectWithinAbsoluteError (t[P::RevMix], 0.2f, 1.0e-3f);   // the off corner contributes no mix
            morph::blend (c, 1.0f, 0.0f, t);
            expect (! t.on (P::RevOn));
            morph::blend (c, 0.25f, 0.0f, t);
            expectEquals (t.choice (P::M1Src), (int) ModSrc::Lfo1);
            expectWithinAbsoluteError (t[P::M1Amt], 0.6f, 1.0e-4f);
            morph::blend (c, 0.75f, 0.0f, t);
            expectEquals (t.choice (P::M1Src), (int) ModSrc::Off);
            expectWithinAbsoluteError (t[P::M1Amt], 0.0f, 1.0e-6f);
        }

        beginTest ("dice: 0 = same, deterministic, grows with amount, tuning / locks / level kept, renders");
        {
            SoundIntent in;
            in.role[(size_t) Role::Pluck] = 1.0f;
            const auto base = generator::makeOne (in, Role::Pluck, Genre::Generic, 3, 0.0f, 0.0f, false, {}).patch;
            expectEquals (Patch::normalisedDistance (morph::dice (base, 0.0f, 5), base), 0.0f);
            expectEquals (Patch::normalisedDistance (morph::dice (base, 0.5f, 5), morph::dice (base, 0.5f, 5)), 0.0f);
            double small = 0.0, big = 0.0;
            for (uint32_t s = 1; s <= 20; ++s)
            {
                small += Patch::normalisedDistance (morph::dice (base, 0.15f, s), base);
                big += Patch::normalisedDistance (morph::dice (base, 0.8f, s), base);
            }
            expect (big > 2.0 * small && small > 0.0, "distance " + juce::String (small) + " -> " + juce::String (big));
            for (uint32_t s = 1; s <= 20; ++s)
            {
                const auto d = morph::dice (base, 1.0f, s, LockFilter);
                for (auto prm : { P::AOct, P::ASemi, P::BOct, P::BSemi, P::VoiceMode, P::MasterGain, P::PatchLevel })
                    expectEquals (d[prm], base[prm]);
                for (auto prm : { P::FltType, P::FltCutoff, P::FltRes, P::FltEnvAmt })
                    expectEquals (d[prm], base[prm]);
                if (s <= 4)
                {
                    const auto out = renderNote (d, 60, 0.3, 0.6);
                    expect (out.finite() && out.peak() > 1.0e-3f && out.peak() < 8.0f, "dice render peak " + juce::String (out.peak()));
                }
            }
        }

        beginTest ("corners round-trip through the plugin state");
        {
            auto c = darkBright();
            c.p[2][P::RevType] = (float) ReverbType::Spring;
            const auto xml = morph::toXml (c);
            const auto back = morph::fromXml (*xml, Patch::defaults());
            expect (back.has_value());
            for (size_t k = 0; k < 4; ++k)
                expectEquals (Patch::normalisedDistance (back->p[k], c.p[k]), 0.0f);
        }

        beginTest ("processor: the pad position is heard, no allocation, Morph off keeps the sound");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.setPlayConfigDetails (0, 2, 48000.0, 512);
            proc.prepareToPlay (48000.0, 512);

            // Restore a state with corners (dark left, bright right), then switch Morph on.
            juce::MemoryBlock state;
            proc.getStateInformation (state);
            auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
            expect (xml != nullptr);
            xml->addChildElement (morph::toXml (darkBright()).release());
            juce::MemoryBlock withMorph;
            juce::AudioProcessor::copyXmlToBinary (*xml, withMorph);
            proc.setStateInformation (withMorph.getData(), (int) withMorph.getSize());
            expect (proc.hasMorphCorners());
            setParam (proc, P::MorphOn, 1.0f);
            proc.tickForTests();

            auto render = [&proc] (float x)
            {
                setParam (proc, P::MorphX, x);
                juce::AudioBuffer<float> out (2, 46 * 512);       // whole blocks: every sample measured is rendered
                juce::AudioBuffer<float> buffer (2, 512);
                juce::MidiBuffer midi;
                long allocations = 0;
                {
                    ScopedAllocCount counter;
                    for (int pos = 0; pos + 512 <= out.getNumSamples(); pos += 512)
                    {
                        midi.clear();
                        if (pos == 0) midi.addEvent (juce::MidiMessage::noteOn (1, 48, (juce::uint8) 100), 0);
                        proc.processBlock (buffer, midi);
                        out.copyFrom (0, pos, buffer, 0, 0, 512);
                    }
                    allocations = counter.count();
                }
                juce::MidiBuffer off;
                off.addEvent (juce::MidiMessage::allNotesOff (1), 0);
                for (int b = 0; b < 40; ++b) { juce::AudioBuffer<float> t (2, 512); proc.processBlock (t, off); off.clear(); }
                return std::make_pair (brightness (out, 12000), allocations);
            };
            const auto [dark, allocA] = render (0.0f);
            const auto [bright, allocB] = render (1.0f);
            expect (bright > 4.0 * dark, "morph X moves the cutoff: " + juce::String (dark) + " -> " + juce::String (bright));
            expectEquals ((int) (allocA + allocB), 0);

            // Morph off at the bright corner: the blend is written into the parameters.
            setParam (proc, P::MorphOn, 0.0f);
            proc.tickForTests();
            expectWithinAbsoluteError (proc.getParam (P::FltCutoff)->convertFrom0to1 (proc.getParam (P::FltCutoff)->getValue()), 12000.0f, 5.0f);
        }

        beginTest ("a pad note learned to Dice is consumed (not played) and fires the dice");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.setPlayConfigDetails (0, 2, 48000.0, 512);
            proc.prepareToPlay (48000.0, 512);
            setParam (proc, P::RevOn, 0.0f);
            juce::AudioBuffer<float> buffer (2, 512);
            juce::MidiBuffer midi;
            proc.getMidiLearn().arm (P::Dice, CcMode::PadMomentary);
            midi.addEvent (juce::MidiMessage::noteOn (10, 36, (juce::uint8) 100), 0);
            proc.processBlock (buffer, midi);                    // learns note 36 on channel 10
            expect (proc.getMidiLearn().consumesNote (10, 36));
            float peak = 0.0f;
            for (int b = 0; b < 20; ++b)
            {
                midi.clear();
                if (b == 0) midi.addEvent (juce::MidiMessage::noteOn (10, 36, (juce::uint8) 100), 0);
                if (b == 5) midi.addEvent (juce::MidiMessage::noteOff (10, 36), 0);
                proc.processBlock (buffer, midi);
                peak = std::max (peak, buffer.getMagnitude (0, 512));
            }
            expect (peak < 1.0e-4f, "the pad note does not play: " + juce::String (peak));
            proc.tickForTests();                                  // rolls (async); must not crash
        }
    }
};

static MorphTests morphTests;
