#pragma once

#include "FxUtil.h"
#include "../Transport.h"
#include "../../params/Patch.h"

namespace vf
{

// Tempo-synced "sidechain" ducking locked to host ppq.
class Pump
{
public:
    void prepare (double sr, int) { sampleRate = sr; ramp.prepare (sr); smoothed = 1.0f; }
    void reset() { smoothed = 1.0f; }

    static double rateInBeats (int choice, const Transport& t) noexcept
    {
        switch (choice)
        {
            case 0: return 0.5;
            case 1: return 1.0;
            case 2: return 2.0;
            default: return t.beatsPerBar();
        }
    }

    // Ducking amount 0..1 at a phase within the pump cycle.
    static float shape (double phase, float curve) noexcept
    {
        const float p = (float) phase;
        const float recover = 0.9f - 0.65f * curve;          // fraction of the cycle to recover
        if (p >= recover) return 0.0f;
        const float attack = 0.012f;
        const float a = p < attack ? p / attack : 1.0f;
        const float r = 1.0f - p / recover;
        return a * r * r;
    }

    void settle (const Patch& p) noexcept { ramp.settle (p.on (P::PumpOn)); }

    void process (float* left, float* right, int n, const Patch& p, const Transport& t) noexcept
    {
        float g0, g1;
        if (! ramp.update (p.on (P::PumpOn), n, g0, g1))
            return;

        const double cycle = rateInBeats (p.choice (P::PumpRate), t);
        const float depth = p[P::PumpDepth];
        const float curve = p[P::PumpCurve];
        const float smooth = 1.0f - std::exp (-1.0f / (0.0015f * (float) sampleRate));
        const float gStep = (g1 - g0) / (float) n;

        for (int i = 0; i < n; ++i)
        {
            double ph = t.ppqAt (i) / cycle;
            ph -= std::floor (ph);
            const float target = 1.0f - depth * (g0 + gStep * (float) i) * shape (ph, curve);
            smoothed += (target - smoothed) * smooth;
            left[i] *= smoothed;
            right[i] *= smoothed;
        }
    }

private:
    double sampleRate = 44100.0;
    float smoothed = 1.0f;
    EnableRamp ramp;
};

} // namespace vf
