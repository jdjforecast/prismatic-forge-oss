// Real values shown in the UI (SPEC N5, 7.5): measured, never invented.
#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"

using namespace vf;

class StatusTests final : public juce::UnitTest
{
public:
    StatusTests() : juce::UnitTest ("Status values (PF-027 / PF-030)", "Prismatic") {}

    void runTest() override
    {
        juce::ScopedJuceInitialiser_GUI gui;

        beginTest ("DSP load is measured by processBlock (0 before any audio, > 0 while playing)");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.setPlayConfigDetails (0, 2, 48000.0, 256);
            proc.prepareToPlay (48000.0, 256);
            expectEquals (proc.getDspLoad(), 0.0f);

            juce::AudioBuffer<float> buffer (2, 256);
            juce::MidiBuffer midi;
            midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 0);
            for (int b = 0; b < 200; ++b)
            {
                proc.processBlock (buffer, midi);
                midi.clear();
            }
            const float load = proc.getDspLoad();
            expect (load > 0.0f && load < 1.0f, "load " + juce::String (load));
        }
    }
};

static StatusTests statusTests;
