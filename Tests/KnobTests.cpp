// PF-023: the knob component (SPEC 8.4).
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include "ui/Widgets.h"

using namespace vf;
using namespace vf::ui;

class KnobTests final : public juce::UnitTest
{
public:
    KnobTests() : juce::UnitTest ("Knob (PF-023)", "Prismatic") {}

    void runTest() override
    {
        juce::ScopedJuceInitialiser_GUI gui;

        beginTest ("values read in real units");
        {
            expectEquals (formatValue (P::FltCutoff, 1840.0f), juce::String ("1.84 kHz"));
            expectEquals (formatValue (P::FltCutoff, 320.0f), juce::String ("320 Hz"));
            expectEquals (formatValue (P::AmpA, 0.0042f), juce::String ("4.20 ms"));
            expectEquals (formatValue (P::AmpR, 0.42f), juce::String ("420 ms"));
            expectEquals (formatValue (P::RevDecay, 2.5f), juce::String ("2.50 s"));
            expectEquals (formatValue (P::MasterGain, -6.0f), juce::String ("-6.0 dB"));
            expectEquals (formatValue (P::M1Amt, 0.68f), juce::String ("+68%"));
            expectEquals (formatValue (P::MacroEnergy, 0.64f), juce::String ("64%"));
            expectEquals (formatValue (P::ASemi, 7.0f), juce::String ("+7 st"));
            expectEquals (formatValue (P::FltType, 1.0f), juce::String ("LP24"));
        }

        beginTest ("role colours follow what a control does, not where it is");
        {
            expect (roleColour (P::DrvAmt) == colours::amber);
            expect (roleColour (P::MacroEnergy) == colours::amber);
            expect (roleColour (P::FltCutoff) == colours::magenta);
            expect (roleColour (P::AmpR) == colours::magenta);
            expect (roleColour (P::RevMix) == colours::cyan);
            expect (roleColour (P::Lfo1Rate) == colours::cyan);
            expect (roleColour (P::MacroMovement) == colours::violet);
            expect (roleColour (P::M3Amt) == colours::violet);
        }

        beginTest ("the halo shows the matrix's modulation range around the value");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            UiContext ctx { proc, proc.getApvts() };
            Knob cutoff (ctx, P::FltCutoff, "Cutoff");
            cutoff.setSize (70, 90);
            expect (cutoff.getModRange().isEmpty());

            auto set = [&] (P p, float real) { proc.getParam (p)->setValueNotifyingHost (spec (p).normalise (real)); };
            set (P::FltCutoff, 1000.0f);
            set (P::M1Src, (float) ModSrc::Lfo1);
            set (P::M1Dst, (float) ModDst::Cutoff);
            set (P::M1Amt, 0.2f);                                   // +-1 octave (the voice scales cutoff by 5 octaves)
            Knob fresh (ctx, P::FltCutoff, "Cutoff");
            const auto r = fresh.getModRange();
            expect (r.getLength() > 0.0f);
            expectWithinAbsoluteError (r.getStart(), spec (P::FltCutoff).normalise (500.0f), 1.0e-3f);
            expectWithinAbsoluteError (r.getEnd(), spec (P::FltCutoff).normalise (2000.0f), 1.0e-3f);

            Knob level (ctx, P::ALevel, "Level");                  // not a matrix destination
            expect (level.getModRange().isEmpty());
        }

        beginTest ("double-click resets to the parameter default");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            UiContext ctx { proc, proc.getApvts() };
            Knob k (ctx, P::FltRes, "Resonance");
            expect (k.getSlider().isDoubleClickReturnEnabled());
            expectWithinAbsoluteError ((float) k.getSlider().getDoubleClickReturnValue(), spec (P::FltRes).def, 1.0e-6f);
        }
    }
};

static KnobTests knobTests;
