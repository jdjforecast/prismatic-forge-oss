#pragma once

#include "../PluginProcessor.h"
#include <functional>

namespace vf::ui
{

// Everything a widget needs to talk to the processor. Owned by the editor.
struct UiContext
{
    VibeForgeProcessor& processor;
    juce::AudioProcessorValueTreeState& apvts;
    std::function<void (const juce::String&)> toast = [] (const juce::String&) {};
    // A toast with a button ("Undo"): clicking it runs `action` and closes the toast.
    std::function<void (const juce::String&, const juce::String&, std::function<void()>)> toastAction
        = [] (const juce::String&, const juce::String&, std::function<void()>) {};
    std::function<void()> refreshPresets = [] {};
    std::function<void (std::vector<std::pair<int, juce::Colour>>)> highlightKeys = [] (auto) {};
    std::function<void (const juce::String&)> generateSound = [] (const juce::String&) {};
    std::function<void()> saveVibe = [] {};
    // SEQ-3: show a page (0 SOUND ... 4 VIBE), and the preset browser choosing a sound for a VIBE lane.
    std::function<void (int)> selectPage = [] (int) {};
    std::function<void (int lane)> browseForLane = [] (int) {};
    // Window scale (SPEC 7.6): one of the steps 0.75 / 1 / 1.25 / 1.5 / 2.
    std::function<void (float)> setUiScale = [] (float) {};
    std::function<float()> uiScale = [] { return 1.0f; };
};

} // namespace vf::ui
