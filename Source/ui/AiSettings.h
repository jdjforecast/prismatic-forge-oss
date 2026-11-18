#pragma once

#include "Theme.h"
#include "UiContext.h"

namespace vf::ui
{

// Settings > Local AI: what the AI is (100% on this Mac), factory presets, and packs (F-02): what is installed, Scan,
// the folder, files a scan skipped, and pack content the set needs that is not installed.
class AiSettings final : public juce::Component, private juce::Timer
{
public:
    explicit AiSettings (UiContext& ctx);
    void paint (juce::Graphics&) override;
    void resized() override;

    std::function<void()> onFactoryPresetsRebuilt;

private:
    void setStatus (const juce::String& text, juce::Colour colour);
    void timerCallback() override;            // a scan finished elsewhere, the set's missing content changed
    void showSkipped();

    UiContext& ctx;
    juce::TextButton rebuildFactory { "Rebuild factory presets" }, scanPacks { "Scan packs" },
                     openFolder { "Open packs folder" }, skippedButton { "Skipped files" };
    juce::String status;
    juce::Colour statusColour = colours::textDim;
    int shownGeneration = -1;
    bool shownScanning = false;
    juce::StringArray shownMissing;
};

} // namespace vf::ui
