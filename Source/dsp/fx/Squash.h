#pragma once

#include "FxUtil.h"
#include "../Filter.h"
#include "../../params/Patch.h"

namespace vf
{

// OTT-style 3-band upward + downward compressor (Linkwitz-Riley 4th-order crossovers). SQ-07: per-band amounts, movable
// split points (120 Hz / 2.5 kHz by default) and auto gain; switching on or off crossfades with the dry signal.
class Squash
{
public:
    void prepare (double sr, int)
    {
        sampleRate = sr;
        splitLow = splitHigh = -1.0f;
        setSplits (120.0f, 2500.0f);
        ramp.prepare (sr);
        ramp.step = (float) (1.0 / (0.03 * sr));                 // 30 ms: the bands settle before they are heard
        // Auto gain: loudness over ~0.4 s in and out; the makeup glides with a 0.3 s time constant (control rate).
        powerCoef = 1.0f - std::exp (-1.0f / (0.4f * (float) sr));
        makeupCoef = 1.0f - std::exp (-(float) kControl / (0.3f * (float) sr));
        makeupFastCoef = 1.0f - std::exp (-(float) kControl / (0.02f * (float) sr));
        warmupLength = (int) (0.4 * sr);
        makeup = 1.0f;
        reset();
    }

    void reset()
    {
        for (int c = 0; c < 2; ++c)
            for (int s = 0; s < 2; ++s)
            { lowLp[c][s].reset(); lowHp[c][s].reset(); highLp[c][s].reset(); highHp[c][s].reset(); }
        env[0] = env[1] = env[2] = 0.0f;
        bandGain[0] = bandGain[1] = bandGain[2] = 1.0f;
        powerIn = powerWet = 0.0f;
        warmup = warmupLength;               // the makeup settles fast from where it was (review 2026-10-13 M1)
    }

    void settle (const Patch& p) noexcept { ramp.settle (p.on (P::SqOn)); }

    void process (float* left, float* right, int n, const Patch& p) noexcept
    {
        float r0, r1;
        const bool on = p.on (P::SqOn);
        if (ramp.justEnabled (on)) reset();
        if (! ramp.update (on, n, r0, r1))
            return;

        setSplits (p[P::SqSplitLow], p[P::SqSplitHigh]);
        const float depth = p[P::SqDepth];
        const float time = p[P::SqTime];
        const float amount[3] { p[P::SqLow], p[P::SqMid], p[P::SqHigh] };
        const bool autoGain = p.on (P::SqAutoGain);
        if (autoGain && ! autoWasOn)
            warmup = warmupLength;
        autoWasOn = autoGain;
        const float fixedMakeupDb = autoGain ? 0.0f : 3.0f;              // before SQ-07: a fixed +3 dB
        const float attack = 1.0f - std::exp (-1.0f / ((0.001f + 0.009f * time) * (float) sampleRate));
        const float release = 1.0f - std::exp (-1.0f / ((0.03f + 0.27f * time) * (float) sampleRate));
        const float rStep = (r1 - r0) / (float) n;
        const bool steady = r0 >= 1.0f && r1 >= 1.0f;

        for (int i = 0; i < n; ++i)
        {
            float band[3][2];
            const float in[2] { left[i], right[i] };
            for (int c = 0; c < 2; ++c)
            {
                const float lo = lowLp[c][1].tick (lowLp[c][0].tick (in[c]).lp).lp;
                const float rest = lowHp[c][1].tick (lowHp[c][0].tick (in[c]).hp).hp;
                band[0][c] = lo;
                band[1][c] = highLp[c][1].tick (highLp[c][0].tick (rest).lp).lp;
                band[2][c] = highHp[c][1].tick (highHp[c][0].tick (rest).hp).hp;
            }

            for (int b = 0; b < 3; ++b)
            {
                const float peak = std::fmax (std::fabs (band[b][0]), std::fabs (band[b][1]));
                env[b] += (peak - env[b]) * (peak > env[b] ? attack : release);

                if (((i + b) & (kControl - 1)) == 0)    // gain computer at control rate
                {
                    const float lvl = gainToDb (env[b] + 1.0e-6f);
                    float gdb = 0.0f;
                    if (lvl > kDownThresh) gdb -= (lvl - kDownThresh) * (1.0f - 1.0f / 4.0f);
                    if (lvl < kUpThresh && lvl > -70.0f) gdb += std::fmin ((kUpThresh - lvl) * (1.0f - 1.0f / 3.0f), 18.0f);
                    bandGain[b] = dbToGain (gdb * amount[b] + fixedMakeupDb);
                }
            }

            {
                // The full-depth result against what came in: the makeup that brings it back to the same loudness. The
                // followers run whenever Squash does, so Auto gain switched on starts from a settled estimate; just after
                // Squash (or Auto) comes on the makeup glides in 20 ms instead of 0.3 s, so the level does not dip.
                float fullL = 0.0f, fullR = 0.0f;
                for (int b = 0; b < 3; ++b)
                {
                    fullL += band[b][0] * bandGain[b];
                    fullR += band[b][1] * bandGain[b];
                }
                powerIn += (in[0] * in[0] + in[1] * in[1] - powerIn) * powerCoef;
                powerWet += (fullL * fullL + fullR * fullR - powerWet) * powerCoef;
                if (autoGain && (i & (kControl - 1)) == 0 && powerIn > 1.0e-9f && powerWet > 1.0e-9f)   // silence holds it
                {
                    const float target = std::clamp (std::sqrt (powerIn / powerWet), kMakeupMin, kMakeupMax);
                    makeup += (target - makeup) * (warmup > 0 ? makeupFastCoef : makeupCoef);
                }
                if (warmup > 0) --warmup;
            }
            const float mk = autoGain ? makeup : 1.0f;

            // Depth is applied in the gain domain on the split bands, so dry and wet share the crossover phase: depth 0
            // is a flat all-pass and no depth ever creates a notch. Switching on or off crossfades with the input itself
            // (the all-pass and the input differ in phase: a jump between them would click).
            float wetL = 0.0f, wetR = 0.0f;
            for (int b = 0; b < 3; ++b)
            {
                const float gb = 1.0f + depth * (bandGain[b] * mk - 1.0f);
                wetL += band[b][0] * gb;
                wetR += band[b][1] * gb;
            }
            if (steady)
            {
                left[i] = wetL;
                right[i] = wetR;
            }
            else
            {
                // The first 40 % of the ramp stays dry while the freshly reset crossover and level followers settle on
                // the signal; the rest crossfades along a smoothstep (no corner at either end).
                const float x = std::clamp (((r0 + rStep * (float) i) - 0.4f) / 0.6f, 0.0f, 1.0f);
                const float r = x * x * (3.0f - 2.0f * x);
                left[i] = in[0] + (wetL - in[0]) * r;
                right[i] = in[1] + (wetR - in[1]) * r;
            }
        }
    }

private:
    void setSplits (float lowHz, float highHz) noexcept
    {
        lowHz = std::clamp (lowHz, 20.0f, 1000.0f);
        highHz = std::clamp (highHz, std::fmax (2.0f * lowHz, 500.0f), (float) sampleRate * 0.45f);
        if (std::fabs (lowHz - splitLow) < 1.0e-3f && std::fabs (highHz - splitHigh) < 1.0e-3f)
            return;
        splitLow = lowHz;
        splitHigh = highHz;
        const float gLow = prewarp (lowHz, sampleRate), gHigh = prewarp (highHz, sampleRate);
        for (int c = 0; c < 2; ++c)
            for (int s = 0; s < 2; ++s)
            {
                lowLp[c][s].set (gLow, 1.41421356f);
                lowHp[c][s].set (gLow, 1.41421356f);
                highLp[c][s].set (gHigh, 1.41421356f);
                highHp[c][s].set (gHigh, 1.41421356f);
            }
    }

    static constexpr float kDownThresh = -20.0f;
    static constexpr float kUpThresh = -38.0f;
    static constexpr int kControl = 16;                           // gain computer every 16 samples
    static constexpr float kMakeupMin = 0.125f, kMakeupMax = 8.0f; // auto gain within +-18 dB

    double sampleRate = 44100.0;
    float splitLow = -1.0f, splitHigh = -1.0f;
    Svf lowLp[2][2], lowHp[2][2], highLp[2][2], highHp[2][2];
    float env[3] {};
    float bandGain[3] { 1.0f, 1.0f, 1.0f };
    float powerIn = 0.0f, powerWet = 0.0f, makeup = 1.0f, powerCoef = 0.0f, makeupCoef = 0.0f, makeupFastCoef = 0.0f;
    int warmup = 0, warmupLength = 0;
    bool autoWasOn = false;
    EnableRamp ramp;
};

} // namespace vf
