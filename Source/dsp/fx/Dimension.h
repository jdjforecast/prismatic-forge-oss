#pragma once

#include "FxUtil.h"
#include "../../params/Patch.h"

namespace vf
{

// Dimension expander (SQ-09): widens in mid / side, S_out = S + g * filter (delay_mod (M)). Two taps of the mid, 5 to
// 15 ms, move in anti-phase; their difference goes into the side only, through the steep 120 Hz high-pass of SQ-06 (no
// side bass). The mid is never touched, so the mono sum is exactly the input's: nothing can cancel in mono.
class Dimension
{
public:
    void prepare (double sr, int)
    {
        sampleRate = sr;
        line.prepare ((int) (0.025 * sr));                     // 15 ms + modulation + headroom
        hp.prepare (sr);
        ramp.prepare (sr);
        reset();
    }

    void reset()
    {
        line.clear();
        hp.reset();
        phase = 0.0;
    }

    void settle (const Patch& p) noexcept { ramp.settle (p.on (P::DimOn)); }

    void process (float* left, float* right, int n, const Patch& p) noexcept
    {
        float g0, g1;
        const bool on = p.on (P::DimOn);
        if (ramp.justEnabled (on)) reset();
        if (! ramp.update (on, n, g0, g1))
            return;

        const float ms = 0.001f * (float) sampleRate;
        const float timeA = std::clamp (p[P::DimTime], 5.0f, 15.0f) * ms;
        const float timeB = std::fmax (3.0f * ms, 0.6f * timeA);             // a second tap 40 % shorter (3 ms at least):
                                                                              // the two never meet (review 2026-10-13 M4)
        const float swing = 1.5f * ms * clamp01 (p[P::DimDepth]);          // +-1.5 ms at full depth
        const float mix = clamp01 (p[P::DimMix]);
        const double inc = (double) std::clamp (p[P::DimRate], 0.01f, 5.0f) / sampleRate;
        const float gStep = (g1 - g0) / (float) n;

        for (int i = 0; i < n; ++i)
        {
            const float mid = 0.5f * (left[i] + right[i]);
            const float side = 0.5f * (left[i] - right[i]);
            line.push (mid);
            const float m = std::sin (6.2831853f * (float) phase) * swing;   // the two taps move in anti-phase
            const float a = line.read (timeA + m), b = line.read (timeB - m);
            const float added = hp.apply (0, 0.5f * (a - b)) * mix * (g0 + gStep * (float) i);
            left[i] = mid + (side + added);
            right[i] = mid - (side + added);
            phase += inc;
            if (phase >= 1.0) phase -= 1.0;
        }
    }

private:
    static float clamp01 (float x) noexcept { return std::fmin (1.0f, std::fmax (0.0f, x)); }

    double sampleRate = 44100.0;
    DelayLine line;
    WetHighPass hp;                         // channel 0 only: the added side
    EnableRamp ramp;
    double phase = 0.0;
};

} // namespace vf
