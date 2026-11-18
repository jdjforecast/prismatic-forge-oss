#include "Recipes.h"
#include "Archetypes.h"
#include "PatchEdit.h"
#include <functional>
#include <map>

namespace vf::recipes
{

namespace
{
    namespace pos = archetypes::pos;
    using T = archetypes::Table;

    using namespace edit;

    void vibrato (Patch& p, float depth)
    {
        lfo2 (p, LfoShape::Sine, false, 5.3f, div1Bar);
        addModRoute (p, ModSrc::Lfo2, ModDst::Pitch, depth);
    }

    bool isBassRole (Role r)
    {
        switch (r)
        {
            case Role::Bass: case Role::Sub808: case Role::Reese: case Role::AcidBass: case Role::Growl:
            case Role::Rumble: case Role::LogDrum: case Role::OrganBass:
                return true;
            default: return false;
        }
    }

    using Fn = std::function<void (Patch&, Role)>;

    const std::map<juce::String, Fn>& table()
    {
        static const std::map<juce::String, Fn> t = []
        {
            std::map<juce::String, Fn> m;

            m["supersaw"] = [] (Patch& p, Role r)
            {
                oscA (p, T::Analog, pos::saw, 7, 0.45f, 0.95f);
                if (! isBassRole (r))
                    oscB (p, T::Analog, pos::saw, 0.45f, -1, 0.0f, 5, 0.3f);
            };
            m["detuned-saws"] = [] (Patch& p, Role)
            {
                oscA (p, T::Analog, pos::saw, 3, 0.18f, 0.7f);
                oscB (p, T::Analog, pos::saw, 0.75f, 0, 7.0f);
            };
            m["sidechain"] = [] (Patch& p, Role) { pump (p, 0.7f, 0.5f); };
            m["heavy-sidechain"] = [] (Patch& p, Role) { pump (p, 0.95f, 0.3f); };
            m["pwm"] = [] (Patch& p, Role)
            {
                set (p, P::APos, pos::pulse25);
                lfo2 (p, LfoShape::Sine, false, 0.35f, div1Bar);
                addModRoute (p, ModSrc::Lfo2, ModDst::OscAPos, 0.12f);
            };
            m["ensemble"] = [] (Patch& p, Role) { modFx (p, ModFxMode::Ensemble, 0.5f, 0.5f, 0.6f); };
            m["chorus"] = [] (Patch& p, Role) { modFx (p, ModFxMode::Chorus, 0.4f, 0.45f, 0.5f); };
            m["juno"] = [] (Patch& p, Role r)
            {
                oscA (p, T::Analog, pos::pulse25, 1);
                lfo2 (p, LfoShape::Sine, false, 0.35f, div1Bar);
                addModRoute (p, ModSrc::Lfo2, ModDst::OscAPos, 0.12f);
                modFx (p, ModFxMode::Ensemble, 0.55f, 0.5f, 0.6f);
                set (p, P::FltType, (float) FilterType::LP24);
                set (p, P::FltCutoff, p[P::FltCutoff] * 0.85f);
                set (p, P::OutHp, 60.0f);
                if (isBassRole (r)) set (p, P::SubLevel, 0.3f);
            };
            m["80s-reverb"] = [] (Patch& p, Role) { reverb (p, 0.3f, 0.6f, 2.2f, 0.35f, 25.0f); };
            m["big-reverb"] = [] (Patch& p, Role) { reverb (p, 0.45f, 0.95f, 7.0f, 0.3f, 30.0f); };
            m["303"] = [] (Patch& p, Role)
            {
                oscA (p, T::Analog, pos::saw, 1);
                // The diode ladder (SQ-04: "the acid bass filter"): it keeps the 303's thinning at high resonance;
                // engine 3's Ladder keeps its bass, which fattens an acid line.
                filter (p, FilterType::Diode, 420.0f, 0.8f, 0.55f);
                fenv (p, 0.001f, 0.18f, 0.05f, 0.08f);
                amp (p, 0.001f, 0.3f, 0.8f, 0.05f);
                voice (p, VoiceMode::Legato, 0.07f);
                drive (p, DriveType::Tube, 0.4f);
                addModRoute (p, ModSrc::Velocity, ModDst::Cutoff, 0.35f);   // accents
            };
            m["moog-bass"] = [] (Patch& p, Role)
            {
                oscA (p, T::Analog, pos::saw, 1);
                oscB (p, T::Analog, pos::square, 0.55f, -1);
                set (p, P::SubLevel, 0.3f);
                filter (p, FilterType::Ladder, 450.0f, 0.3f, 0.45f);
                fenv (p, 0.001f, 0.25f, 0.15f, 0.1f);
                voice (p, VoiceMode::Mono, 0.03f);
                drive (p, DriveType::Tube, 0.2f);
            };
            m["minimoog-lead"] = [] (Patch& p, Role)
            {
                oscA (p, T::Analog, pos::saw, 1);
                oscB (p, T::Analog, pos::saw, 0.8f, 0, 8.0f);
                filter (p, FilterType::Ladder, 2600.0f, 0.25f, 0.3f);
                fenv (p, 0.002f, 0.4f, 0.4f, 0.2f);
                voice (p, VoiceMode::Legato, 0.06f);
                vibrato (p, 0.005f);
            };
            m["fm-bell"] = [] (Patch& p, Role)
            {
                oscA (p, T::Metallic, 3.0f / 7.0f, 1);
                oscB (p, T::Keys, 6.0f / 7.0f, 0.45f, 1);
                amp (p, 0.001f, 1.2f, 0.0f, 0.9f);
                filter (p, FilterType::LP12, 12000.0f, 0.05f, 0.0f);
            };
            m["dx7-epiano"] = [] (Patch& p, Role)
            {
                oscA (p, T::Keys, 3.0f / 7.0f, 1);
                oscB (p, T::Metallic, 0.0f, 0.25f);
                amp (p, 0.002f, 1.8f, 0.2f, 0.5f);
                set (p, P::AmpVel, 0.75f);
                filter (p, FilterType::LP12, 5500.0f, 0.05f, 0.1f);
            };
            m["m1-organ"] = [] (Patch& p, Role)
            {
                oscA (p, T::Keys, 2.0f / 7.0f, 1);
                p[P::BOn] = 0.0f;
                amp (p, 0.002f, 0.25f, 0.7f, 0.06f);
                filter (p, FilterType::LP12, 5000.0f, 0.05f, 0.1f);
            };
            m["m1-piano"] = [] (Patch& p, Role)
            {
                oscA (p, T::Keys, 3.0f / 7.0f, 1);
                oscB (p, T::Keys, 5.0f / 7.0f, 0.4f);
                amp (p, 0.001f, 0.9f, 0.15f, 0.3f);
                filter (p, FilterType::LP12, 8000.0f, 0.05f, 0.15f);
            };
            m["solina"] = [] (Patch& p, Role)
            {
                oscA (p, T::Analog, pos::saw, 3, 0.22f, 0.8f);
                modFx (p, ModFxMode::Ensemble, 0.7f, 0.6f, 0.55f);
                amp (p, 0.25f, 1.0f, 0.9f, 0.9f);
                filter (p, FilterType::LP12, 3500.0f, 0.05f, 0.05f);
            };
            auto brass = [] (Patch& p, float release, bool bigSpace)
            {
                oscA (p, T::Analog, pos::saw, 1);
                oscB (p, T::Analog, pos::saw, 0.85f, 0, 6.0f);
                filter (p, FilterType::LP24, 900.0f, 0.15f, 0.6f);
                fenv (p, 0.15f, 0.8f, 0.5f, release);
                amp (p, 0.08f, 0.6f, 0.8f, release);
                vibrato (p, 0.006f);
                if (bigSpace) reverb (p, 0.45f, 0.95f, 6.5f, 0.35f, 25.0f);
            };
            m["cs80-brass"] = [brass] (Patch& p, Role) { brass (p, 1.2f, true); };
            m["cs80-brass-lite"] = [brass] (Patch& p, Role) { brass (p, 0.6f, false); };
            m["prophet-brass"] = [] (Patch& p, Role)
            {
                oscA (p, T::Analog, pos::saw, 1);
                oscB (p, T::Analog, pos::saw, 0.8f, 0, 5.0f);
                filter (p, FilterType::LP24, 1200.0f, 0.12f, 0.5f);
                fenv (p, 0.06f, 0.5f, 0.45f, 0.3f);
                amp (p, 0.04f, 0.4f, 0.8f, 0.4f);
            };
            m["ms20"] = [] (Patch& p, Role)
            {
                filter (p, FilterType::LP12, p[P::FltCutoff], 0.75f);
                set (p, P::FltDrive, 0.6f);
                drive (p, DriveType::Hard, 0.3f);
            };
            m["reese"] = [] (Patch& p, Role)
            {
                oscA (p, T::Analog, pos::saw, 3, 0.3f, 0.6f);
                oscB (p, T::Analog, pos::saw, 0.85f, 0, 14.0f, 3, 0.2f);
                filter (p, FilterType::LP24, 900.0f, 0.2f);
                lfo2 (p, LfoShape::Sine, true, 0.5f, div2Bars);
                addModRoute (p, ModSrc::Lfo2, ModDst::Cutoff, 0.2f);
                voice (p, VoiceMode::Mono, 0.04f);
                set (p, P::SubLevel, 0.4f);
                on (p, P::OutMonoBass);
            };
            m["hoover"] = [] (Patch& p, Role)
            {
                set (p, P::PenvAmt, -12.0f);
                set (p, P::PenvDecay, 0.12f);
                oscA (p, T::Analog, 0.6f, 7, 0.6f, 0.9f);
                oscB (p, T::Analog, pos::saw, 0.7f, -1, 0.0f, 3, 0.4f);
                modFx (p, ModFxMode::Chorus, 0.4f, 0.5f, 0.6f);
                filter (p, FilterType::LP24, 5000.0f, 0.1f);
                voice (p, VoiceMode::Mono, 0.12f);
            };
            m["strobe-pluck"] = [] (Patch& p, Role)
            {
                oscA (p, T::Analog, pos::saw, 3, 0.15f, 0.7f);
                filter (p, FilterType::LP24, 500.0f, 0.3f, 0.7f);
                fenv (p, 0.001f, 0.35f, 0.0f, 0.3f);
                amp (p, 0.001f, 0.6f, 0.0f, 0.5f);
                delay (p, divEighthDotted, 0.5f, 0.3f);
                reverb (p, 0.3f, 0.7f, 3.0f);
            };
            m["levels-lead"] = [] (Patch& p, Role)
            {
                oscA (p, T::Analog, pos::saw, 7, 0.45f, 0.95f);
                oscB (p, T::Analog, pos::pulse25, 0.3f, 1);
                filter (p, FilterType::LP24, 12000.0f, 0.1f, 0.1f);
                amp (p, 0.005f, 0.5f, 0.9f, 0.3f);
                reverb (p, 0.25f, 0.7f, 2.5f);
            };
            m["gfunk-whine"] = [] (Patch& p, Role)
            {
                oscA (p, T::Analog, pos::triangle * 0.5f, 1);
                p[P::BOn] = 0.0f;
                voice (p, VoiceMode::Legato, 0.12f);
                vibrato (p, 0.008f);
                filter (p, FilterType::LP12, 9000.0f, 0.0f, 0.0f);
                amp (p, 0.02f, 0.3f, 1.0f, 0.25f);
                delay (p, divEighth, 0.3f, 0.15f);
            };
            m["trance-gate"] = [] (Patch& p, Role)
            {
                set (p, P::Lfo2Shape, (float) LfoShape::Square);
                set (p, P::Lfo2Sync, 1.0f);
                set (p, P::Lfo2Div, (float) divSixteenth);
                set (p, P::Lfo2Retrig, 1.0f);
                addModRoute (p, ModSrc::Lfo2, ModDst::Amp, -1.0f);
            };
            m["trance-pluck"] = [] (Patch& p, Role)
            {
                oscA (p, T::Analog, pos::saw, 5, 0.25f, 0.8f);
                filter (p, FilterType::LP24, 900.0f, 0.2f, 0.6f);
                fenv (p, 0.001f, 0.25f, 0.0f, 0.2f);
                amp (p, 0.001f, 0.35f, 0.0f, 0.3f);
                delay (p, divEighthDotted, 0.45f, 0.25f);
                reverb (p, 0.35f, 0.8f, 3.5f);
            };
            m["rave-stab"] = [] (Patch& p, Role)
            {
                oscA (p, T::Keys, 2.0f / 7.0f, 1);
                oscB (p, T::Analog, pos::saw, 0.7f, 0, 0.0f, 3, 0.3f);
                filter (p, FilterType::LP24, 2500.0f, 0.2f, 0.3f);
                fenv (p, 0.001f, 0.2f, 0.0f, 0.15f);
                amp (p, 0.001f, 0.25f, 0.0f, 0.2f);
                drive (p, DriveType::Tube, 0.3f);
                reverb (p, 0.2f, 0.5f, 1.5f);
            };
            m["wobble-1/8"] = [] (Patch& p, Role)
            {
                set (p, P::Lfo1Shape, (float) LfoShape::Sine);
                set (p, P::Lfo1Sync, 1.0f);
                set (p, P::Lfo1Div, (float) divEighth);
                addModRoute (p, ModSrc::Lfo1, ModDst::Cutoff, 0.6f);
                set (p, P::FltRes, std::max (p[P::FltRes], 0.4f));
            };
            m["laser"] = [] (Patch& p, Role) { set (p, P::PenvAmt, 24.0f); set (p, P::PenvDecay, 0.08f); };
            m["dive"] = [] (Patch& p, Role r)
            {
                set (p, P::PenvAmt, 12.0f);
                set (p, P::PenvDecay, (r == Role::Pad || r == Role::Atmos || r == Role::Drone) ? 2.4f : 0.9f);
            };
            m["rise"] = [] (Patch& p, Role r)
            {
                set (p, P::PenvAmt, -12.0f);
                set (p, P::PenvDecay, (r == Role::Pad || r == Role::Atmos || r == Role::Drone) ? 2.0f : 0.7f);
            };
            m["tape-wobble"] = [] (Patch& p, Role) { modFx (p, ModFxMode::Tape, 0.8f, 0.45f, 0.6f); };
            m["bitcrush"] = [] (Patch& p, Role) { drive (p, DriveType::Crush, 0.45f, 0.6f); };
            m["vinyl"] = [] (Patch& p, Role r)
            {
                // A snare's or clap's noise is its body: crackle at 0.12 in its place left four silent "dusty" claps.
                if (isDrumRole (r) && p[P::NoiseLevel] >= 0.3f) return;
                set (p, P::NoiseType, 2.0f); set (p, P::NoiseLevel, 0.12f);
            };
            m["shimmer"] = [] (Patch& p, Role)
            {
                on (p, P::GfxOn);
                set (p, P::GfxShimmer, 0.6f); set (p, P::GfxMix, 0.3f); set (p, P::GfxSize, 180.0f);
                set (p, P::GfxDensity, 18.0f); set (p, P::GfxSpray, 0.5f);
                reverb (p, 0.4f, 0.9f, 6.0f, 0.2f, 20.0f);
                set (p, P::RevType, (float) ReverbType::Shimmer);
            };
            // Effect models (B2): named reverb / delay / drive characters.
            m["plate-reverb"] = [] (Patch& p, Role r)
            {
                reverb (p, isDrumRole (r) ? 0.15f : 0.25f, 0.5f, isDrumRole (r) ? 1.2f : 1.8f, 0.25f, 20.0f);
                set (p, P::RevType, (float) ReverbType::Plate);
            };
            m["room-reverb"] = [] (Patch& p, Role r)
            {
                reverb (p, r == Role::Kick ? 0.08f : 0.2f, 0.35f, 0.8f, 0.5f, 5.0f);
                set (p, P::RevType, (float) ReverbType::Room);
            };
            m["spring-reverb"] = [] (Patch& p, Role r)
            {
                reverb (p, r == Role::Kick ? 0.1f : 0.28f, 0.45f, 2.5f, 0.35f, 10.0f);
                set (p, P::RevType, (float) ReverbType::Spring);
            };
            m["tape-delay"] = [] (Patch& p, Role r)
            {
                delay (p, divQuarterDotted, 0.5f, isDrumRole (r) ? 0.18f : 0.25f, 0.35f, false);
                set (p, P::DlyMode, (float) DelayMode::Tape);
            };
            m["reverse-delay"] = [] (Patch& p, Role)
            {
                delay (p, divHalf, 0.3f, 0.3f, 0.55f, true);
                set (p, P::DlyMode, (float) DelayMode::Reverse);
            };
            m["tape-drive"] = [] (Patch& p, Role r) { drive (p, DriveType::Tape, isBassRole (r) ? 0.35f : 0.45f, 0.9f); };
            m["transformer-drive"] = [] (Patch& p, Role) { drive (p, DriveType::Transformer, 0.5f, 1.0f); };
            // Filter models (B3).
            m["comb-filter"] = [] (Patch& p, Role r)
            {
                if (isDrumRole (r)) return;                          // a pitched comb on drums just rings
                filter (p, FilterType::Comb, 261.6f, 0.7f, 0.0f);   // tuned to C4, rings at the played note
                set (p, P::FltKeytrack, 1.0f);
            };
            m["diode-filter"] = [] (Patch& p, Role)
            {
                filter (p, FilterType::Diode, std::min (p[P::FltCutoff], 900.0f), std::max (p[P::FltRes], 0.6f));
                set (p, P::FltEnvAmt, std::max (p[P::FltEnvAmt], 0.45f));
            };
            m["scream-filter"] = [] (Patch& p, Role)
            {
                filter (p, FilterType::Scream, std::min (p[P::FltCutoff], 1400.0f), std::max (p[P::FltRes], 0.75f));
                set (p, P::FltDrive, std::max (p[P::FltDrive], 0.3f));
            };
            m["dual-filter"] = [] (Patch& p, Role r)
            {
                // Low-pass then a following high-pass: a band that sweeps with the envelope.
                on (p, P::Flt2On);
                set (p, P::Flt2Type, (float) FilterType::HP);
                set (p, P::FltRouting, (float) FilterRouting::Serial);
                set (p, P::Flt2Cutoff, isBassRole (r) ? 60.0f : std::max (80.0f, p[P::FltCutoff] * 0.2f));
                set (p, P::Flt2Res, 0.35f);
                set (p, P::Flt2Follow, 0.8f);
            };
            m["icy"] = [] (Patch& p, Role r)
            {
                if (isDrumRole (r))
                {
                    // Cold drums: a short, bright, undamped room and glassy tops - but the kick keeps its body.
                    on (p, P::RevOn);
                    set (p, P::RevDamp, 0.1f);
                    set (p, P::RevSize, 0.35f);
                    set (p, P::RevDecay, std::min (p[P::RevDecay], 0.6f));
                    set (p, P::RevMix, r == Role::Kick ? std::min (p[P::RevMix], 0.05f) : std::clamp (p[P::RevMix], 0.1f, 0.15f));
                    if (r == Role::Kick)
                    {
                        set (p, P::OutHp, std::min (p[P::OutHp], 30.0f));
                        set (p, P::OutTilt, 0.1f);           // a colder click on top, same low end
                    }
                    else
                    {
                        set (p, P::OutTilt, 0.3f);
                        if (r != Role::Clap) set (p, P::OutHp, std::max (p[P::OutHp], 150.0f));
                        if (r == Role::HiHat || r == Role::Perc) set (p, P::FmAmount, std::max (p[P::FmAmount], 0.25f));   // metallic
                    }
                    return;
                }
                oscB (p, T::Metallic, 0.15f, 0.25f, 1);             // glassy upper partials
                on (p, P::GfxOn);
                set (p, P::GfxShimmer, 0.35f); set (p, P::GfxMix, 0.2f); set (p, P::GfxSize, 150.0f);
                on (p, P::RevOn);
                set (p, P::RevDamp, 0.1f);
                set (p, P::RevMix, std::max (p[P::RevMix], 0.3f));
                set (p, P::OutTilt, 0.25f);
                set (p, P::OutHp, std::max (p[P::OutHp], 90.0f));
            };
            m["slow-drift"] = [] (Patch& p, Role)
            {
                lfo2 (p, LfoShape::SmoothRandom, false, 0.1f, div1Bar);
                addModRoute (p, ModSrc::Lfo2, ModDst::Cutoff, 0.15f);
                addModRoute (p, ModSrc::Lfo2, ModDst::OscAPos, 0.1f);
            };
            m["swell"] = [] (Patch& p, Role r)
            {
                if (! isDrumRole (r)) set (p, P::AmpA, std::max (p[P::AmpA], 1.2f));
                lfo2 (p, LfoShape::Sine, true, 0.2f, div4Bars);
                addModRoute (p, ModSrc::Lfo2, ModDst::Cutoff, 0.25f);
            };
            m["wind"] = [] (Patch& p, Role)
            {
                set (p, P::NoiseType, 1.0f); set (p, P::NoiseLevel, 0.35f);
                filter (p, FilterType::BP, 1200.0f, 0.55f);
                lfo2 (p, LfoShape::SmoothRandom, true, 0.3f, div1Bar);
                addModRoute (p, ModSrc::Lfo2, ModDst::Cutoff, 0.45f);
                set (p, P::AmpA, std::max (p[P::AmpA], 0.6f));
                set (p, P::AmpR, std::max (p[P::AmpR], 2.0f));
            };
            m["dub-delay"] = [] (Patch& p, Role)
            {
                delay (p, divQuarterDotted, 0.6f, 0.3f, 0.3f);
                set (p, P::DlyMode, (float) DelayMode::Tape);      // dub echoes are tape echoes
            };
            m["ping-delay"] = [] (Patch& p, Role) { delay (p, divEighthDotted, 0.4f, 0.22f, 0.5f, true); };
            m["chiptune"] = [] (Patch& p, Role)
            {
                oscA (p, T::Analog, pos::pulse25, 1);
                p[P::BOn] = 0.0f;
                filter (p, FilterType::LP12, 20000.0f, 0.0f, 0.0f);
                amp (p, 0.001f, 0.1f, 0.8f, 0.05f);
                voice (p, VoiceMode::Mono, 0.0f);
                p[P::RevOn] = 0.0f;
                drive (p, DriveType::Crush, 0.25f, 0.5f);
            };
            m["vocoder"] = [] (Patch& p, Role)
            {
                oscA (p, T::Analog, pos::saw, 1);
                filter (p, FilterType::Formant, 900.0f, 0.6f);
                lfo2 (p, LfoShape::Sine, false, 0.3f, div1Bar);
                addModRoute (p, ModSrc::Lfo2, ModDst::Cutoff, 0.3f);
            };
            m["formant"] = [] (Patch& p, Role)
            {
                set (p, P::ATable, (float) T::Formant);
                set (p, P::APos, 0.5f);
                filter (p, FilterType::Formant, 1000.0f, 0.5f);
            };
            m["distorted"] = [] (Patch& p, Role r) { drive (p, isBassRole (r) ? DriveType::Tube : DriveType::Hard, 0.6f); set (p, P::FltDrive, 0.3f); };
            m["distorted-light"] = [] (Patch& p, Role) { drive (p, DriveType::Tube, 0.35f); };
            m["rumble-reverb"] = [] (Patch& p, Role)
            {
                reverb (p, 0.5f, 0.7f, 3.5f, 0.75f, 5.0f);
                drive (p, DriveType::Tube, 0.6f);
                pump (p, 0.8f, 0.4f);
                set (p, P::OutHp, 30.0f);
                filter (p, FilterType::LP24, 200.0f, 0.25f);
            };
            m["808-slide"] = [] (Patch& p, Role)
            {
                oscA (p, T::Analog, pos::sine, 1);
                voice (p, VoiceMode::Legato, 0.12f);
                set (p, P::PenvAmt, 7.0f); set (p, P::PenvDecay, 0.06f);
                drive (p, DriveType::Tube, 0.35f);
            };
            m["808-distorted"] = [] (Patch& p, Role)
            {
                oscA (p, T::Analog, pos::sine, 1);
                voice (p, VoiceMode::Legato, 0.1f);
                set (p, P::PenvAmt, 7.0f); set (p, P::PenvDecay, 0.06f);
                drive (p, DriveType::Hard, 0.6f);
            };
            m["psy-roll"] = [] (Patch& p, Role)
            {
                filter (p, FilterType::LP24, 700.0f, 0.25f, 0.5f);
                fenv (p, 0.001f, 0.08f, 0.0f, 0.05f);
                amp (p, 0.001f, 0.12f, 0.0f, 0.05f);
                voice (p, VoiceMode::Mono, 0.0f);
            };
            m["cowbell"] = [] (Patch& p, Role)
            {
                oscA (p, T::Metallic, 5.0f / 7.0f, 1);
                oscB (p, T::Metallic, 2.0f / 7.0f, 0.6f, 0, 0.0f);
                set (p, P::BSemi, 7.0f);
                amp (p, 0.001f, 0.35f, 0.0f, 0.1f);
                filter (p, FilterType::BP, 1500.0f, 0.3f, 0.0f);
            };
            m["flute"] = [] (Patch& p, Role)
            {
                oscA (p, T::Analog, pos::triangle, 1);
                set (p, P::NoiseType, 0.0f); set (p, P::NoiseLevel, 0.08f);
                amp (p, 0.06f, 0.3f, 0.9f, 0.2f);
                filter (p, FilterType::LP12, 5000.0f, 0.05f, 0.05f);
                vibrato (p, 0.006f);
                reverb (p, 0.25f, 0.6f, 2.0f);
            };
            m["log-drum"] = [] (Patch& p, Role)
            {
                oscA (p, T::Analog, pos::sine, 1);
                oscB (p, T::Metallic, 0.2f, 0.3f);
                set (p, P::PenvAmt, 7.0f); set (p, P::PenvDecay, 0.04f);
                amp (p, 0.001f, 0.35f, 0.0f, 0.2f);
                filter (p, FilterType::LP12, 1800.0f, 0.15f, 0.2f);
            };
            m["kick-909"] = [] (Patch& p, Role)
            {
                set (p, P::PenvAmt, 30.0f); set (p, P::PenvDecay, 0.035f);
                amp (p, 0.0005f, 0.3f, 0.0f, 0.05f);
                set (p, P::NoiseType, 0.0f); set (p, P::NoiseLevel, 0.12f);
                drive (p, DriveType::Tube, 0.3f);
            };
            m["kick-808"] = [] (Patch& p, Role)
            {
                set (p, P::PenvAmt, 18.0f); set (p, P::PenvDecay, 0.06f);
                amp (p, 0.0005f, 1.2f, 0.0f, 0.2f);
                set (p, P::NoiseLevel, 0.0f);
                drive (p, DriveType::Tube, 0.2f);
            };
            return m;
        }();
        return t;
    }

    bool drumSafe (const juce::String& name)
    {
        static const juce::StringArray safe { "distorted", "distorted-light", "bitcrush", "80s-reverb", "big-reverb", "kick-909",
                                              "kick-808", "icy", "dub-delay", "ping-delay", "tape-wobble", "vinyl", "cowbell",
                                              "plate-reverb", "room-reverb", "spring-reverb", "tape-delay", "reverse-delay",
                                              "tape-drive", "transformer-drive", "diode-filter", "scream-filter", "dual-filter" };
        return safe.contains (name);
    }
}

void addModRoute (Patch& p, ModSrc src, ModDst dst, float amount)
{
    // Slot 8 is the Movement macro's; the others fill from slot 1 (slots 9-16 once 1-7 are taken, PF-043).
    int free = -1;
    for (int s = 0; s < kNumModSlots; ++s)
    {
        if (s == kMovementSlot)
            continue;
        if (p.choice (modSrc (s)) == (int) src && p.choice (modDst (s)) == (int) dst && ! p.on (modInv (s)))
        {
            p[modAmt (s)] = spec (modAmt (s)).clamp (amount);
            return;
        }
        if (free < 0 && p.choice (modSrc (s)) == (int) ModSrc::Off)
            free = s;
    }
    if (free < 0)
        return;   // matrix full: keep the existing routings
    p[modSrc (free)] = (float) src;
    p[modDst (free)] = (float) dst;
    p[modInv (free)] = 0.0f;
    p[modAmt (free)] = spec (modAmt (free)).clamp (amount);
}

void applyParams (const juce::NamedValueSet& params, Patch& p, Role role)
{
    const bool drum = isDrumRole (role);
    for (const auto& nv : params)
    {
        const auto name = nv.name.toString();
        const auto& v = nv.value;
        const float x = v.isBool() ? ((bool) v ? 1.0f : 0.0f) : (float) (double) v;
        if (name == "cutoff_hz")           set (p, P::FltCutoff, x);
        else if (name == "resonance")      set (p, P::FltRes, x);
        else if (name == "filter_env_amount") set (p, P::FltEnvAmt, x);
        else if (name == "filter_env_decay_ms") set (p, P::FltD, x / 1000.0f);
        else if (name == "filter_model")
        {
            if (const int t = choices::filterTypes().indexOf (v.toString(), true); t >= 0)
                set (p, P::FltType, (float) t);
        }
        else if (name == "decay_ms")
        {
            set (p, P::AmpD, x / 1000.0f);
            if (drum || role == Role::Pluck || role == Role::Stab || role == Role::Bell)
                set (p, P::AmpR, std::min (p[P::AmpR], x / 1000.0f));    // a hit's release does not outlast its decay
        }
        else if (name == "drive")
        {
            if (! p.on (P::DrvOn)) { on (p, P::DrvOn); set (p, P::DrvMix, 1.0f); }
            set (p, P::DrvAmt, x);
        }
        else if (name == "bit_depth")
        {
            // The crush stage keeps 2^(16 - 13 amount) levels (Drive.h); a crush already there keeps its mix.
            const float mix = p.on (P::DrvOn) && p.choice (P::DrvType) == (int) DriveType::Crush ? p[P::DrvMix] : 1.0f;
            drive (p, DriveType::Crush, juce::jlimit (0.0f, 1.0f, (17.0f - x) / 13.0f), mix);
        }
        else if (name == "unison")         set (p, P::AUnison, x);
        else if (name == "detune")         set (p, P::ADetune, x);
        else if (name == "glide_ms")       voice (p, VoiceMode::Legato, x / 1000.0f);
        else if (name == "mono")           { if (x > 0.5f) set (p, P::VoiceMode, (float) VoiceMode::Mono); }
        else if (name == "pitch_drop_st")  set (p, P::PenvAmt, x);
        else if (name == "pitch_decay_ms") set (p, P::PenvDecay, x / 1000.0f);
        else if (name == "pitch_bend_range_st") set (p, P::BendRange, x);
        else if (name == "click")          set (p, P::FltEnvAmt, 0.2f + 0.6f * x);           // kicks open their filter for ~20 ms

        else if (name == "noise_color")    set (p, P::NoiseType, v.toString() == "pink" ? 1.0f : 0.0f);
        else if (name == "noise_mix" || name == "noise_level") set (p, P::NoiseLevel, x);
        else if (name == "fm_ratio" && x > 0.0f)
        {
            // The modulator's pitch over the carrier's (octaves, semitones and cents). Osc B only modulates: heard on its
            // own, a 1.73 ratio is a second, untempered note (the voice runs B as a modulator whenever FM is up).
            const float st = 12.0f * std::log2 (x);
            const float oct = std::floor ((st + 0.5f) / 12.0f);
            const float semi = std::round (st - 12.0f * oct);
            off (p, P::BOn);
            set (p, P::BOct, oct); set (p, P::BSemi, semi); set (p, P::BFine, 100.0f * (st - 12.0f * oct - semi));
            set (p, P::FmAmount, std::max (p[P::FmAmount], 0.3f));
        }
        else if (name == "osc_b_octave")   set (p, P::BOct, x);
        else if (name == "osc_sync")       { if (x > 0.5f) { on (p, P::BOn); on (p, P::BSync); } }
        else if (name == "reverb_send")    { on (p, P::RevOn); set (p, P::RevMix, 0.6f * x); }   // a full send is ~60 % wet
        else if (name == "delay_send")
        {
            if (! p.on (P::DlyOn)) delay (p, divEighthDotted, 0.35f, 0.0f);
            set (p, P::DlyMix, 0.6f * x);
        }
        else if (name == "delay_sync")
        {
            const int div = choices::syncDivisions().indexOf (v.toString(), true);
            if (div >= 0) set (p, P::DlyDiv, (float) div);
        }
        else if (name == "delay_pingpong") set (p, P::DlyPingPong, x);
        else if (name == "chorus")         modFx (p, ModFxMode::Chorus, x, 0.4f, 0.5f);
        else if (name == "wow_flutter")    modFx (p, ModFxMode::Tape, x, 0.45f, 0.6f);
        else if (name == "sidechain_duck") { if (! p.on (P::PumpOn)) pump (p, x, 0.5f); else set (p, P::PumpDepth, x); }
        else if (name == "trance_gate")    { if (x >= 0.3f) apply ("trance-gate", p, role); }
        else if (name == "analog_drift")   { if (x >= 0.2f) apply ("slow-drift", p, role); }
        else if (name == "tremolo_rate_hz")
        {
            lfo2 (p, LfoShape::Sine, false, x, div1Bar);
            addModRoute (p, ModSrc::Lfo2, ModDst::Amp, -0.3f);
        }
        else if (name == "stereo_width")   set (p, P::OutWidth, 0.4f + 1.4f * x);
    }
}

bool apply (const juce::String& name, Patch& p, Role role)
{
    const auto& t = table();
    const auto it = t.find (name);
    if (it == t.end())
        return false;
    if (isDrumRole (role) && ! drumSafe (name))
        return true;   // known, intentionally skipped for drums
    it->second (p, role);
    return true;
}

const juce::StringArray& names()
{
    static const juce::StringArray n = []
    {
        juce::StringArray a;
        for (const auto& [k, v] : table())
            a.add (k);
        return a;
    }();
    return n;
}

} // namespace vf::recipes
