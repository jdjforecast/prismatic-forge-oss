#pragma once

#include "SoundIntent.h"
#include "../params/Patch.h"

namespace vf::recipes
{

// Applies a named, deterministic patch transform (used by moods, imagery, artist and classic-sound
// references). Returns false for unknown names. Recipes that make no sense for drums are skipped
// for drum roles.
bool apply (const juce::String& name, Patch& p, Role role);

const juce::StringArray& names();

// Routes src -> dst in the first free matrix slot 1..7 (slot 8 is reserved for the Movement macro).
void addModRoute (Patch& p, ModSrc src, ModDst dst, float amount);

// Concrete anchor values from a style's role recipe (GEN-02), by docs/gen_v3's canonical names (GEN_MERGE §3): cutoff_hz,
// resonance, decay_ms, drive, unison, detune, glide_ms, pitch_drop_st, pitch_decay_ms, click, filter_model, ... Names
// that belong to the drum engine's kits (tone_hz, metal_tune, cymbal_type, choke, hp_hz: PF-042) and unknown ones are
// skipped. click (a synth kick's filter-envelope opening) and noise_mix (a synth snare's noise level) also act on the
// synth roles: they are what those roles make the sound with.
void applyParams (const juce::NamedValueSet& params, Patch& p, Role role);

} // namespace vf::recipes
