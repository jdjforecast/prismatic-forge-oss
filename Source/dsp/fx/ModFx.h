#pragma once

#include "FxUtil.h"
#include "../Filter.h"
#include "../../params/Patch.h"

namespace vf
{

// Modulation effects: Chorus (3 voices), Ensemble (string-machine style), Flanger, Phaser (6-stage),
// Tape (wow + flutter + gentle saturation / roll-off).
class ModFx
{
public:
    void prepare (double sr, int)
    {
        sampleRate = sr;
        for (auto& d : lines)
            d.prepare ((int) (0.06 * sr));
        ramp.prepare (sr);
        wetHp.prepare (sr);
        tapeSide.prepare (sr);
        reset();
    }

    void reset()
    {
        wetHp.reset();
        tapeSide.reset();
        for (auto& d : lines) d.clear();
        for (auto& c : allpass) for (auto& z : c) z = 0.0f;
        fbState[0] = fbState[1] = 0.0f;
        tapeLp[0].reset(); tapeLp[1].reset();
        phase = phase2 = 0.0;
    }

    void settle (const Patch& p) noexcept { ramp.settle (p.on (P::MfxOn)); }

    void process (float* left, float* right, int n, const Patch& p) noexcept
    {
        float g0, g1;
        const bool on = p.on (P::MfxOn);
        if (ramp.justEnabled (on)) reset();
        if (! ramp.update (on, n, g0, g1))
            return;

        const bool cleanLowEnd = engineVersion (p) >= 2;
        const auto mode = (ModFxMode) p.choice (P::MfxMode);
        const float rate = p[P::MfxRate];
        const float depth = p[P::MfxDepth];
        const float feedback = p[P::MfxFeedback];
        const float mix = p[P::MfxMix];
        const float gStep = (g1 - g0) / (float) n;
        const float ms = (float) (sampleRate * 0.001);

        if (mode == ModFxMode::Tape)
            for (int c = 0; c < 2; ++c)
                tapeLp[c].setCutoff (16000.0f - 9000.0f * depth, sampleRate);

        for (int i = 0; i < n; ++i)
        {
            const float inL = left[i], inR = right[i];
            float wl = 0.0f, wr = 0.0f;
            const float ph = (float) phase;

            switch (mode)
            {
                case ModFxMode::Chorus:
                {
                    lines[0].push (inL); lines[1].push (inR);
                    const float d = (0.3f + 4.5f * depth) * ms;
                    for (int v = 0; v < 3; ++v)
                    {
                        const float vp = ph + (float) v / 3.0f;
                        static constexpr float base[3] { 7.0f, 11.3f, 15.1f };
                        wl += lines[0].read (base[v] * ms + d * (0.5f + 0.5f * std::sin (6.2831853f * vp)));
                        wr += lines[1].read (base[v] * ms + d * (0.5f + 0.5f * std::sin (6.2831853f * (vp + 0.25f))));
                    }
                    wl *= 0.4f; wr *= 0.4f;
                    break;
                }
                case ModFxMode::Ensemble:
                {
                    lines[0].push (inL); lines[1].push (inR);
                    const float slow = (1.0f + 3.0f * depth) * ms, fast = (0.15f + 0.35f * depth) * ms;
                    const float ph2 = (float) phase2;
                    for (int v = 0; v < 3; ++v)
                    {
                        const float o = (float) v / 3.0f;
                        const float ml = std::sin (6.2831853f * (ph + o)) * slow + std::sin (6.2831853f * (ph2 + o)) * fast;
                        const float mr = std::sin (6.2831853f * (ph + o + 0.5f)) * slow + std::sin (6.2831853f * (ph2 + o + 0.5f)) * fast;
                        wl += lines[0].read (10.0f * ms + slow + ml);
                        wr += lines[1].read (10.0f * ms + slow + mr);
                    }
                    wl *= 0.45f; wr *= 0.45f;
                    break;
                }
                case ModFxMode::Flanger:
                {
                    const float dl = (0.4f + 4.0f * depth * (0.5f + 0.5f * std::sin (6.2831853f * ph))) * ms;
                    const float dr = (0.4f + 4.0f * depth * (0.5f + 0.5f * std::sin (6.2831853f * (ph + 0.25f)))) * ms;
                    wl = lines[0].read (dl);
                    wr = lines[1].read (dr);
                    lines[0].push (inL + fastTanh (wl * feedback));
                    lines[1].push (inR + fastTanh (wr * feedback));
                    break;
                }
                case ModFxMode::Phaser:
                {
                    const float sweepL = 0.5f + 0.5f * std::sin (6.2831853f * ph);
                    const float sweepR = 0.5f + 0.5f * std::sin (6.2831853f * (ph + 0.25f));
                    wl = phaserTick (0, inL + fbState[0] * feedback, sweepL, depth);
                    wr = phaserTick (1, inR + fbState[1] * feedback, sweepR, depth);
                    fbState[0] = fastTanh (wl);
                    fbState[1] = fastTanh (wr);
                    break;
                }
                case ModFxMode::Tape:
                {
                    lines[0].push (inL); lines[1].push (inR);
                    const float wow = std::sin (6.2831853f * ph) * (0.4f + 2.6f * depth) * ms;
                    const float flutter = std::sin (6.2831853f * (float) phase2) * (0.05f + 0.25f * depth) * ms;
                    const float d = 6.0f * ms + wow + flutter;
                    wl = tapeLp[0].lp (fastTanh (lines[0].read (d) * (1.0f + depth)) / (1.0f + 0.3f * depth));
                    wr = tapeLp[1].lp (fastTanh (lines[1].read (d + 0.07f * ms) * (1.0f + depth)) / (1.0f + 0.3f * depth));
                    break;
                }
            }

            // SQ-06 (engine 2): no bass in the wet. Tape keeps the whole band (its wobble is the same on both sides, so
            // the bass wobbles with it), but the right side's 0.07 ms offset would make stereo bass: its side is
            // high-passed.
            if (cleanLowEnd && mode != ModFxMode::Tape) { wl = wetHp.apply (0, wl); wr = wetHp.apply (1, wr); }
            else if (cleanLowEnd)
            {
                const float tm = 0.5f * (wl + wr), ts = tapeSide.tick (0.5f * (wl - wr));
                wl = tm + ts;
                wr = tm - ts;
            }
            const float m = mix * (g0 + gStep * (float) i);
            if (mode == ModFxMode::Tape)
            {
                // Pitch-wobbled copy replaces the dry signal.
                left[i] = inL + (wl - inL) * m;
                right[i] = inR + (wr - inR) * m;
            }
            else if (mode == ModFxMode::Flanger || mode == ModFxMode::Phaser)
            {
                // Equal dry + wet sum creates the moving notches.
                left[i] = inL * (1.0f - 0.5f * m) + wl * 0.5f * m;
                right[i] = inR * (1.0f - 0.5f * m) + wr * 0.5f * m;
            }
            else
            {
                left[i] = inL * (1.0f - 0.5f * m) + wl * m;
                right[i] = inR * (1.0f - 0.5f * m) + wr * m;
            }

            phase += rate / sampleRate;
            if (phase >= 1.0) phase -= 1.0;
            const double fastRate = mode == ModFxMode::Tape ? 9.0 : rate * 6.3;
            phase2 += fastRate / sampleRate;
            if (phase2 >= 1.0) phase2 -= 1.0;
        }
    }

private:
    float phaserTick (int c, float x, float sweep, float depth) noexcept
    {
        // First-order allpass stages with a swept break frequency (200 Hz .. 6 kHz).
        const float hz = 200.0f * std::exp2 (sweep * (1.5f + 3.4f * depth));
        const float t = std::tan (3.14159265f * std::fmin (hz, (float) sampleRate * 0.45f) / (float) sampleRate);
        const float a = (t - 1.0f) / (t + 1.0f);
        float y = x;
        for (int s = 0; s < kStages; ++s)
        {
            float& z = allpass[c][s];
            const float out = a * y + z;
            z = y - a * out;
            y = out;
        }
        return y;
    }

    static constexpr int kStages = 6;
    double sampleRate = 44100.0;
    DelayLine lines[2];
    float allpass[2][kStages] {};
    float fbState[2] {};
    OnePole tapeLp[2];
    double phase = 0.0, phase2 = 0.0;
    EnableRamp ramp;
    WetHighPass wetHp;
    MonoBassFilter tapeSide;
};

} // namespace vf
