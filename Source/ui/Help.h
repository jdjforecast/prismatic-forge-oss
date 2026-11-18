#pragma once

#include "../params/ParamTable.h"
#include <juce_core/juce_core.h>

namespace vf::help
{

// Plain-language help: what a control does, how to use it, and a tip. Shown in the help bar when
// hovering, in tooltips and in the "i" cards on panels.
struct Entry
{
    juce::String title;
    juce::String what;      // what it does, in one sentence
    juce::String how;       // how to use it / a tip to get the most out of it
};

Entry forParam (P p);
// Panels and features: "filter", "amp_env", "sequencer", "ear_candy", ... (see Help.cpp).
std::optional<Entry> forTopic (const juce::String& topic);
// Panel title ("Osc A", "Filter Envelope", "Next chord") -> topic key ("" if none).
juce::String topicForPanel (const juce::String& panelTitle);
// Step-by-step guide for a page ("SOUND", "VIBE", ...).
Entry guideForPage (const juce::String& tabName);

} // namespace vf::help
