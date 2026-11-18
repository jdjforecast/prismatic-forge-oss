#pragma once

#include "SoundIntent.h"
#include "../params/Patch.h"

// A3 finishing chains (PRO §A3): the low cut and tilt, glue, width, room / delay and saturation the generator adds to
// every generated sound, per role family and optionally per genre, from Resources/finish.json (data, not code).
namespace vf::finish
{

struct Chain
{
    float tiltAdd = 0.0f, lowCutHz = 0.0f, glue = 0.0f, width = 0.0f, room = 0.0f, roomDecay = 0.0f, delay = 0.0f,
          saturation = 0.0f, outWidth = 0.0f;
};

// The role family a role is finished as ("bass", "lead", "pluck", "pad", "keys", "stab"); empty for drums and bells.
juce::String familyOf (Role role);

// The chain for a role in a genre (the genre's override when finish.json has one, else the role family's); nullopt when
// the role has none.
std::optional<Chain> chainFor (Role role, Genre genre);

// Applies it. What the prompt sets keeps its say: a prompt that sets space keeps its reverb / delay, one that sets width
// its width, one that sets brightness its tilt.
void apply (Patch& patch, Role role, Genre genre, const SoundIntent& intent);

} // namespace vf::finish
