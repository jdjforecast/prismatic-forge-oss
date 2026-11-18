#pragma once

#include "Help.h"
#include "Theme.h"

namespace vf::ui
{

// A help card (title, what it does, how to use it) shown in a call-out bubble.
class HelpCard final : public juce::Component
{
public:
    explicit HelpCard (help::Entry e);
    void paint (juce::Graphics&) override;
    static void show (const help::Entry& e, juce::Component& anchor);

private:
    help::Entry entry;
    juce::TextLayout layout;
};

// Status bar along the bottom (SPEC 7.5): on the left what the control under the mouse does (hover
// help), on the right only real values - host sample rate, measured DSP load, the detected
// controller and an OFFLINE marker while the host renders offline.
class HelpBar final : public juce::Component
{
public:
    void setEntry (const help::Entry& e);
    void clear();
    // Real values only; empty strings are left out.
    void setStatus (juce::StringArray values, bool offline);
    void paint (juce::Graphics&) override;

private:
    help::Entry entry;
    juce::StringArray status;
    bool offline = false;
};

// Finds the help for the component under the mouse (walks up to a widget with help attached).
std::optional<help::Entry> helpFor (juce::Component* c, juce::Component* stopAt);

} // namespace vf::ui
