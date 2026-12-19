#pragma once

#include "../params/Patch.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <optional>

// C2 (MODELS §C2): our sound -> patch network. It reads 2 s of a sound (ml::soundToPatchFeatures) and predicts the
// matcher's continuous dimensions (normalised, matcher::toSearchVector) plus oscillator A's table and the filter's family;
// the matcher searches from it as one more start (B6 polishes it). Trained only on our own engine's renders
// (tools/ml/train_sound_to_patch.py); ships in the AI pack. Worker threads only.
namespace vf::soundtopatch
{

// The filter families the network tells apart (its class index -> the filter type).
const std::vector<FilterType>& filters();
int filterClass (int filterType);           // anything not in the list reads as LP24

// The model of the installed AI pack (invalid without it, and always in a build without the model code: VF_WITH_ML=0).
juce::File model (juce::String* error = nullptr);


// The network's guess for a sound (first 2 s used); nullopt when the model is missing or fails.
std::optional<Patch> guess (const juce::AudioBuffer<float>& audio, double sampleRate, const juce::File& modelDir);

} // namespace vf::soundtopatch
