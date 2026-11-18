#include "Macros.h"

namespace vf
{

namespace
{
    std::vector<std::vector<MacroTarget>> buildTargets()
    {
        std::vector<std::vector<MacroTarget>> t ((size_t) kNumMacros);

        // Energy: brighter envelopes, more detune, compression, faster attack.
        t[0] = { { P::FltEnvAmt, 0.0f, 0.85f },
                 { P::ADetune, 0.0f, 0.55f },
                 { P::SqDepth, 0.0f, 0.65f, false, P::SqOn },
                 { P::AmpA, 0.08f, 0.0005f, true } };

        // Tone: cutoff sweep (log) and output low-pass.
        t[1] = { { P::FltCutoff, 60.0f, 20000.0f, true },
                 { P::OutLp, 1800.0f, 20000.0f, true } };

        // Space: reverb + delay.
        t[2] = { { P::RevMix, 0.0f, 0.7f, false, P::RevOn },
                 { P::RevSize, 0.15f, 1.0f },
                 { P::RevDecay, 0.4f, 12.0f, true },
                 { P::DlyMix, 0.0f, 0.4f, false, P::DlyOn } };

        // Movement: the reserved mod slot 8 (LFO > cutoff by default), LFO speed, mod FX.
        t[3] = { { P::M8Amt, 0.0f, 0.6f },
                 { P::Lfo1Rate, 0.1f, 12.0f, true },
                 { P::MfxMix, 0.0f, 0.55f, false, P::MfxOn } };

        // Grit: drive + filter drive.
        t[4] = { { P::DrvAmt, 0.0f, 0.9f, false, P::DrvOn },
                 { P::FltDrive, 0.0f, 0.8f } };

        // Length: decay / release of amp and filter envelopes (plucks <-> pads).
        t[5] = { { P::AmpD, 0.04f, 4.0f, true },
                 { P::AmpR, 0.02f, 5.0f, true },
                 { P::FltD, 0.03f, 3.0f, true },
                 { P::ModD, 0.03f, 3.0f, true } };

        // Pump: sidechain ducking depth.
        t[6] = { { P::PumpDepth, 0.0f, 1.0f, false, P::PumpOn } };

        // Texture: noise, granular FX, sample layer.
        t[7] = { { P::NoiseLevel, 0.0f, 0.35f },
                 { P::GfxMix, 0.0f, 0.6f, false, P::GfxOn },
                 { P::SmpLevel, 0.0f, 1.0f } };

        return t;
    }

    const std::vector<std::vector<MacroTarget>>& allTargets()
    {
        static const auto t = buildTargets();
        return t;
    }

    inline float bend (float base, float low, float high, float m, bool logScale) noexcept
    {
        if (logScale && base > 0.0f && low > 0.0f && high > 0.0f)
        {
            const float lb = std::log (base), ll = std::log (low), lh = std::log (high);
            const float v = m < 0.5f ? ll + (lb - ll) * (m * 2.0f) : lb + (lh - lb) * ((m - 0.5f) * 2.0f);
            return std::exp (v);
        }
        return m < 0.5f ? low + (base - low) * (m * 2.0f) : base + (high - base) * ((m - 0.5f) * 2.0f);
    }
}

const std::vector<MacroTarget>& macroTargets (int macroIndex)
{
    return allTargets()[(size_t) juce::jlimit (0, kNumMacros - 1, macroIndex)];
}

void applyMacros (const Patch& base, Patch& out) noexcept
{
    out = base;
    const auto& targets = allTargets();

    for (int m = 0; m < kNumMacros; ++m)
    {
        const float value = base[P::MacroEnergy + m];
        if (std::abs (value - 0.5f) < 1.0e-4f)
            continue;

        for (const auto& t : targets[(size_t) m])
        {
            const auto& s = spec (t.param);
            float current = base[t.param];

            // If the effect is off, its "base" amount is effectively the low end.
            if (t.enableSwitch != P::Count && ! base.on (t.enableSwitch))
            {
                current = t.low;
                if (value > 0.5f)
                    out[t.enableSwitch] = 1.0f;
            }

            out[t.param] = s.clamp (bend (current, t.low, t.high, value, t.logScale));
        }
    }
}

} // namespace vf
