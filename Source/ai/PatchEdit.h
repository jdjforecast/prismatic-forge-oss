#pragma once

#include "../params/Patch.h"

// Small, readable helpers for building patches in code (archetypes, recipes, generator).
namespace vf::edit
{

inline void set (Patch& p, P id, float v) { p[id] = spec (id).clamp (v); }
inline void on (Patch& p, P id)           { p[id] = 1.0f; }
inline void off (Patch& p, P id)          { p[id] = 0.0f; }

// Division indices in choices::syncDivisions()
constexpr int div4Bars = 1, div2Bars = 2, div1Bar = 3, divHalf = 4, divQuarterDotted = 6, divQuarter = 7,
              divEighthDotted = 9, divEighth = 10, divSixteenth = 13;

inline void lfo1 (Patch& p, LfoShape shape, bool sync, float rateHz, int div)
{
    set (p, P::Lfo1Shape, (float) shape); set (p, P::Lfo1Sync, sync ? 1.0f : 0.0f);
    set (p, P::Lfo1Rate, rateHz); set (p, P::Lfo1Div, (float) div);
}

inline void lfo2 (Patch& p, LfoShape shape, bool sync, float rateHz, int div)
{
    set (p, P::Lfo2Shape, (float) shape); set (p, P::Lfo2Sync, sync ? 1.0f : 0.0f);
    set (p, P::Lfo2Rate, rateHz); set (p, P::Lfo2Div, (float) div);
}

inline void oscA (Patch& p, int table, float position, int unison = 1, float detune = 0.2f, float spread = 0.6f, float level = -1.0f)
{
    on (p, P::AOn);
    set (p, P::ATable, (float) table); set (p, P::APos, position);
    set (p, P::AUnison, (float) unison); set (p, P::ADetune, detune); set (p, P::ASpread, spread);
    if (level >= 0.0f) set (p, P::ALevel, level);
}

inline void oscB (Patch& p, int table, float position, float level, int oct = 0, float fine = 0.0f, int unison = 1, float detune = 0.2f)
{
    on (p, P::BOn);
    set (p, P::BTable, (float) table); set (p, P::BPos, position); set (p, P::BLevel, level);
    set (p, P::BOct, (float) oct); set (p, P::BFine, fine); set (p, P::BUnison, (float) unison); set (p, P::BDetune, detune);
}

inline void filter (Patch& p, FilterType t, float cutoff, float res, float env = -2.0f)
{
    set (p, P::FltType, (float) t); set (p, P::FltCutoff, cutoff); set (p, P::FltRes, res);
    if (env > -1.5f) set (p, P::FltEnvAmt, env);
}

inline void fenv (Patch& p, float a, float d, float s, float r)
{
    set (p, P::FltA, a); set (p, P::FltD, d); set (p, P::FltS, s); set (p, P::FltR, r);
}

inline void amp (Patch& p, float a, float d, float s, float r)
{
    set (p, P::AmpA, a); set (p, P::AmpD, d); set (p, P::AmpS, s); set (p, P::AmpR, r);
}

inline void reverb (Patch& p, float mix, float size, float decay, float damp = 0.4f, float predelay = 15.0f)
{
    on (p, P::RevOn);
    set (p, P::RevMix, mix); set (p, P::RevSize, size); set (p, P::RevDecay, decay);
    set (p, P::RevDamp, damp); set (p, P::RevPredelay, predelay);
}

inline void delay (Patch& p, int div, float fb, float mix, float tone = 0.5f, bool ping = true)
{
    on (p, P::DlyOn);
    set (p, P::DlyDiv, (float) div); set (p, P::DlyFeedback, fb); set (p, P::DlyMix, mix);
    set (p, P::DlyTone, tone); set (p, P::DlyPingPong, ping ? 1.0f : 0.0f);
}

inline void drive (Patch& p, DriveType t, float amount, float mix = 1.0f)
{
    on (p, P::DrvOn);
    set (p, P::DrvType, (float) t); set (p, P::DrvAmt, amount); set (p, P::DrvMix, mix);
}

inline void modFx (Patch& p, ModFxMode mode, float mix, float depth, float rate)
{
    on (p, P::MfxOn);
    set (p, P::MfxMode, (float) mode); set (p, P::MfxMix, mix); set (p, P::MfxDepth, depth); set (p, P::MfxRate, rate);
}

inline void pump (Patch& p, float depth, float curve, int rate = 1)
{
    on (p, P::PumpOn);
    set (p, P::PumpRate, (float) rate); set (p, P::PumpDepth, depth); set (p, P::PumpCurve, curve);
}

inline void voice (Patch& p, VoiceMode m, float glide)
{
    set (p, P::VoiceMode, (float) m); set (p, P::Glide, glide);
}

} // namespace vf::edit
