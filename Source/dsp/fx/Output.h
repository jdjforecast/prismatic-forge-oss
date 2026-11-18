#pragma once

#include "FxUtil.h"
#include "../Filter.h"
#include "../../params/Patch.h"

namespace vf
{

// Width (M/S) + bass mono, tilt EQ, HP/LP sweep filters, master gain and a safety limiter + soft clip.
// Engine 2 (SQ-06): Mono bass lives on FxChain's voice bus (MonoBassStage); here widening (width > 1) adds side only
// above 120 Hz. Engine 1: the original 24 dB/oct side high-pass for Mono bass, width scales the whole side.
class Output
{
public:
    void prepare (double sr, int)
    {
        sampleRate = sr;
        widenHp.set (prewarp (120.0f, sr), 1.41421356f);
        reset();
    }

    void reset()
    {
        for (int c = 0; c < 2; ++c) { hp[c].reset(); lp[c].reset(); tilt[c].reset(); }
        sideHp[0].reset(); sideHp[1].reset();
        widenHp.reset();
        hpHz = 20.0f; lpHz = 20000.0f; gain = -1.0f; limGain = 1.0f;
    }

    void process (float* left, float* right, int n, const Patch& p) noexcept
    {
        const float width = p[P::OutWidth];
        const bool monoBass = p.on (P::OutMonoBass);
        const bool engine2 = engineVersion (p) >= 2;
        const float tiltAmt = p[P::OutTilt];
        const float tiltLow = dbToGain (-6.0f * tiltAmt), tiltHigh = dbToGain (6.0f * tiltAmt);
        const bool tiltActive = std::abs (tiltAmt) > 0.001f;
        if (tiltActive)
            for (int c = 0; c < 2; ++c) tilt[c].setCutoff (800.0f, sampleRate);
        for (auto& f : sideHp)
            f.set (prewarp (120.0f, sampleRate), 1.41421356f);
        const float targetGain = dbToGain (p[P::MasterGain] + p[P::PatchLevel]);
        if (gain < 0.0f) gain = targetGain;

        const float release = 1.0f - std::exp (-1.0f / (0.08f * (float) sampleRate));
        const float attack = 1.0f - std::exp (-1.0f / (0.0007f * (float) sampleRate));
        const float follow = 1.0f - std::exp (-1.0f / (0.02f * (float) sampleRate));
        constexpr float ceiling = 0.97f;

        const float targetHp = p[P::OutHp];
        const float targetLp = p[P::OutLp];
        const bool hpActive = targetHp > 21.0f || hpHz > 21.0f;
        const bool lpActive = targetLp < 19900.0f || lpHz < 19900.0f;

        int pos = 0;
        while (pos < n)
        {
            const int chunk = std::min (32, n - pos);
            const float k = 1.0f - std::exp (-(float) chunk / (0.01f * (float) sampleRate));
            hpHz += (targetHp - hpHz) * k;
            lpHz += (targetLp - lpHz) * k;
            for (int c = 0; c < 2; ++c)
            {
                hp[c].set (prewarp (hpHz, sampleRate), 1.41421356f);
                lp[c].set (prewarp (lpHz, sampleRate), 1.41421356f);
            }

            for (int i = pos; i < pos + chunk; ++i)
            {
                float l = left[i], r = right[i];

                if (engine2)
                {
                    const float m = 0.5f * (l + r), s = 0.5f * (l - r);
                    const float high = widenHp.tick (s).hp;              // runs all the time: no stale state
                    if (width != 1.0f)
                    {
                        const float so = width > 1.0f ? s + (width - 1.0f) * high : s * width;
                        l = m + so;
                        r = m - so;
                    }
                }
                else if (width != 1.0f || monoBass)
                {
                    const float m = 0.5f * (l + r);
                    float s = 0.5f * (l - r);
                    if (monoBass)
                        s = sideHp[1].tick (sideHp[0].tick (s).hp).hp;   // 24 dB/oct: no stereo below ~120 Hz
                    s *= width;
                    l = m + s;
                    r = m - s;
                }

                if (tiltActive)
                {
                    const float lowL = tilt[0].lp (l), lowR = tilt[1].lp (r);
                    l = lowL * tiltLow + (l - lowL) * tiltHigh;
                    r = lowR * tiltLow + (r - lowR) * tiltHigh;
                }

                if (hpActive) { l = hp[0].tick (l).hp; r = hp[1].tick (r).hp; }
                if (lpActive) { l = lp[0].tick (l).lp; r = lp[1].tick (r).lp; }

                gain += (targetGain - gain) * follow;
                l *= gain;
                r *= gain;

                const float peak = std::fmax (std::fabs (l), std::fabs (r));
                const float needed = peak > ceiling ? ceiling / peak : 1.0f;
                // ~0.7 ms attack (not a hard clipper); the soft clip below catches the first overs.
                limGain = needed < limGain ? limGain + (needed - limGain) * attack : limGain + (1.0f - limGain) * release;
                l *= limGain;
                r *= limGain;

                left[i] = softClip (l);
                right[i] = softClip (r);
            }
            pos += chunk;
        }
    }

private:
    static float softClip (float x) noexcept
    {
        const float a = std::fabs (x);
        if (a <= 0.9f) return x;
        const float over = a - 0.9f;
        const float y = 0.9f + 0.09f * fastTanh (over / 0.09f);
        return x < 0.0f ? -y : y;
    }

    double sampleRate = 44100.0;
    Svf hp[2], lp[2], sideHp[2];            // sideHp: engine 1's mono bass
    LinearSvf widenHp;
    OnePole tilt[2];
    float hpHz = 20.0f, lpHz = 20000.0f, gain = -1.0f, limGain = 1.0f;
};

} // namespace vf
