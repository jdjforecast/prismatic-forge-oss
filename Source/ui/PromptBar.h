#pragma once

#include "Chassis.h"
#include <functional>
#include <limits>
#include <vector>

namespace vf::ui
{

// "Describe a sound" bar: text prompt, Generate, variation chips A-D, Reroll, mutate amount,
// and a one-line summary of how the prompt was understood.
class PromptBar final : public juce::Component
{
public:
    PromptBar();

    std::function<void (const juce::String&)> onGenerate;
    std::function<void()> onReroll;
    std::function<void (int)> onChooseVariant;
    std::function<void()> onBack, onForward;

    void setUnderstanding (const juce::String& text, juce::Colour colour = colours::textDim);
    void setVariants (int count, int selected);
    // Chip labels ("A".."D" or role names for multi-sound prompts) with tooltips (variant names).
    void setVariantLabels (const juce::StringArray& labels, const juce::StringArray& tooltips, int selected);
    // B3: each chip's prompt match (CLAP cosine, -1..1; NaN: none), shown under it with two decimals.
    void setVariantScores (const std::vector<float>& scores);
    void setHistoryState (bool canBack, bool canForward);
    uint32_t getLocks() const noexcept { return locks; }
    void setBusy (bool busy);
    void setPromptText (const juce::String& t) { input.setText (t, false); }
    juce::String getPromptText() const { return input.getText(); }
    float getMutateAmount() const { return (float) mutate.getValue(); }

    void paint (juce::Graphics&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;

private:
    void submit();
    juce::Rectangle<int> scoreRow() const;             // where the MATCH numbers are drawn (empty without any)

    void showLocksMenu();

    juce::TextEditor input;
    juce::TextButton generate { "Generate" }, reroll { "Reroll" }, locksButton { "Locks" }, back { "<" }, forward { ">" };
    std::array<juce::TextButton, 4> chips;
    std::array<int, 4> chipWidths { 30, 30, 30, 30 };
    std::array<float, 4> scores { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN(),
                                  std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN() };
    std::array<juce::String, 4> chipTips;
    uint32_t locks = 0;
    juce::Slider mutate;
    juce::String understanding;
    juce::Colour understandingColour = colours::textDim;
    bool busy = false;
};

} // namespace vf::ui
