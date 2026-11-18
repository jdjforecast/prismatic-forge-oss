#pragma once

#include "Chassis.h"
#include "UiContext.h"

namespace vf::ui
{

// Small live oscilloscope of the plugin output.
class Scope final : public juce::Component, private juce::Timer
{
public:
    explicit Scope (const ScopeBuffer& b) : buffer (b) { startTimerHz (30); }
    void paint (juce::Graphics&) override;

private:
    void timerCallback() override { repaint(); }
    const ScopeBuffer& buffer;
};

// Top bar: emblem + wordmark, preset browser, save, scope, Local AI badge.
class Header final : public juce::Component, private juce::Timer
{
public:
    explicit Header (UiContext& ctx);

    std::function<void()> onPrev, onNext, onBrowse, onSave;

    void setPresetName (const juce::String& name, bool modified);
    // Local AI badge: Ready (green dot) or Working (magenta, pulsing).
    void setAiStatus (const juce::String& text, bool working);

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override { repaint (aiArea); }   // the Working pulse

    juce::TextButton prev { "<" }, next { ">" }, presetButton, save { "Save" };
    Scope scope;
    juce::String aiText { "Local AI" };
    bool aiWorking = false;
    juce::Rectangle<int> aiArea, logoArea, browserWell;
};

} // namespace vf::ui
