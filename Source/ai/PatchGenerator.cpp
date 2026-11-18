#include "PatchGenerator.h"
#include "Finish.h"
#include "Archetypes.h"
#include "PatchEdit.h"
#include "Recipes.h"
#include "StyleCatalog.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace vf::generator
{

using namespace edit;

namespace
{
    bool isBass (Role r)
    {
        switch (r)
        {
            case Role::Bass: case Role::Sub808: case Role::Reese: case Role::AcidBass: case Role::Growl:
            case Role::Rumble: case Role::LogDrum: case Role::OrganBass: return true;
            default: return false;
        }
    }

    void blend (Patch& p, P id, float target, float w)
    {
        p[id] = spec (id).clamp (p[id] + (target - p[id]) * juce::jlimit (0.0f, 1.0f, w));
    }

    void blendLog (Patch& p, P id, float target, float w)
    {
        const float cur = std::max (1.0e-4f, p[id]);
        const float t = std::max (1.0e-4f, target);
        p[id] = spec (id).clamp (std::exp (std::log (cur) + (std::log (t) - std::log (cur)) * juce::jlimit (0.0f, 1.0f, w)));
    }

    void scaleLog (Patch& p, P id, float factor) { p[id] = spec (id).clamp (p[id] * factor); }

    // Samples an index from a distribution with temperature (lower = more greedy).
    template <size_t N>
    int sample (const std::array<float, N>& dist, float temperature, std::mt19937& rng)
    {
        std::array<double, N> w {};
        double sum = 0.0;
        for (size_t i = 0; i < N; ++i)
        {
            w[i] = dist[i] > 0.0f ? std::pow ((double) dist[i], 1.0 / std::max (0.05f, temperature)) : 0.0;
            sum += w[i];
        }
        if (sum <= 0.0)
            return -1;
        std::uniform_real_distribution<double> u (0.0, sum);
        double x = u (rng);
        for (size_t i = 0; i < N; ++i)
        {
            x -= w[i];
            if (x <= 0.0) return (int) i;
        }
        return (int) N - 1;
    }

    Role pickRole (const SoundIntent& in, std::mt19937& rng, float temperature)
    {
        bool any = false;
        for (auto v : in.role) any = any || v > 0.0f;
        if (! any) return Role::Pad;
        if (temperature <= 0.0f) return in.topRole();
        const int i = sample (in.role, temperature, rng);
        return i >= 0 ? (Role) i : in.topRole();
    }

    Genre pickGenre (const SoundIntent& in, std::mt19937& rng, float temperature)
    {
        if (! in.hasGenreEvidence) return Genre::Generic;
        if (temperature <= 0.0f) return in.topGenre();
        const int i = sample (in.genre, temperature, rng);
        return i >= 0 ? (Genre) i : in.topGenre();
    }

    std::vector<std::pair<int, float>> topN (std::vector<std::pair<int, float>> v, size_t n)
    {
        std::sort (v.begin(), v.end(), [] (auto& a, auto& b) { return a.second > b.second; });
        if (v.size() > n) v.resize (n);
        return v;
    }

    void applyFlags (Patch& p, const SoundIntent& in, Role role)
    {
        if (isDrumRole (role))
            return;
        if (in.flag[(size_t) Flag::Glide] > 0.5f)
            voice (p, VoiceMode::Legato, std::max (p[P::Glide], 0.08f));
        // Acid resonance: the diode ladder for a bass line (the 303's filter, SQ-04), the ladder for anything else.
        const auto acidFilter = role == Role::AcidBass || role == Role::Bass ? FilterType::Diode : FilterType::Ladder;
        if (in.flag[(size_t) Flag::AcidResonance] > 0.5f && p.choice (P::FltType) != (int) acidFilter)
        {
            set (p, P::FltType, (float) acidFilter);
            set (p, P::FltRes, std::max (p[P::FltRes], 0.75f));
            set (p, P::FltEnvAmt, std::max (p[P::FltEnvAmt], 0.5f));
            set (p, P::FltD, std::min (p[P::FltD], 0.22f));
        }
        if (in.flag[(size_t) Flag::Vocal] > 0.5f && p.choice (P::FltType) != (int) FilterType::Formant)
            recipes::apply ("formant", p, role);
        if (in.flag[(size_t) Flag::PitchDrop] > 0.5f && std::abs (p[P::PenvAmt]) < 1.0f)
        {
            set (p, P::PenvAmt, isBass (role) ? 7.0f : 12.0f);
            set (p, P::PenvDecay, 0.07f);
        }
    }
}

namespace
{
    // A high-pass sound stays audible: brightened past ~12 kHz it leaves next to nothing (a hat at 7 kHz, Brightness x3.5),
    // and an output low-pass at or under its cutoff (darkness: 6 kHz) closes what is left.
    void capHighPass (Patch& p)
    {
        if (p.choice (P::FltType) != (int) FilterType::HP)
            return;
        set (p, P::FltCutoff, std::min (p[P::FltCutoff], 12000.0f));
        set (p, P::OutLp, std::max (p[P::OutLp], std::min (20000.0f, 1.6f * p[P::FltCutoff])));
    }
}

//==============================================================================
void applyDimensions (Patch& p, const std::array<float, kNumDims>& dim, const std::array<float, kNumDims>& weight, Role role)
{
    const bool drum = isDrumRole (role);
    const bool bass = isBass (role);
    auto d = [&] (Dim x) { return dim[(size_t) x]; };
    auto w = [&] (Dim x) { return weight[(size_t) x]; };

    // Brightness
    if (const float bw = w (Dim::Brightness); bw > 0.0f)
    {
        const float b = d (Dim::Brightness);
        scaleLog (p, P::FltCutoff, std::exp2 ((b - 0.5f) * 4.5f * bw));
        set (p, P::OutTilt, p[P::OutTilt] + (b - 0.5f) * 0.6f * bw);
        set (p, P::FltEnvAmt, p[P::FltEnvAmt] + (b - 0.5f) * 0.2f * bw);
        if (b < 0.3f) blendLog (p, P::OutLp, 6000.0f, bw * (0.3f - b) / 0.3f);
    }

    // Warmth
    if (const float ww = w (Dim::Warmth); ww > 0.0f)
    {
        const float wa = d (Dim::Warmth);
        if (wa > 0.5f)
        {
            if (! p.on (P::DrvOn)) { drive (p, DriveType::Tube, 0.0f); }
            blend (p, P::DrvAmt, p[P::DrvAmt] + (wa - 0.5f) * 0.4f, ww);
            set (p, P::OutTilt, p[P::OutTilt] - (wa - 0.5f) * 0.4f * ww);
            if (wa > 0.75f && ! drum && ! bass && ! p.on (P::MfxOn)) modFx (p, ModFxMode::Chorus, 0.2f * ww, 0.35f, 0.4f);
        }
        else
            set (p, P::OutTilt, p[P::OutTilt] + (0.5f - wa) * 0.3f * ww);
    }

    // Grit
    if (const float gw = w (Dim::Grit); gw > 0.0f)
    {
        const float g = d (Dim::Grit);
        if (g > 0.35f)
        {
            if (! p.on (P::DrvOn)) drive (p, DriveType::Tube, 0.0f);
            blend (p, P::DrvAmt, 0.1f + (g - 0.35f) * 1.2f, gw);
            if (g > 0.8f && ! bass && gw > 0.5f) set (p, P::DrvType, (float) DriveType::Hard);
            set (p, P::FltDrive, p[P::FltDrive] + std::max (0.0f, g - 0.4f) * 0.6f * gw);
        }
        else if (g < 0.2f)
        {
            set (p, P::DrvAmt, p[P::DrvAmt] * (1.0f - (0.2f - g) * 4.0f * gw));
            set (p, P::FltDrive, p[P::FltDrive] * (1.0f - gw));
        }
        if (p.on (P::SqOn)) set (p, P::SqDepth, p[P::SqDepth] + (g - 0.5f) * 0.3f * gw);
    }

    // Movement (reserved slot 8: LFO1 -> destination, driven by the Movement macro too)
    if (const float mw = w (Dim::Movement); mw > 0.0f && ! drum)
    {
        const float m = d (Dim::Movement);
        blend (p, P::M8Amt, m * 0.5f, mw);
        if (mw > 0.5f)
            set (p, P::Lfo1Div, (float) (m > 0.8f ? divEighth : m > 0.6f ? divQuarter : m > 0.35f ? divHalf : div1Bar));
        if (m > 0.7f && ! bass && ! p.on (P::MfxOn)) modFx (p, ModFxMode::Phaser, 0.3f * mw, 0.5f, 0.3f);
    }

    // Space
    if (const float sw = w (Dim::Space); sw > 0.0f)
    {
        const float s = d (Dim::Space);
        const float scale = drum ? (role == Role::Kick ? 0.2f : 0.5f) : (bass ? 0.5f : 1.0f);
        if (s > 0.15f && sw > 0.3f) on (p, P::RevOn);
        blend (p, P::RevMix, s * 0.6f * scale, sw);
        blend (p, P::RevSize, 0.3f + s * 0.7f, sw);
        blendLog (p, P::RevDecay, 0.8f * std::exp2 (s * 3.5f * (drum ? 0.5f : 1.0f)), sw);
        blend (p, P::RevPredelay, 10.0f + s * 40.0f, sw);
        if (s > 0.55f && ! drum && ! bass)
        {
            if (! p.on (P::DlyOn)) delay (p, divEighthDotted, 0.35f, 0.0f);
            blend (p, P::DlyMix, (s - 0.5f) * 0.5f, sw);
        }
        else if (s < 0.3f)
            set (p, P::DlyMix, p[P::DlyMix] * (1.0f - sw));
    }

    // Width
    if (const float ww = w (Dim::Width); ww > 0.0f)
    {
        const float wd = d (Dim::Width);
        blend (p, P::OutWidth, 0.4f + wd * 1.4f * (bass || drum ? 0.6f : 1.0f), ww);
        blend (p, P::ASpread, wd, ww);
        blend (p, P::BSpread, wd, ww);
        if (wd > 0.7f && ww > 0.5f && p[P::AUnison] < 1.5f && ! bass && ! drum)
        {
            set (p, P::AUnison, 3.0f);
            set (p, P::ADetune, std::max (p[P::ADetune], 0.15f));
        }
    }

    // Punch
    if (const float pw = w (Dim::Punch); pw > 0.0f)
    {
        const float pu = d (Dim::Punch);
        // Attack range depends on the role: soft pads may swell for seconds, a soft pluck only
        // loses its click. Low punch only ever lengthens, high punch only shortens.
        float fast = 0.0005f, slow = 0.03f;
        if (role == Role::Pad || role == Role::Atmos || role == Role::Drone) { fast = 0.01f; slow = 2.5f; }
        else if (role == Role::Lead || role == Role::SupersawLead || role == Role::Keys || role == Role::Arp
                 || role == Role::VocalChop || role == Role::Bell || role == Role::Hoover) { fast = 0.001f; slow = 0.25f; }
        float attack = fast * std::pow (slow / fast, 1.0f - pu);
        attack = pu < 0.5f ? std::max (attack, p[P::AmpA]) : std::min (attack, p[P::AmpA]);
        blendLog (p, P::AmpA, attack, pw);
        set (p, P::FltEnvAmt, p[P::FltEnvAmt] + (pu - 0.5f) * 0.3f * pw);
        scaleLog (p, P::FltD, std::exp2 (-(pu - 0.5f) * 1.5f * pw));
        set (p, P::AmpVel, p[P::AmpVel] + (pu - 0.5f) * 0.3f * pw);
    }

    // Length
    if (const float lw = w (Dim::Length); lw > 0.0f)
    {
        const float factor = std::exp2 ((d (Dim::Length) - 0.5f) * 4.0f * lw);
        scaleLog (p, P::AmpD, factor);
        scaleLog (p, P::AmpR, factor);
        scaleLog (p, P::FltD, factor);
    }

    // Thickness
    if (const float tw = w (Dim::Thickness); tw > 0.0f && ! drum && role != Role::Sub808 && role != Role::Bell)
    {
        const float t = d (Dim::Thickness);
        if (tw > 0.4f)
            set (p, P::AUnison, (float) juce::jlimit (1, 7, (int) std::lround (1.0f + t * 6.0f * (bass ? 0.6f : 1.0f))));
        blend (p, P::ADetune, 0.1f + t * 0.35f, tw);
        if (t > 0.65f && tw > 0.5f && ! p.on (P::BOn)) oscB (p, archetypes::Analog, archetypes::pos::saw, 0.5f, 0, 7.0f);
        if (t < 0.3f && tw > 0.5f) { set (p, P::AUnison, 1.0f); off (p, P::BOn); }
    }

    // Weight (GEN-10): low-end body - the sub oscillator, the body of 808s and kicks, a low tilt, the output high-pass
    // kept low. Width and density are Thickness.
    if (const float ww = w (Dim::Weight); ww > 0.0f && (! drum || role == Role::Kick))   // hats and claps keep their tops
    {
        const float x = d (Dim::Weight);
        const bool boom = role == Role::Sub808 || role == Role::Kick;
        if (boom)
            set (p, P::AmpD, std::min (p[P::AmpD] * std::exp2 ((x - 0.5f) * 1.2f * ww), role == Role::Kick ? 0.8f : 4.0f));
        else if (x > 0.5f)                                   // only ever adds sub above the middle ...
            set (p, P::SubLevel, p[P::SubLevel] + (x - 0.5f) * (bass ? 0.8f : 0.5f) * ww);
        else                                                 // ... and only takes it away below
            set (p, P::SubLevel, p[P::SubLevel] * (1.0f - (0.5f - x) * 2.0f * ww));
        set (p, P::OutTilt, p[P::OutTilt] - (x - 0.5f) * 0.3f * ww);
        if (x > 0.6f)
            blendLog (p, P::OutHp, 20.0f, ww * (x - 0.6f) / 0.4f);
        else if (x < 0.3f && ! bass && ! boom)
            blendLog (p, P::OutHp, 150.0f, ww * (0.3f - x) / 0.3f);
    }

    // Texture
    if (const float xw = w (Dim::Texture); xw > 0.0f)
    {
        const float x = d (Dim::Texture);
        if (! drum)
        {
            if (p[P::NoiseLevel] < 0.01f && x > 0.4f) set (p, P::NoiseType, 1.0f);
            blend (p, P::NoiseLevel, x * 0.25f, xw);
            if (x > 0.55f)
            {
                on (p, P::GfxOn);
                blend (p, P::GfxMix, (x - 0.5f) * 1.0f, xw);
            }
        }
        else
            blend (p, P::NoiseLevel, p[P::NoiseLevel] + (x - 0.5f) * 0.4f, xw);
    }

    // Metallic
    if (const float mw = w (Dim::Metallic); mw > 0.0f)
    {
        const float mt = d (Dim::Metallic);
        if (! drum && mt > 0.55f)
        {
            if (! p.on (P::BOn)) oscB (p, archetypes::Metallic, 0.3f, 0.4f);
            blend (p, P::FmAmount, (mt - 0.5f) * 1.2f, mw);
            if (mt > 0.8f && mw > 0.6f) set (p, P::ATable, (float) archetypes::Metallic);
        }
        else if (drum && (role == Role::HiHat || role == Role::Perc))
            set (p, P::APos, p[P::APos] + (mt - 0.5f) * 0.4f * mw);
    }

    // Pump
    if (const float pmw = w (Dim::Pump); pmw > 0.0f && ! drum && role != Role::Sub808)
    {
        const float pm = d (Dim::Pump);
        if (pm > 0.3f) { if (! p.on (P::PumpOn)) pump (p, 0.0f, 0.5f); blend (p, P::PumpDepth, pm, pmw); }
        else if (pm < 0.2f) set (p, P::PumpDepth, p[P::PumpDepth] * (1.0f - pmw));
    }

    // Energy
    if (const float ew = w (Dim::Energy); ew > 0.0f)
    {
        const float e = d (Dim::Energy);
        if (e > 0.6f && ! drum) { on (p, P::SqOn); blend (p, P::SqDepth, (e - 0.5f) * 0.9f, ew); }
        if (e < 0.3f) set (p, P::SqDepth, p[P::SqDepth] * (1.0f - ew));
        if (p.on (P::DrvOn)) set (p, P::DrvAmt, p[P::DrvAmt] + (e - 0.5f) * 0.2f * ew);
        scaleLog (p, P::FltCutoff, std::exp2 ((e - 0.5f) * 0.8f * ew));
    }

    // Vintage
    if (const float vw = w (Dim::Vintage); vw > 0.0f)
    {
        const float v = d (Dim::Vintage);
        if (v > 0.5f)
        {
            if (! drum && (! p.on (P::MfxOn) || p.choice (P::MfxMode) == (int) ModFxMode::Tape))
            {
                modFx (p, ModFxMode::Tape, 0.0f, 0.4f, 0.6f);
                blend (p, P::MfxMix, (v - 0.5f) * 1.4f, vw);
            }
            if (p[P::NoiseLevel] < 0.02f) set (p, P::NoiseType, 2.0f);
            blend (p, P::NoiseLevel, std::max (p[P::NoiseLevel], (v - 0.5f) * 0.2f), vw);
            blendLog (p, P::OutLp, 20000.0f * std::exp2 (-(v - 0.5f) * 2.5f), vw);
            if (v > 0.85f && vw > 0.6f) drive (p, DriveType::Crush, 0.2f, 0.4f);
        }
        else if (v < 0.2f)
            blendLog (p, P::OutLp, 20000.0f, vw);
    }

    capHighPass (p);
    p.clampAll();
}

//==============================================================================
namespace
{
    // One signed step (k in -1..1) along a dimension, relative to the current sound.
    void tweakStep (Patch& p, Dim dim, float k, Role role)
    {
        switch (dim)
        {
            case Dim::Brightness:
                scaleLog (p, P::FltCutoff, std::exp2 (k * 1.5f));
                set (p, P::OutTilt, p[P::OutTilt] + k * 0.3f);
                if (k < 0.0f)
                {
                    scaleLog (p, P::OutLp, std::exp2 (k * 0.8f));
                    set (p, P::FmAmount, p[P::FmAmount] * std::exp2 (k * 0.8f));   // FM is brightness too (keys, bells)
                }
                else blendLog (p, P::OutLp, 20000.0f, k);
                break;
            case Dim::Warmth:
                // The drive's tone low-pass (default 3.7 kHz) is set whenever the drive is switched on here: warm
                // saturation keeps the top at ~6 kHz; grit keeps it open (GEN-03 review: C came out darker than A).
                if (k > 0.0f && ! p.on (P::DrvOn)) { drive (p, DriveType::Tube, 0.1f); set (p, P::DrvTone, 0.65f); }
                set (p, P::DrvAmt, p[P::DrvAmt] + k * 0.2f);
                set (p, P::OutTilt, p[P::OutTilt] - k * 0.3f);
                break;
            case Dim::Grit:
                if (k > 0.0f && ! p.on (P::DrvOn)) { drive (p, DriveType::Tube, 0.15f); set (p, P::DrvTone, 0.9f); }
                else if (k > 0.0f) set (p, P::DrvTone, p[P::DrvTone] + k * 0.15f);
                set (p, P::DrvAmt, p[P::DrvAmt] + k * 0.35f);
                set (p, P::FltDrive, p[P::FltDrive] + k * 0.2f);
                break;
            case Dim::Movement:
            {
                // A comb's cutoff is its pitch: moving it detunes the note, so a comb moves its resonance instead.
                const bool comb = (FilterType) p.choice (P::FltType) == FilterType::Comb;
                if (p.choice (P::M8Src) == 0) { set (p, P::M8Src, (float) ModSrc::Lfo1); set (p, P::M8Dst, (float) ModDst::Cutoff); }
                if (comb && p.choice (P::M8Dst) == (int) ModDst::Cutoff) set (p, P::M8Dst, (float) ModDst::Resonance);
                set (p, P::M8Amt, p[P::M8Amt] + k * 0.3f);
                break;
            }
            case Dim::Space:
                if (k > 0.0f) on (p, P::RevOn);
                set (p, P::RevMix, p[P::RevMix] + k * 0.25f);
                scaleLog (p, P::RevDecay, std::exp2 (k));
                if (p.on (P::DlyOn)) set (p, P::DlyMix, p[P::DlyMix] + k * 0.1f);
                break;
            case Dim::Width:
                set (p, P::OutWidth, p[P::OutWidth] + k * 0.5f);
                set (p, P::ASpread, p[P::ASpread] + k * 0.3f);
                set (p, P::BSpread, p[P::BSpread] + k * 0.3f);
                break;
            case Dim::Punch:
                scaleLog (p, P::AmpA, std::exp2 (-k * 3.0f));
                set (p, P::FltEnvAmt, p[P::FltEnvAmt] + k * 0.2f);
                scaleLog (p, P::FltD, std::exp2 (-k * 0.4f));     // a little snappier, not a closed pluck
                break;
            case Dim::Length:
                scaleLog (p, P::AmpD, std::exp2 (k * 2.0f));
                scaleLog (p, P::AmpR, std::exp2 (k * 2.0f));
                scaleLog (p, P::FltD, std::exp2 (k * 1.5f));
                break;
            case Dim::Thickness:
                set (p, P::AUnison, p[P::AUnison] + std::round (k * 3.0f));
                set (p, P::ADetune, p[P::ADetune] + k * 0.15f);      // density only: the sub is Weight (GEN-10)
                break;
            case Dim::Texture:
                if (p[P::NoiseLevel] < 0.01f && k > 0.0f) set (p, P::NoiseType, 1.0f);
                set (p, P::NoiseLevel, p[P::NoiseLevel] + k * 0.15f);
                if (k > 0.0f && ! isPercussiveRole (role)) on (p, P::GfxOn);   // drums and bells: noise, not grains
                set (p, P::GfxMix, p[P::GfxMix] + k * 0.2f);
                break;
            case Dim::Metallic:
                if (k > 0.0f && ! p.on (P::BOn)) oscB (p, archetypes::Metallic, 0.3f, 0.4f);
                set (p, P::FmAmount, p[P::FmAmount] + k * 0.4f);
                break;
            case Dim::Pump:
                if (k > 0.0f && ! p.on (P::PumpOn)) pump (p, 0.3f, 0.5f);
                set (p, P::PumpDepth, p[P::PumpDepth] + k * 0.4f);
                break;
            case Dim::Energy:
                if (k > 0.0f) on (p, P::SqOn);
                set (p, P::SqDepth, p[P::SqDepth] + k * 0.3f);
                scaleLog (p, P::FltCutoff, std::exp2 (k * 0.5f));
                break;
            case Dim::Vintage:
                if (k > 0.0f) { if (! p.on (P::MfxOn)) modFx (p, ModFxMode::Tape, 0.3f, 0.4f, 0.6f); }
                set (p, P::MfxMix, p[P::MfxMix] + k * 0.3f);
                scaleLog (p, P::OutLp, std::exp2 (-k * 1.2f));
                break;
            case Dim::Weight:
            {
                // Bounded steps: repeated "more weight" must not run away (an 808 is its own sub; its body is capped).
                const bool boom = role == Role::Sub808 || role == Role::Kick;
                if (boom)
                    set (p, P::AmpD, std::min (p[P::AmpD] * std::exp2 (k * 0.3f), role == Role::Kick ? 0.8f : 4.0f));
                else if (! isDrumRole (role))
                    set (p, P::SubLevel, p[P::SubLevel] + k * 0.2f);
                if (! isDrumRole (role) || role == Role::Kick)
                {
                    set (p, P::OutTilt, std::max (-0.6f, p[P::OutTilt] - k * 0.15f));
                    if (k > 0.0f) blendLog (p, P::OutHp, 20.0f, std::min (1.0f, k));
                }
                break;
            }
            case Dim::Count:
                break;
        }
        capHighPass (p);
        p.clampAll();
    }
}

Patch tweak (const Patch& current, Dim dim, float direction, float amount, Role role)
{
    // A tweak button always does something audible: at least a quarter step.
    Patch p = current;
    tweakStep (p, dim, direction * (0.25f + 0.75f * juce::jlimit (0.0f, 1.0f, amount)), role);
    return p;
}

bool isLocked (P id, uint32_t locks)
{
    if (locks == 0)
        return false;
    const auto& s = spec (id);
    return ((locks & LockOsc) && (s.group == "osc" || (s.group == "global" && s.scope == Scope::Sound)))
        || ((locks & LockFilter) && s.group == "filter")
        || ((locks & LockEnv) && s.group == "env")
        || ((locks & LockMod) && s.group == "mod")
        || ((locks & LockFx) && s.group == "fx");
}

void applyLocks (Patch& generated, const Patch& current, uint32_t locks)
{
    if (locks == 0)
        return;
    for (const auto& s : paramTable())
        if (isLocked (s.index, locks))
            generated.v[(size_t) idx (s.index)] = current.v[(size_t) idx (s.index)];
}

juce::String makeName (const SoundIntent& in, Role role, Genre genre,
                       const std::array<float, kNumDims>& dim, const std::array<float, kNumDims>& weight, std::mt19937& rng)
{
    const juce::String roleName = roleInfo()[(size_t) role].display;
    const auto& cat = StyleCatalog::get();

    if (! in.references.empty())
    {
        const auto top = topN (in.references, 1)[0].first;
        if (top >= 0 && top < (int) cat.references().size())
        {
            const auto& ref = cat.references()[(size_t) top];
            // A style name that already ends in the sound type ("Happy Future Bass") does not repeat it.
            const bool endsInRole = ref.display.endsWithIgnoreCase (" " + roleName.fromLastOccurrenceOf (" ", false, false));
            return ref.kind == "sound" || endsInRole ? ref.display : ref.display + " " + roleName;
        }
    }

    juce::String adjective;
    if (! in.moods.empty())
    {
        const auto top = topN (in.moods, 1)[0].first;
        if (top >= 0 && top < (int) cat.moods().size())
            adjective = cat.moods()[(size_t) top].display;
    }
    if (adjective.isEmpty())
    {
        std::vector<std::pair<float, int>> strength;
        for (int d = 0; d < kNumDims; ++d)
            if (weight[(size_t) d] > 0.2f)
                strength.push_back ({ std::abs (dim[(size_t) d] - 0.5f) * weight[(size_t) d], d });
        std::sort (strength.begin(), strength.end(), [] (auto& a, auto& b) { return a.first > b.first; });
        if (! strength.empty() && strength[0].first > 0.05f)
        {
            const size_t pick = strength.size() > 1 && std::uniform_int_distribution<int> (0, 2) (rng) == 0 ? 1 : 0;
            const int di = strength[pick].second;
            const auto adj = dimAdjectives ((Dim) di);
            adjective = dim[(size_t) di] >= 0.5f ? adj.second : adj.first;
        }
    }

    juce::String name = adjective;
    if (genre != Genre::Generic)
    {
        const juce::String g = genreInfo()[(size_t) genre].display;
        if (! g.containsIgnoreCase (roleName) && ! roleName.containsIgnoreCase (g))
            name << (name.isEmpty() ? "" : " ") << g;
    }
    name << (name.isEmpty() ? "" : " ") << roleName;
    return name.substring (0, 40);
}

//==============================================================================
namespace
{
    // The named characters (generator_rules.json variants B-D, mapped through ENGINE §5.3): relative steps on the
    // generated sound, so B is darker than A whatever A is. Mutate scales how far a character goes.
    struct CharacterStep { Dim dim; float delta; };

    std::vector<CharacterStep> characterSteps (Character c)
    {
        switch (c)
        {
            case Character::Darker:       return { { Dim::Brightness, -0.25f }, { Dim::Warmth, 0.2f }, { Dim::Space, 0.3f }, { Dim::Grit, -0.15f } };
            // C's Brightness is above generator_rules' 0.15: its Punch step closes a pluck's filter sooner.
            case Character::Aggressive:   return { { Dim::Punch, 0.25f }, { Dim::Grit, 0.35f }, { Dim::Brightness, 0.25f }, { Dim::Space, -0.2f } };
            case Character::Experimental: return { { Dim::Metallic, 0.4f }, { Dim::Movement, 0.35f }, { Dim::Width, 0.3f }, { Dim::Grit, 0.25f } };
            case Character::Direct:       break;
        }
        return {};
    }

    // +1 / -1: the way the character moves this dimension; 0: it leaves it alone.
    float characterDirection (Character c, Dim d)
    {
        for (const auto& s : characterSteps (c))
            if (s.dim == d) return s.delta > 0.0f ? 1.0f : -1.0f;
        return 0.0f;
    }

    // How much of a step on d the user's own words allow: all of it, unless it goes against them. Against a word the
    // user negated ("no reverb", "without distortion"): none. Against one they used: less, the surer the word.
    float userAllows (const SoundIntent& in, Dim d, float direction)
    {
        const float w = in.dimWeight[(size_t) d], wants = in.dim[(size_t) d] - 0.5f;
        if (w <= 0.0f) return 1.0f;
        // A negation decides even near the middle: "not too dark" is Brightness 0.54, and B must not darken it.
        if (in.negated[(size_t) d]) return wants * direction > 0.0f ? 1.0f : 0.0f;
        if (std::abs (wants) < 0.05f || wants * direction > 0.0f) return 1.0f;
        return 1.0f - juce::jlimit (0.0f, 1.0f, w);
    }

    // generator_rules.json category_weights that do not depend on the patch (Space's "no new reverb" rule does).
    float categoryWeight (Dim dim, Role role)
    {
        const bool drum = isDrumRole (role);
        const bool keepsOscillator = role == Role::Sub808 || role == Role::Kick || role == Role::Bell;
        if (drum && (dim == Dim::Width || dim == Dim::Movement)) return 0.0f;   // no spread or filter LFO on a hit
        if (drum && dim == Dim::Brightness) return 0.35f;                         // a snare's top is its noise: easily dulled
        if (drum && role != Role::Kick && dim == Dim::Warmth) return 0.0f;     // tube drive dulls a snare or a hat
        if (isBass (role) && dim == Dim::Width) return 0.3f;
        if ((keepsOscillator || (drum && role != Role::HiHat)) && dim == Dim::Metallic)
            return 0.0f;                                                          // a pitched metallic tone makes a snare a body
        return 1.0f;
    }

    void applyCharacter (Patch& p, Character c, Role role, float mutate, const SoundIntent& in)
    {
        const bool drum = isDrumRole (role);
        const bool bass = isBass (role);
        const bool refusesDrive = userAllows (in, Dim::Grit, 1.0f) <= 0.0f;
        const bool reverbWasOn = p.on (P::RevOn);
        const float strength = 0.6f + 0.4f * juce::jlimit (0.0f, 1.0f, mutate);
        for (const auto& [dim, delta] : characterSteps (c))
        {
            float weight = categoryWeight (dim, role);
            if ((drum || bass) && dim == Dim::Space) weight = ! reverbWasOn ? 0.0f : (drum ? 0.4f : 0.2f);   // no new reverb
            if (refusesDrive && dim == Dim::Warmth) weight = 0.0f;   // warmth switches the drive on
            // A raw step (tweak()'s quarter-step floor would flatten these weights).
            const float k = juce::jlimit (-1.0f, 1.0f, delta * 2.5f * weight * strength * userAllows (in, dim, delta));
            if (std::abs (k) >= 0.05f)
                tweakStep (p, dim, k, role);
        }
        // C: a deeper pitch drop where the sound has one (808s, kicks, basses).
        if (c == Character::Aggressive && (bass || role == Role::Kick) && p[P::PenvAmt] > 0.5f && userAllows (in, Dim::Punch, 1.0f) > 0.0f)
            set (p, P::PenvAmt, p[P::PenvAmt] * (1.0f + 0.2f * strength));
        // D on drums has no metallic body or filter LFO (weights above), so its own move: a crushed hit, a kick whose
        // drop sweeps longer (a zap).
        if (c == Character::Experimental && drum && userAllows (in, Dim::Grit, 1.0f) > 0.0f)
        {
            if (role == Role::Kick)
                set (p, P::PenvDecay, p[P::PenvDecay] * (1.0f + 0.8f * strength));
            else
            {
                drive (p, DriveType::Crush, 0.15f + 0.15f * strength);
                set (p, P::DrvTone, 0.9f);
            }
        }
    }

    const char* characterName (Character c)
    {
        switch (c)
        {
            case Character::Darker:       return "Darker";
            case Character::Aggressive:   return "Aggressive";
            case Character::Experimental: return "Experimental";
            case Character::Direct:       break;
        }
        return "";
    }
}

GeneratedPatch makeOne (const SoundIntent& in, Role role, Genre genre, uint32_t seed,
                        float jitter, float variety, bool wild, const GenerateOptions& options, Character character)
{
    std::mt19937 rng (seed);
    std::normal_distribution<float> noise (0.0f, 1.0f);
    const auto& cat = StyleCatalog::get();

    Patch p = archetypes::forRole (role);
    archetypes::applyGenre (p, genre, role);

    // Effective dimensions: user (+ moods / references via the parser) > reference role recipe > genre priors.
    std::array<float, kNumDims> dim = in.dim, weight = in.dimWeight;
    auto addSource = [&] (int d, float value, float w)
    {
        if (in.negated[(size_t) d] || w <= 0.0f) return;   // user negation always wins
        const float cw = weight[(size_t) d];
        dim[(size_t) d] = (dim[(size_t) d] * cw + value * w) / (cw + w);
        weight[(size_t) d] = std::min (1.0f, cw + w);
    };

    for (auto [d, v] : archetypes::genreDimPriors (genre))
        if (weight[(size_t) d] < 0.3f)
            addSource ((int) d, v, 0.4f);

    // Reference recipes (artist signature for this role, or a classic sound's recipe).
    for (const auto& [ri, rw] : topN (in.references, 2))
    {
        if (ri < 0 || ri >= (int) cat.references().size()) continue;
        if (const auto* rr = cat.references()[(size_t) ri].recipeFor (role))
        {
            for (const auto& name : rr->recipes)
                recipes::apply (name, p, role);
            recipes::applyParams (rr->params, p, role);   // the style's concrete anchor values (GEN-02)
            for (int d = 0; d < kNumDims; ++d)
                if (rr->dims.weight[(size_t) d] > 0.0f)
                    addSource (d, rr->dims.value[(size_t) d], 0.85f);
        }
    }

    // Mood / imagery recipes.
    for (const auto& [mi, mw] : topN (in.moods, 3))
        if (mi >= 0 && mi < (int) cat.moods().size())
            for (const auto& name : cat.moods()[(size_t) mi].recipes)
                recipes::apply (name, p, role);

    // Variation jitter (and, for the wild card, a couple of random dimensions).
    // B-D: on the character's own dimensions a step against the character is dropped (it would undo it: a brighter
    // B), and a step with it is scaled like the character's own step (category weights, the user's words); the
    // dimensions the user negated are left alone ("no reverb" stays dry).
    // A struck melodic sound keeps its strike (GEN-07c: "happy tropical marimba" D stepped Punch from 0.62 to 0.10, a
    // 147 ms attack, and lost its mallet): B-D take its Punch no lower than 0.5, where the Punch mapping only ever
    // shortens the attack, or than its own value when that is lower already (a soft sound stays as soft).
    const bool struck = isStruckMelodicRole (role);
    if (jitter > 0.0f)
        for (int d = 0; d < kNumDims; ++d)
            if (weight[(size_t) d] > 0.0f)
            {
                if (character == Character::Direct)
                {
                    dim[(size_t) d] = juce::jlimit (0.0f, 1.0f, dim[(size_t) d] + noise (rng) * jitter);
                    continue;
                }
                float step = noise (rng) * jitter;
                if (const float way = characterDirection (character, (Dim) d); way != 0.0f)
                    step = way * step < 0.0f ? 0.0f : step * categoryWeight ((Dim) d, role) * userAllows (in, (Dim) d, way);
                if (in.negated[(size_t) d])
                    step = 0.0f;
                if (isDrumRole (role) && (Dim) d == Dim::Brightness)
                    step = std::max (step, -0.1f);                   // a hit keeps its top (a dull snare reads as a kick)
                if (struck && (Dim) d == Dim::Punch)
                    step = std::max (step, std::min (0.0f, 0.5f - dim[(size_t) d]));
                dim[(size_t) d] = juce::jlimit (0.0f, 1.0f, dim[(size_t) d] + step);
            }
    if (wild)
        for (int k = 0; k < 2; ++k)
        {
            const int d = std::uniform_int_distribution<int> (0, kNumDims - 1) (rng);
            if (! in.negated[(size_t) d] && weight[(size_t) d] < 0.5f)
            {
                float v = std::uniform_real_distribution<float> (0.1f, 0.9f) (rng);
                if (isDrumRole (role) && (Dim) d == Dim::Brightness)
                    v = std::max (v, dim[(size_t) d] - 0.1f);        // a wild hit may change colour, not turn into a thud
                if (struck && (Dim) d == Dim::Punch)
                    v = std::max (v, std::min (dim[(size_t) d], 0.5f));
                dim[(size_t) d] = v;
                weight[(size_t) d] = 0.5f;
            }
        }

    applyDimensions (p, dim, weight, role);
    applyFlags (p, in, role);
    // The character's model swaps (filter, wavetable) respect the user's words like its steps do.
    const bool swapsAllowed = character == Character::Darker       ? userAllows (in, Dim::Brightness, -1.0f) > 0.0f
                            : character == Character::Aggressive   ? userAllows (in, Dim::Grit, 1.0f) > 0.0f
                            : character == Character::Experimental ? userAllows (in, Dim::Metallic, 1.0f) > 0.0f
                                                                   : true;
    archetypes::applyVariety (p, role, rng, variety, swapsAllowed ? character : Character::Direct);
    applyCharacter (p, character, role, options.mutate, in);

    // A2 analog life (heard on engine 5): every note starts its oscillators the same way (per-oscillator "Reset": fixed
    // spread phases, so stacked unison does not spike), and drift / variance / warmth add the life back in measured
    // amounts per role (A1 harness: random start phases made two hits of a note differ 3-9 dB; the reference library 0.3-2 dB).
    // Bells keep their own recipe (a struck tone: its phases and purity are part of what makes it read as a bell).
    if (! isDrumRole (role) && role != Role::Bell)
    {
        set (p, P::APhase, 1.0f);
        set (p, P::BPhase, 1.0f);
        struct Life { float drift, variance, warmth; bool stack; };
        // Tuned on the A1 harness (the reference core of each role's sterile rows: variation, pitch and brightness
        // movement, odd / even harmonics).
        const Life life = isBass (role)                                   ? Life { 0.35f, 0.10f, 0.35f, false }
                        : role == Role::Pad || role == Role::Atmos || role == Role::Drone ? Life { 0.50f, 0.30f, 0.90f, true }
                        : role == Role::Keys                              ? Life { 0.60f, 0.10f, 0.50f, false }
                        : role == Role::Stab                              ? Life { 0.25f, 0.10f, 1.00f, false }
                        : role == Role::Pluck                             ? Life { 0.70f, 0.20f, 0.90f, false }
                                                                          : Life { 0.80f, 0.20f, 0.15f, true };   // leads, arps, hoovers
        set (p, P::Drift, life.drift);
        set (p, P::VoiceVariance, life.variance);
        set (p, P::Warmth, life.warmth);
        // The stack only where the unison is already wide (a supersaw lead or a lush pad).
        set (p, P::UnisonStack, life.stack && p[P::AUnison] >= 5.0f ? 1.0f : 0.0f);
    }

    // A3: the role's finishing chain (Resources/finish.json): low cut and tilt, glue, width, room / delay.
    if (options.finish)
        finish::apply (p, role, genre, in);

    // A named waveform ("saw lead", "square bass") is honoured last.
    if (in.waveShape >= 0 && ! isDrumRole (role))
    {
        static const float positions[] { archetypes::pos::saw, archetypes::pos::square, archetypes::pos::sine,
                                         archetypes::pos::triangle, archetypes::pos::pulse25 };
        set (p, P::ATable, (float) archetypes::Analog);
        set (p, P::APos, positions[juce::jlimit (0, 4, in.waveShape)]);
        if (in.waveShape == 4)                       // pulse: a little PWM movement
            recipes::addModRoute (p, ModSrc::Lfo1, ModDst::OscAPos, 0.08f);
    }

    // Low end stays dry unless the user asked for space ("spacey bass", "reverb kick").
    {
        const bool askedForSpace = in.dimWeight[(size_t) Dim::Space] > 0.6f && in.dim[(size_t) Dim::Space] > 0.7f;
        const float cap = role == Role::Kick ? (askedForSpace ? 0.12f : 0.05f) : (askedForSpace ? 0.25f : 0.1f);
        if (role == Role::Kick || isBass (role))
        {
            set (p, P::RevMix, std::min (p[P::RevMix], cap));
            set (p, P::DlyMix, std::min (p[P::DlyMix], cap));
        }
    }

    // Mood recipes (dreamy, cosmic, ghost: "shimmer") and "icy" add grains; a drum or bell hit would be
    // re-triggered as a smeared cloud, so they keep the shimmer reverb only (PF-015). User locks still win.
    if (isPercussiveRole (role))
        off (p, P::GfxOn);

    for (int m = 0; m < kNumMacros; ++m)
        p[P::MacroEnergy + m] = 0.5f;
    if (options.current != nullptr)
        applyLocks (p, *options.current, options.locks);
    p.clampAll();

    GeneratedPatch g;
    g.patch = p;
    g.role = role;
    g.genre = genre;
    g.seed = seed;
    g.character = character;
    g.intent = in;
    g.name = makeName (in, role, genre, dim, weight, rng);
    g.summary = in.summary();
    if (character != Character::Direct)                 // first, so a clipped label or tooltip still shows it
        g.summary = characterName (character) + juce::String::fromUTF8 (" \xc2\xb7 ") + g.summary;
    return g;
}

float featureDistance (const GeneratedPatch& a, const GeneratedPatch& b)
{
    // z-score statistics of the features over the factory prompts' 276 variations (VibeForgeSQ guard survey; refreshed by
    // GEN-07c on 2026-11-03 from today's render, after its decay fix: the decay spread fell from 0.62 to 0.41 once low notes
    // and chords stopped reading 5-130 ms; and by GEN-07e on 2026-11-05, when the onset (10-50 %, std 0.843) replaced the
    // attack (10-90 %, 0.945) and the decay began at the onset's end, not the maximum (0.406 -> 0.394), then again when a
    // gate's gap stopped ending the decay (0.394 -> 0.385)): log10 onset s, log2 centroid Hz, spectral flux (unit-sum
    // spectra), log10 decay s, all on a 1 ms envelope.
    static constexpr std::array<float, 4> kStd { 0.8430f, 1.6272f, 0.0823f, 0.3846f };
    double sum = 0.0;
    for (size_t f = 0; f < 4; ++f)
    {
        const float d = (a.features[f] - b.features[f]) / kStd[f];
        if (! std::isfinite (d)) return std::numeric_limits<float>::quiet_NaN();
        sum += (double) d * d;
    }
    return (float) std::sqrt (sum);
}

std::vector<GeneratedPatch> generate (const ParsedPrompt& prompt, const GenerateOptions& options)
{
    std::vector<GeneratedPatch> out;
    if (prompt.sounds.empty())
        return out;

    const float mutate = juce::jlimit (0.0f, 1.0f, options.mutate);
    static const char* letters[] { "A", "B", "C", "D" };

    // options.check (GEN-04 guards) sees each sound as it is made; a rejected one is made again from a seed of its own, so
    // the other sounds stay what they would have been.
    // Returns the sound and whether the check passed it (the last of the tries is kept either way).
    auto checked = [&] (const std::function<GeneratedPatch (uint32_t)>& make, uint32_t seed, int index)
    {
        auto g = make (seed);
        bool passed = true;
        if (options.check)
        {
            passed = options.check (g, index);
            for (uint32_t retry = 1; ! passed && retry <= 3; ++retry)
            {
                g = make (seed + retry * 0x9e3779b9u);
                passed = options.check (g, index);
            }
        }
        return std::make_pair (std::move (g), passed);
    };
    auto made = [&] (const std::function<GeneratedPatch (uint32_t)>& make, uint32_t seed)
    {
        out.push_back (checked (make, seed, (int) out.size()).first);
    };

    if (! prompt.multi)
    {
        const auto& in = prompt.sounds.front();
        std::mt19937 rng (options.seed * 7919u + 17u);
        struct Spec { float roleTemp, genreTemp, jitter, variety; bool wild; };
        // B and C keep A's genre: their difference is their character (a re-picked genre could undo it).
        const Spec specs[4] {
            { 0.0f, 0.0f, 0.03f, 0.0f, false },
            { 0.7f, 0.0f, 0.05f + mutate * 0.25f, mutate, false },
            { 0.7f, 0.0f, 0.05f + mutate * 0.25f, mutate, false },
            { 1.0f, 1.0f, 0.1f + mutate * 0.5f, 1.0f, true },
        };
        static constexpr Character characters[4] { Character::Direct, Character::Darker, Character::Aggressive, Character::Experimental };
        struct Made { Role role; Genre genre; float jitter, variety; uint32_t seed; };
        std::array<Made, 4> recipe {};
        std::array<int, 4> from { 0, 1, 2, 3 };          // whose spec and character each variation has (B3 reorders)
        // tame: the "too far" retry, which also leaves out D's random dimensions and the model swaps (variety).
        auto make = [&] (int v, float jitterScale, bool tame = false)
        {
            const auto& r = recipe[(size_t) v];
            const int c = from[(size_t) v];
            return [&in, &options, r, v, c, jitterScale, wild = specs[c].wild && ! tame, tame] (uint32_t seed)
            {
                auto g = makeOne (in, r.role, r.genre, seed, r.jitter * jitterScale, tame ? 0.0f : r.variety, wild, options, characters[c]);
                g.label = letters[v];
                return g;
            };
        };
        for (int v = 0; v < 4; ++v)
        {
            // A reroll (seed > 1) varies even the first variation a little.
            const auto& s = specs[v];
            // A role the user named stays put; variations then differ in genre flavour and details.
            const bool lockRole = v == 0 || in.hasRoleEvidence || in.roleConfidence >= 0.85f;
            const Role role = lockRole ? pickRole (in, rng, 0.0f) : pickRole (in, rng, s.roleTemp);
            const Genre genre = v == 0 ? pickGenre (in, rng, 0.0f) : pickGenre (in, rng, s.genreTemp);
            const float jitter = (v == 0 && options.reroll) ? 0.05f + mutate * 0.15f : s.jitter;
            const float variety = (v == 0 && options.reroll) ? mutate * 0.5f : s.variety;
            recipe[(size_t) v] = { role, genre, jitter, variety, (uint32_t) rng() };
        }
        // B3: with a judge, A is the best prompt match of the candidates and B-D the best of their own characters (CTAG: CLAP
        // as the objective); the guards below run on them exactly as on the generator's own.
        if (options.judge)
        {
            // Each character's first candidate is the sound made without a judge; the others draw their seeds from a
            // second generator. The direct ones may stray further from the most likely sound (more jitter, then model
            // swaps, then another reading of the genre); the others differ by seed only, keeping their character.
            std::mt19937 extra (options.seed * 2654435761u + 0x2545f491u);
            std::vector<GeneratedPatch> candidates;
            std::vector<Made> candidateRecipes;
            std::vector<int> slotOf;
            for (int v = 0; v < 4; ++v)
                for (int k = 0; k < kCandidatesPer[(size_t) v]; ++k)
                {
                    Made m = recipe[(size_t) v];
                    if (k > 0)
                    {
                        m.seed = (uint32_t) extra();
                        if (v == 0)
                        {
                            m.jitter = std::max (m.jitter, 0.05f + 0.04f * (float) k);
                            m.variety = std::max (m.variety, k >= 3 ? mutate * 0.5f : 0.0f);
                            if (k >= 4)
                                m.genre = pickGenre (in, extra, 0.5f);
                        }
                    }
                    auto g = makeOne (in, m.role, m.genre, m.seed, m.jitter, m.variety, specs[v].wild, options, characters[v]);
                    g.label = letters[v];
                    candidates.push_back (std::move (g));
                    candidateRecipes.push_back (m);
                    slotOf.push_back (v);
                }
            options.judge (candidates);

            // A: the best match of all. B, C, D keep their characters (darker, aggressive, experimental; 2026-10-20):
            // each the best-matching candidate of its own character that passes the diversity rule against those chosen
            // before it (GEN-05), else today's sound for that chip (the GEN-05 retry below then treats it as today). Ties
            // keep the earlier candidate; a judge that scored nothing changes nothing.
            const bool judged = std::any_of (candidates.begin(), candidates.end(), [] (const GeneratedPatch& g) { return std::isfinite (g.match); });
            if (judged)
            {
                const int n = (int) candidates.size();
                auto score = [&] (int i) { const float m = candidates[(size_t) i].match; return std::isfinite (m) ? m : -2.0f; };
                std::vector<int> order ((size_t) n);
                for (int i = 0; i < n; ++i) order[(size_t) i] = i;
                std::stable_sort (order.begin(), order.end(), [&] (int a, int b) { return score (a) > score (b); });
                std::array<int, 4> chosen { order[0], -1, -1, -1 };
                auto passes = [&] (int i, int v)
                {
                    const auto& g = candidates[(size_t) i];
                    const float fromA = featureDistance (g, candidates[(size_t) chosen[0]]);
                    float closest = std::numeric_limits<float>::infinity();
                    for (int u = 0; u < v; ++u)
                        closest = std::min (closest, featureDistance (g, candidates[(size_t) chosen[(size_t) u]]));
                    return ! std::isfinite (fromA) || ! std::isfinite (closest)
                        || (fromA <= kMaxDistanceFromA && closest >= kMinDistance);
                };
                std::array<int, 4> firstOf {};
                for (int v = 1; v < 4; ++v)
                    firstOf[(size_t) v] = firstOf[(size_t) v - 1] + kCandidatesPer[(size_t) v - 1];
                for (int v = 1; v < 4; ++v)
                {
                    chosen[(size_t) v] = firstOf[(size_t) v];              // today's sound, unless one passes
                    for (int i : order)
                        if (slotOf[(size_t) i] == v && i != chosen[0] && passes (i, v))
                        {
                            chosen[(size_t) v] = i;
                            break;
                        }
                }
                for (int v = 0; v < 4; ++v)
                {
                    recipe[(size_t) v] = candidateRecipes[(size_t) chosen[(size_t) v]];
                    from[(size_t) v] = slotOf[(size_t) chosen[(size_t) v]];
                }
            }
        }
        // Made and checked one by one, or side by side when the caller gives an executor (the seeds are drawn above, so
        // the result is the same either way).
        std::array<GeneratedPatch, 4> four;
        auto makeAndCheck = [&] (int v) { four[(size_t) v] = checked (make (v, 1.0f), recipe[(size_t) v].seed, v).first; };
        if (options.parallel && options.check)
            options.parallel (4, makeAndCheck);
        else
            for (int v = 0; v < 4; ++v)
                makeAndCheck (v);
        for (auto& g : four)
            out.push_back (std::move (g));

        // Diversity (GEN-05, generator_rules "diversity"), where the check measured the sounds: B-D at least 0.41 from every
        // variation before them and at most 2.5 from A in the feature space. One retry with the jitter doubled (too close)
        // or halved without the wild dimensions and model swaps (too far), kept if it passed the check and misses by less.
        auto missOf = [&] (int v, const GeneratedPatch& g)   // against the variations before v as they are now
        {
            const float fromA = featureDistance (g, out[0]);
            float closest = std::numeric_limits<float>::infinity();
            for (int u = 0; u < v; ++u)
                closest = std::min (closest, featureDistance (g, out[(size_t) u]));
            if (! std::isfinite (fromA) || ! std::isfinite (closest)) return 0.0f;
            return std::max (0.0f, fromA - kMaxDistanceFromA) - std::min (0.0f, closest - kMinDistance);
        };
        // A retry depends only on its own variation (and A, never replaced, for the too-far choice), so with an executor the
        // retries of the first two variations that miss against the sounds as first made are made side by side (two: the
        // pool's two threads, so never more rounds than one by one), then taken in order as below; any other retry, and one
        // for a variation that misses only once an earlier one was replaced, is made there. The result is the same as one
        // by one (GEN-07e: the retries were where the extra generation time went, one guard pass each).
        auto makeRetry = [&] (int v)
        {
            const bool tooFar = featureDistance (out[(size_t) v], out[0]) > kMaxDistanceFromA;
            return checked (make (v, tooFar ? 0.5f : 2.0f, tooFar), recipe[(size_t) v].seed ^ 0x5bd1e995u, v);
        };
        std::array<std::optional<std::pair<GeneratedPatch, bool>>, 4> early;
        if (options.parallel && options.check)
        {
            std::vector<int> missing;
            for (int v = 1; v < 4; ++v)
                if (missOf (v, out[(size_t) v]) > 0.0f)
                    missing.push_back (v);
            if (missing.size() > 1)
                options.parallel (2, [&] (int i) { early[(size_t) missing[(size_t) i]] = makeRetry (missing[(size_t) i]); });
        }
        for (int v = 1; v < 4; ++v)
        {
            auto miss = [&] (const GeneratedPatch& g) { return missOf (v, g); };
            const float before = miss (out[(size_t) v]);
            if (before <= 0.0f)
                continue;
            auto [retry, passed] = early[(size_t) v].has_value() ? std::move (*early[(size_t) v]) : makeRetry (v);
            // Only a retry the check passed and measured: a rejected (silent) one, or one without features, never wins.
            const bool measured = std::all_of (retry.features.begin(), retry.features.end(), [] (float f) { return std::isfinite (f); });
            if (passed && measured && miss (retry) < before)
                out[(size_t) v] = std::move (retry);
        }
        return out;
    }

    // Multi-sound / kit: one per requested sound (two alternates each when only two were asked for).
    std::mt19937 rng (options.seed * 104729u + 3u);
    const bool doubleUp = prompt.sounds.size() == 2;
    for (int pass = 0; pass < (doubleUp ? 2 : 1); ++pass)
        for (const auto& in : prompt.sounds)
        {
            const Role role = pickRole (in, rng, 0.0f);
            const Genre genre = pickGenre (in, rng, 0.0f);
            made ([&] (uint32_t seed)
            {
                auto g = makeOne (in, role, genre, seed, pass == 0 ? 0.03f : 0.05f + mutate * 0.25f, pass == 0 ? 0.0f : mutate, false, options);
                g.label = in.label.isNotEmpty() ? in.label : juce::String (roleInfo()[(size_t) role].display);
                if (pass == 1) g.label << " 2";
                return g;
            }, (uint32_t) rng());
        }
    return out;
}

} // namespace vf::generator
