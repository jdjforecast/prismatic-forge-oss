// PF-031: resizable window with a fixed aspect ratio and scale steps (SPEC 7.6).
#include <juce_gui_basics/juce_gui_basics.h>
#include "PluginProcessor.h"
#include "PluginEditor.h"

class UiScaleTests final : public juce::UnitTest
{
public:
    UiScaleTests() : juce::UnitTest ("UI scale (PF-031)", "Prismatic") {}

    void runTest() override
    {
        juce::ScopedJuceInitialiser_GUI gui;
        constexpr int W = VibeForgeEditor::kBaseWidth, H = VibeForgeEditor::kBaseHeight;

        beginTest ("scale steps: 75 / 100 / 125 / 150 / 200 %");
        {
            expectEquals (VibeForgeEditor::snapScale (0.7f), 0.75f);
            expectEquals (VibeForgeEditor::snapScale (1.1f), 1.0f);
            expectEquals (VibeForgeEditor::snapScale (1.2f), 1.25f);
            expectEquals (VibeForgeEditor::snapScale (1.6f), 1.5f);
            expectEquals (VibeForgeEditor::snapScale (3.0f), 2.0f);
        }

        beginTest ("the editor opens at the scale saved with the set; corner resizing snaps and keeps the aspect ratio");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.uiScale.store (1.5f);
            std::unique_ptr<VibeForgeEditor> editor (dynamic_cast<VibeForgeEditor*> (proc.createEditor()));
            expect (editor != nullptr);
            expectEquals (editor->getWidth(), juce::roundToInt (W * 1.5f));
            expectEquals (editor->getHeight(), juce::roundToInt (H * 1.5f));

            editor->setBoundsConstrained ({ 0, 0, 1300, 700 });            // a small drag snaps back to 100 %
            expectEquals (editor->getWidth(), W);
            editor->setBoundsConstrained ({ 0, 0, 1480, 900 });            // a free drag of the corner
            expectEquals (editor->getWidth(), juce::roundToInt (W * 1.25f));
            expectEquals (editor->getHeight(), juce::roundToInt (H * 1.25f));
            expectEquals (proc.uiScale.load(), 1.25f);

            // Content is laid out at the base size and scaled as a whole.
            auto* content = editor->getChildComponent (0);
            expect (content != nullptr && content->getWidth() == W && content->getHeight() == H);
            expectWithinAbsoluteError (content->getTransform().mat00, 1.25f, 1.0e-3f);

            editor->setUiScale (2.0f);
            expectEquals (editor->getWidth(), W * 2);
            expectEquals (proc.uiScale.load(), 2.0f);
            editor->setUiScale (0.75f);
            expectEquals (editor->getWidth(), juce::roundToInt (W * 0.75f));
        }

        beginTest ("the scale is saved in the state and restored");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.uiScale.store (1.25f);
            juce::MemoryBlock state;
            proc.getStateInformation (state);
            auto otherOwner = std::make_unique<VibeForgeProcessor>(); auto& other = *otherOwner;
            other.setStateInformation (state.getData(), (int) state.getSize());
            expectEquals (other.uiScale.load(), 1.25f);
        }
    }
};

static UiScaleTests uiScaleTests;
