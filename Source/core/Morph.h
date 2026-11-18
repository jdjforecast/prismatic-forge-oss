#pragma once

#include "../params/Patch.h"
#include <array>
#include <optional>
#include <utility>
#include <juce_core/juce_core.h>

namespace vf::morph
{

// The four sounds at the XY pad's corners: A top-left (0, 0), B top-right (1, 0),
// C bottom-left (0, 1), D bottom-right (1, 1).
struct Corners
{
    std::array<Patch, 4> p;
};

// Builds the static tables (call off the audio thread before the first blend()).
void warm();

// Corner weights for a pad position (bilinear, they sum to one) and the nearest corner.
std::array<float, 4> weights (float x, float y) noexcept;
int nearest (float x, float y) noexcept;
std::pair<float, float> cornerPosition (int corner) noexcept;     // (x, y)

// Replaces the sound (Sound / Fx scope) values of `target` with the blend at (x, y). Continuous
// values glide in normalised space; switches and choices follow the nearest corner, except that
// effects and oscillators fade in and out through their mix / level and modulation routes fade
// through their amounts. Real-time safe (no allocation).
void blend (const Corners& corners, float x, float y, Patch& target) noexcept;

// A musically sensible variation of `current`: shapes, filter, envelopes, modulation amounts and
// effect sends move by `amount` (0..1); tuning, voice mode and level stay; occasionally (more with
// amount) a table, a filter of the same family or an effect model switches. Locked sections
// (LockBits) keep their values. Deterministic for a seed.
Patch dice (const Patch& current, float amount, uint32_t seed, uint32_t locks = 0);

// Plugin state (Sound / Fx values of each corner by parameter id).
std::unique_ptr<juce::XmlElement> toXml (const Corners& corners);
std::optional<Corners> fromXml (const juce::XmlElement& xml, const Patch& fallback);

} // namespace vf::morph
