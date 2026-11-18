#pragma once

#include "SoundIntent.h"
#include "../params/Patch.h"
#include <random>

namespace vf
{

// Hand-designed base patches per role, genre character, and genre dimension priors.
namespace archetypes
{
    Patch forRole (Role r);

    // Genre-specific character tweaks applied on top of the archetype (FX choices, switches).
    void applyGenre (Patch& p, Genre g, Role r);

    // Dimension values typical for a genre (used only where the user said nothing).
    std::vector<std::pair<Dim, float>> genreDimPriors (Genre g);

    // Randomised variety for a role (table/filter choices), used by rerolls and variations.
    // Detail variety for the variations. With a character, the waveform, wavetable and filter swaps follow it
    // (Darker: softer shapes, warmer filters; Aggressive: harder shapes, Diode / Scream; Experimental: digital
    // tables, Formant / Comb) instead of being random; 808s, kicks and bells keep their oscillator.
    void applyVariety (Patch& p, Role r, std::mt19937& rng, float amount, Character c = Character::Direct);

    // Roles that should play monophonically by default.
    bool isMonoRole (Role r);

    // Analog table positions (frames 0..7 over 0..1).
    namespace pos
    {
        constexpr float sine = 0.0f, triangle = 1.0f / 7.0f, triSaw = 2.0f / 7.0f, saw = 3.0f / 7.0f,
                        sawSquare = 4.0f / 7.0f, square = 5.0f / 7.0f, pulse25 = 6.0f / 7.0f, pulse10 = 1.0f;
    }

    enum Table { Analog = 0, Digital = 1, Formant = 2, Metallic = 3, Keys = 4, Growl = 5 };
}

} // namespace vf
