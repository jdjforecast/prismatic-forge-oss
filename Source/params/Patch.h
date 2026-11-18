#pragma once

#include "ParamTable.h"

namespace vf
{

// A full set of parameter values in real (denormalised) units.
// Choice parameters hold the index, bools hold 0/1.
struct Patch
{
    std::array<float, kNumParams> v {};

    float& operator[] (P p) noexcept             { return v[(size_t) idx (p)]; }
    float operator[] (P p) const noexcept        { return v[(size_t) idx (p)]; }

    bool on (P p) const noexcept                 { return v[(size_t) idx (p)] >= 0.5f; }
    int choice (P p) const noexcept              { return (int) std::lround (v[(size_t) idx (p)]); }

    static Patch defaults()
    {
        Patch p;
        for (const auto& s : paramTable())
            p.v[(size_t) idx (s.index)] = s.def;
        return p;
    }

    void clampAll()
    {
        for (const auto& s : paramTable())
            v[(size_t) idx (s.index)] = s.clamp (v[(size_t) idx (s.index)]);
    }

    // Normalised distance over the given parameter indices (used by the matcher and tests).
    static float normalisedDistance (const Patch& a, const Patch& b)
    {
        double sum = 0.0;
        for (const auto& s : paramTable())
        {
            const auto i = (size_t) idx (s.index);
            const auto d = s.normalise (a.v[i]) - s.normalise (b.v[i]);
            sum += (double) d * d;
        }
        return (float) std::sqrt (sum / kNumParams);
    }
};

// The sound engine revision a patch plays with (P::EngineVersion; sets saved before it existed load as 1).
inline int engineVersion (const Patch& p) noexcept { return p.choice (P::EngineVersion); }

} // namespace vf
