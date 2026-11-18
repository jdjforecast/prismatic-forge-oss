#pragma once

#include "DrumVoice.h"
#include <juce_core/juce_core.h>
#include <optional>
#include <vector>

namespace vf::drums
{

// A drum kit file (SPEC 11.2, `drumkits/*.json`): its id, name and sound.
struct Kit
{
    juce::String id, name;
    KitParams params;
};

// Parses and validates a kit (SPEC 11.2 / 11.4): schemaVersion 1, a kitId of 3-40 [a-z0-9_], a name, the four voices
// with every value inside its range (a missing value takes the schema default). Invalid: nullopt and the reason.
std::optional<Kit> parseKit (const juce::String& json, juce::String* error = nullptr);

// The built-in kits (Resources/drumkits/kit_NN_<id>.json, compiled in): Classic (the schema defaults) first, then
// SPEC 11.2's trap_808, dembow, uk_garage, then one per v3 style (their drum anchors, tools/gen_v3/build_kits.py).
const std::vector<Kit>& builtInKits();
int findBuiltInKit (const juce::String& id);  // index into builtInKits(), -1 if none

// Every kit: the built-in ones (same indices), then the ones from expansion packs (F-02, packs::current()). An index
// stays valid for the session; the set stores kits by id.
const std::vector<Kit>& kits();
int findKit (const juce::String& id);         // index into kits(), -1 if none

// The kit "Auto" plays for a drum style (vibe::drumStyleNames order): trap, drill, dembow, UK garage, boom bap and
// lo-fi have their own; the rest play Classic.
int autoKitFor (int drumStyle);

} // namespace vf::drums
