#include "Archetypes.h"
#include "PatchEdit.h"
#include "Recipes.h"

namespace vf::archetypes
{

using namespace edit;

namespace
{
    // Common starting point: clean init with FX off, so every archetype states what it uses.
    Patch base()
    {
        auto p = Patch::defaults();
        off (p, P::RevOn);
        off (p, P::DlyOn);
        off (p, P::MfxOn);
        off (p, P::GfxOn);
        off (p, P::DrvOn);
        off (p, P::SqOn);
        off (p, P::PumpOn);
        set (p, P::OutMonoBass, 1.0f);
        set (p, P::FltKeytrack, 0.4f);
        return p;
    }

    void bassCommon (Patch& p)
    {
        voice (p, VoiceMode::Mono, 0.03f);
        set (p, P::OutMonoBass, 1.0f);
        set (p, P::AmpVel, 0.35f);
    }
}

bool isMonoRole (Role r)
{
    switch (r)
    {
        case Role::Bass: case Role::Sub808: case Role::Reese: case Role::AcidBass: case Role::Growl:
        case Role::Rumble: case Role::LogDrum: case Role::OrganBass: case Role::Lead:
        case Role::Kick: case Role::Snare: case Role::Clap: case Role::HiHat:
            return true;
        default:
            return false;
    }
}

Patch forRole (Role r)
{
    auto p = base();

    switch (r)
    {
        case Role::Bass:
            bassCommon (p);
            oscA (p, Analog, pos::saw, 1, 0.1f, 0.2f, 0.75f);
            set (p, P::SubLevel, 0.55f);
            filter (p, FilterType::LP24, 600.0f, 0.25f, 0.35f);
            fenv (p, 0.001f, 0.25f, 0.2f, 0.1f);
            amp (p, 0.002f, 0.3f, 0.85f, 0.08f);
            drive (p, DriveType::Tube, 0.25f);
            break;

        case Role::Sub808:
            bassCommon (p);
            voice (p, VoiceMode::Legato, 0.08f);
            oscA (p, Analog, pos::sine, 1, 0.0f, 0.0f, 0.95f);
            filter (p, FilterType::LP12, 2500.0f, 0.0f, 0.0f);
            set (p, P::PenvAmt, 12.0f);
            set (p, P::PenvDecay, 0.05f);
            amp (p, 0.001f, 2.2f, 0.0f, 0.35f);
            drive (p, DriveType::Tube, 0.35f);
            set (p, P::OutTilt, -0.15f);
            break;

        case Role::Reese:
            bassCommon (p);
            oscA (p, Analog, pos::saw, 5, 0.35f, 0.6f, 0.75f);
            oscB (p, Analog, pos::saw, 0.7f, 0, 12.0f, 3, 0.3f);
            set (p, P::SubLevel, 0.45f);
            filter (p, FilterType::LP24, 900.0f, 0.2f, 0.1f);
            amp (p, 0.005f, 0.5f, 1.0f, 0.15f);
            lfo2 (p, LfoShape::Sine, true, 0.5f, div2Bars);
            recipes::addModRoute (p, ModSrc::Lfo2, ModDst::Cutoff, 0.25f);
            drive (p, DriveType::Tube, 0.3f);
            break;

        case Role::AcidBass:
            recipes::apply ("303", p, r);
            bassCommon (p);
            voice (p, VoiceMode::Legato, 0.07f);
            delay (p, divEighthDotted, 0.35f, 0.12f, 0.4f);
            break;

        case Role::Hoover:
            recipes::apply ("hoover", p, r);
            amp (p, 0.01f, 0.5f, 1.0f, 0.3f);
            drive (p, DriveType::Tube, 0.3f);
            reverb (p, 0.2f, 0.6f, 2.0f);
            break;

        case Role::Growl:
            bassCommon (p);
            oscA (p, Growl, 0.5f, 3, 0.2f, 0.5f);
            oscB (p, Metallic, 0.6f, 0.5f);
            set (p, P::FmAmount, 0.35f);
            set (p, P::SubLevel, 0.4f);
            filter (p, FilterType::Formant, 800.0f, 0.6f, 0.0f);
            lfo1 (p, LfoShape::Sine, true, 2.0f, divEighth);
            recipes::addModRoute (p, ModSrc::Lfo1, ModDst::Cutoff, 0.6f);
            amp (p, 0.002f, 0.4f, 1.0f, 0.08f);
            drive (p, DriveType::Fold, 0.5f);
            on (p, P::SqOn);
            set (p, P::SqDepth, 0.5f);
            break;

        case Role::Rumble:
            bassCommon (p);
            oscA (p, Analog, pos::sine, 1, 0.0f, 0.0f, 0.85f);
            set (p, P::NoiseType, 1.0f);
            set (p, P::NoiseLevel, 0.12f);
            amp (p, 0.002f, 0.4f, 0.6f, 0.5f);
            recipes::apply ("rumble-reverb", p, r);
            break;

        case Role::LogDrum:
            bassCommon (p);
            voice (p, VoiceMode::Mono, 0.02f);
            recipes::apply ("log-drum", p, r);
            drive (p, DriveType::Tube, 0.3f);
            reverb (p, 0.1f, 0.3f, 0.8f);
            break;

        case Role::OrganBass:
            bassCommon (p);
            recipes::apply ("m1-organ", p, r);
            set (p, P::SubLevel, 0.4f);
            filter (p, FilterType::LP24, 1200.0f, 0.1f, 0.1f);
            drive (p, DriveType::Tube, 0.2f);
            break;

        case Role::Lead:
            voice (p, VoiceMode::Legato, 0.04f);
            oscA (p, Analog, pos::saw, 3, 0.2f, 0.6f, 0.8f);
            oscB (p, Analog, pos::square, 0.4f, 0, 7.0f);
            filter (p, FilterType::LP24, 4500.0f, 0.2f, 0.25f);
            fenv (p, 0.002f, 0.4f, 0.4f, 0.2f);
            amp (p, 0.005f, 0.3f, 0.8f, 0.2f);
            delay (p, divEighthDotted, 0.35f, 0.18f);
            reverb (p, 0.2f, 0.6f, 2.2f);
            break;

        case Role::SupersawLead:
            voice (p, VoiceMode::Poly, 0.0f);
            recipes::apply ("supersaw", p, r);
            filter (p, FilterType::LP24, 9000.0f, 0.1f, 0.15f);
            amp (p, 0.005f, 0.5f, 0.85f, 0.4f);
            reverb (p, 0.3f, 0.7f, 3.5f);
            delay (p, divEighthDotted, 0.3f, 0.15f);
            set (p, P::OutWidth, 1.3f);
            on (p, P::SqOn);
            set (p, P::SqDepth, 0.25f);
            break;

        case Role::Pad:
            oscA (p, Analog, pos::saw, 5, 0.35f, 0.9f, 0.7f);
            oscB (p, Digital, 0.3f, 0.5f, 0, 0.0f, 3, 0.25f);
            filter (p, FilterType::LP24, 2200.0f, 0.15f, 0.1f);
            fenv (p, 0.8f, 2.0f, 0.6f, 2.0f);
            amp (p, 0.8f, 1.5f, 0.85f, 2.2f);
            lfo1 (p, LfoShape::Sine, true, 0.5f, div2Bars);
            set (p, P::M8Amt, 0.15f);            // Movement slot: LFO1 -> cutoff
            modFx (p, ModFxMode::Chorus, 0.35f, 0.45f, 0.4f);
            reverb (p, 0.45f, 0.8f, 5.0f);
            set (p, P::OutWidth, 1.3f);
            break;

        case Role::Pluck:
            oscA (p, Analog, pos::saw, 3, 0.2f, 0.7f, 0.8f);
            oscB (p, Analog, pos::square, 0.3f);
            filter (p, FilterType::LP24, 700.0f, 0.2f, 0.6f);
            fenv (p, 0.001f, 0.22f, 0.0f, 0.2f);
            amp (p, 0.001f, 0.45f, 0.0f, 0.3f);
            delay (p, divEighthDotted, 0.35f, 0.2f);
            reverb (p, 0.25f, 0.6f, 2.5f);
            break;

        case Role::Stab:
            oscA (p, Analog, pos::sawSquare, 3, 0.25f, 0.7f, 0.8f);
            oscB (p, Analog, pos::pulse25, 0.5f);
            filter (p, FilterType::LP24, 1400.0f, 0.3f, 0.5f);
            fenv (p, 0.001f, 0.15f, 0.0f, 0.15f);
            amp (p, 0.001f, 0.25f, 0.0f, 0.15f);
            delay (p, divEighthDotted, 0.3f, 0.15f);
            reverb (p, 0.2f, 0.5f, 1.8f);
            break;

        case Role::Keys:
            recipes::apply ("dx7-epiano", p, r);
            modFx (p, ModFxMode::Chorus, 0.25f, 0.35f, 0.5f);
            reverb (p, 0.2f, 0.5f, 2.0f);
            break;

        case Role::Bell:
            recipes::apply ("fm-bell", p, r);
            reverb (p, 0.3f, 0.7f, 3.0f);
            delay (p, divQuarter, 0.3f, 0.15f);
            break;

        case Role::Arp:
            oscA (p, Analog, pos::square, 1, 0.1f, 0.3f, 0.8f);
            oscB (p, Analog, pos::saw, 0.4f);
            filter (p, FilterType::LP24, 2200.0f, 0.35f, 0.4f);
            fenv (p, 0.001f, 0.15f, 0.1f, 0.1f);
            amp (p, 0.001f, 0.2f, 0.3f, 0.12f);
            delay (p, divEighthDotted, 0.4f, 0.25f);
            reverb (p, 0.2f, 0.5f, 2.0f);
            break;

        case Role::Atmos:
            oscA (p, Digital, 0.8f, 5, 0.3f, 1.0f, 0.6f);
            set (p, P::NoiseType, 1.0f);
            set (p, P::NoiseLevel, 0.25f);
            filter (p, FilterType::BP, 1500.0f, 0.5f, 0.0f);
            lfo2 (p, LfoShape::SmoothRandom, true, 0.2f, div4Bars);
            recipes::addModRoute (p, ModSrc::Lfo2, ModDst::Cutoff, 0.5f);
            amp (p, 2.0f, 2.0f, 1.0f, 4.0f);
            on (p, P::GfxOn);
            set (p, P::GfxMix, 0.5f);
            set (p, P::GfxShimmer, 0.3f);
            reverb (p, 0.6f, 1.0f, 8.0f, 0.3f, 40.0f);
            set (p, P::OutWidth, 1.5f);
            break;

        case Role::VocalChop:
            oscA (p, Formant, 0.5f, 3, 0.15f, 0.6f);
            filter (p, FilterType::Formant, 1000.0f, 0.5f, 0.0f);
            lfo1 (p, LfoShape::Sine, true, 1.0f, divQuarter);
            recipes::addModRoute (p, ModSrc::Lfo1, ModDst::Cutoff, 0.3f);
            amp (p, 0.005f, 0.3f, 0.6f, 0.2f);
            on (p, P::GfxOn);
            set (p, P::GfxMix, 0.2f);
            reverb (p, 0.25f, 0.6f, 2.5f);
            break;

        case Role::Drone:
            oscA (p, Analog, pos::saw, 7, 0.25f, 0.9f, 0.6f);
            oscB (p, Formant, 0.3f, 0.4f, -1);
            filter (p, FilterType::LP24, 800.0f, 0.3f, 0.0f);
            lfo2 (p, LfoShape::SmoothRandom, true, 0.1f, 0);     // 8 bars
            recipes::addModRoute (p, ModSrc::Lfo2, ModDst::Cutoff, 0.3f);
            amp (p, 3.0f, 2.0f, 1.0f, 5.0f);
            reverb (p, 0.5f, 1.0f, 10.0f, 0.4f, 50.0f);
            break;

        // ------------------------------------------------------------------ drums
        case Role::Kick:
            voice (p, VoiceMode::Mono, 0.0f);
            oscA (p, Analog, pos::sine, 1, 0.0f, 0.0f, 1.0f);
            set (p, P::OscPhase, 0.0f);                          // reset phase: consistent transient
            set (p, P::PenvAmt, 30.0f);
            set (p, P::PenvDecay, 0.04f);
            set (p, P::NoiseType, 0.0f);
            set (p, P::NoiseLevel, 0.1f);
            filter (p, FilterType::LP24, 9000.0f, 0.0f, 0.3f);
            fenv (p, 0.0005f, 0.02f, 0.0f, 0.02f);                // click only on the transient
            amp (p, 0.0005f, 0.35f, 0.0f, 0.05f);
            set (p, P::AmpVel, 0.4f);
            drive (p, DriveType::Tube, 0.3f);
            set (p, P::FltKeytrack, 0.0f);
            break;

        case Role::Snare:
            voice (p, VoiceMode::Mono, 0.0f);
            oscA (p, Analog, pos::triangle, 1, 0.0f, 0.0f, 0.55f);
            set (p, P::OscPhase, 0.0f);
            set (p, P::PenvAmt, 12.0f);
            set (p, P::PenvDecay, 0.03f);
            set (p, P::NoiseType, 0.0f);
            set (p, P::NoiseLevel, 0.8f);
            filter (p, FilterType::LP12, 9000.0f, 0.1f, 0.0f);
            amp (p, 0.0005f, 0.18f, 0.0f, 0.12f);
            set (p, P::OutHp, 120.0f);
            reverb (p, 0.15f, 0.3f, 0.8f);
            set (p, P::FltKeytrack, 0.0f);
            break;

        case Role::Clap:
            voice (p, VoiceMode::Mono, 0.0f);
            off (p, P::AOn);
            set (p, P::NoiseType, 0.0f);
            set (p, P::NoiseLevel, 1.0f);
            filter (p, FilterType::BP, 1500.0f, 0.3f, 0.0f);
            amp (p, 0.0005f, 0.12f, 0.0f, 0.1f);
            // Burst texture: a fast S&H LFO jitters the band-pass for the classic clap "flam".
            lfo1 (p, LfoShape::SampleHold, true, 30.0f, 15);      // 1/32
            recipes::addModRoute (p, ModSrc::Lfo1, ModDst::Cutoff, 0.12f);
            set (p, P::Lfo1Retrig, 1.0f);
            reverb (p, 0.25f, 0.35f, 1.0f);
            set (p, P::FltKeytrack, 0.0f);
            break;

        case Role::HiHat:
            voice (p, VoiceMode::Mono, 0.0f);                     // closed hats choke each other
            oscA (p, Metallic, 0.9f, 1, 0.0f, 0.0f, 0.35f);
            set (p, P::NoiseType, 0.0f);
            set (p, P::NoiseLevel, 0.6f);
            filter (p, FilterType::HP, 7000.0f, 0.15f, 0.0f);
            amp (p, 0.0005f, 0.06f, 0.0f, 0.05f);
            set (p, P::FltKeytrack, 0.0f);
            break;

        case Role::Perc:
            voice (p, VoiceMode::Poly, 0.0f);
            oscA (p, Metallic, 0.3f, 1, 0.0f, 0.0f, 0.8f);
            set (p, P::OscPhase, 0.0f);
            set (p, P::PenvAmt, 12.0f);
            set (p, P::PenvDecay, 0.02f);
            filter (p, FilterType::LP12, 6000.0f, 0.1f, 0.0f);
            amp (p, 0.0005f, 0.12f, 0.0f, 0.1f);
            reverb (p, 0.2f, 0.4f, 1.2f);
            break;

        case Role::Count:
            break;
    }

    p.clampAll();
    return p;
}

void applyGenre (Patch& p, Genre g, Role r)
{
    const bool drum = isDrumRole (r);
    switch (g)
    {
        case Genre::MelodicTechno:
        {
            // Basses stay dry and tight; the space belongs to leads, arps and pads.
            const bool low = r == Role::Bass || r == Role::Sub808 || r == Role::Reese || r == Role::AcidBass
                          || r == Role::Rumble || r == Role::OrganBass || r == Role::Growl;
            if (! drum && ! low) { delay (p, divEighthDotted, 0.4f, std::max (0.15f, p[P::DlyMix])); reverb (p, std::max (0.25f, p[P::RevMix]), 0.8f, 4.0f); }
            break;
        }
        case Genre::HardTechno:
            drive (p, r == Role::Kick ? DriveType::Hard : DriveType::Tube, 0.55f);
            if (p.on (P::RevOn)) set (p, P::RevDamp, 0.7f);
            break;
        case Genre::AcidTechno:
            if (r == Role::AcidBass || r == Role::Bass || r == Role::Lead) recipes::apply ("303", p, r);
            break;
        case Genre::MinimalTechno:
            if (! drum) { set (p, P::AmpD, std::min (p[P::AmpD], 0.35f)); set (p, P::RevMix, std::min (p[P::RevMix], 0.2f)); }
            break;
        case Genre::DeepHouse:
            if (! drum && r != Role::Bass) modFx (p, ModFxMode::Chorus, 0.3f, 0.4f, 0.4f);
            if (! drum && r != Role::Sub808) pump (p, 0.45f, 0.5f);
            break;
        case Genre::TechHouse:
            if (! drum && r != Role::Bass) pump (p, 0.4f, 0.55f);
            break;
        case Genre::AfroHouse:
            if (! drum) delay (p, divEighthDotted, 0.35f, std::max (0.15f, p[P::DlyMix]));
            break;
        case Genre::ProgressiveHouse: case Genre::BigRoom: case Genre::FutureBass:
            if (! drum && r != Role::Sub808) pump (p, g == Genre::FutureBass ? 0.9f : 0.65f, 0.4f);
            break;
        case Genre::UKGarage:
            if (r == Role::Bass) recipes::apply ("m1-organ", p, r);
            break;
        case Genre::Amapiano:
            if (r == Role::Bass) recipes::apply ("log-drum", p, r);
            break;
        case Genre::Dubstep:
            if (r == Role::Bass || r == Role::Growl) { recipes::apply ("wobble-1/8", p, r); drive (p, DriveType::Fold, 0.55f); }
            break;
        case Genre::Trance:
            if (r == Role::Pad || r == Role::Lead) recipes::apply ("supersaw", p, r);
            if (! drum) delay (p, divEighthDotted, 0.4f, std::max (0.18f, p[P::DlyMix]));
            break;
        case Genre::HardDance:
            drive (p, DriveType::Hard, 0.6f);
            break;
        case Genre::LiquidDnB:
            if (! drum) { set (p, P::DrvAmt, std::min (p[P::DrvAmt], 0.2f)); reverb (p, std::max (0.25f, p[P::RevMix]), 0.7f, 3.0f); }
            break;
        case Genre::NeuroDnB:
            if (r == Role::Bass || r == Role::Reese) { drive (p, DriveType::Hard, 0.55f); on (p, P::SqOn); set (p, P::SqDepth, 0.45f); }
            break;
        case Genre::Jungle:
            if (! drum) set (p, P::RevDamp, 0.55f);
            break;
        case Genre::Trap: case Genre::Drill:
            if (r == Role::Sub808 || r == Role::Bass) recipes::apply ("808-slide", p, r);
            break;
        case Genre::BoomBap: case Genre::LoFi:
            if (! drum) recipes::apply ("tape-wobble", p, r);
            set (p, P::OutLp, g == Genre::LoFi ? 9000.0f : 13000.0f);
            break;
        case Genre::Reggaeton: case Genre::Dembow: case Genre::Afrobeats:
            if (! drum && p.on (P::RevOn)) set (p, P::RevMix, std::max (p[P::RevMix], 0.2f));
            break;
        case Genre::Phonk:
            if (r == Role::Sub808 || r == Role::Bass) recipes::apply ("808-distorted", p, r);
            if (r == Role::Bell) recipes::apply ("cowbell", p, r);
            break;
        case Genre::Ambient:
            if (! drum) reverb (p, std::max (0.45f, p[P::RevMix]), 1.0f, 8.0f, 0.35f, 40.0f);
            break;
        case Genre::Generic: case Genre::Count:
            break;
    }
    p.clampAll();
}

std::vector<std::pair<Dim, float>> genreDimPriors (Genre g)
{
    using D = Dim;
    switch (g)
    {
        case Genre::MelodicTechno:    return { { D::Space, 0.7f }, { D::Movement, 0.6f }, { D::Brightness, 0.5f }, { D::Energy, 0.6f } };
        case Genre::HardTechno:       return { { D::Grit, 0.8f }, { D::Energy, 0.9f }, { D::Brightness, 0.4f }, { D::Punch, 0.85f } };
        case Genre::AcidTechno:       return { { D::Grit, 0.6f }, { D::Movement, 0.65f }, { D::Energy, 0.8f } };
        case Genre::MinimalTechno:    return { { D::Length, 0.3f }, { D::Space, 0.4f }, { D::Grit, 0.2f }, { D::Brightness, 0.45f } };
        case Genre::DeepHouse:        return { { D::Warmth, 0.8f }, { D::Brightness, 0.4f }, { D::Pump, 0.5f }, { D::Vintage, 0.45f } };
        case Genre::TechHouse:        return { { D::Punch, 0.8f }, { D::Pump, 0.4f }, { D::Grit, 0.4f }, { D::Brightness, 0.55f } };
        case Genre::AfroHouse:        return { { D::Warmth, 0.75f }, { D::Space, 0.6f }, { D::Movement, 0.5f } };
        case Genre::ProgressiveHouse: return { { D::Width, 0.8f }, { D::Space, 0.7f }, { D::Brightness, 0.65f }, { D::Pump, 0.6f } };
        case Genre::UKGarage:         return { { D::Punch, 0.7f }, { D::Brightness, 0.6f }, { D::Length, 0.3f } };
        case Genre::Amapiano:         return { { D::Warmth, 0.7f }, { D::Space, 0.45f } };
        case Genre::BigRoom:          return { { D::Energy, 1.0f }, { D::Width, 0.9f }, { D::Brightness, 0.8f }, { D::Pump, 0.7f } };
        case Genre::FutureBass:       return { { D::Width, 0.9f }, { D::Brightness, 0.75f }, { D::Pump, 0.8f } };
        case Genre::Dubstep:          return { { D::Grit, 0.9f }, { D::Movement, 0.85f }, { D::Metallic, 0.55f } };
        case Genre::Trance:           return { { D::Space, 0.8f }, { D::Width, 0.9f }, { D::Brightness, 0.8f } };
        case Genre::HardDance:        return { { D::Grit, 0.9f }, { D::Energy, 1.0f } };
        case Genre::LiquidDnB:        return { { D::Warmth, 0.7f }, { D::Space, 0.7f }, { D::Brightness, 0.55f } };
        case Genre::NeuroDnB:         return { { D::Grit, 0.85f }, { D::Movement, 0.8f }, { D::Metallic, 0.5f } };
        case Genre::Jungle:           return { { D::Vintage, 0.6f }, { D::Space, 0.5f } };
        case Genre::Trap:             return { { D::Space, 0.5f }, { D::Brightness, 0.4f } };
        case Genre::Drill:            return { { D::Brightness, 0.3f } };
        case Genre::BoomBap:          return { { D::Vintage, 0.8f }, { D::Warmth, 0.8f }, { D::Brightness, 0.35f } };
        case Genre::LoFi:             return { { D::Vintage, 1.0f }, { D::Warmth, 0.9f }, { D::Brightness, 0.3f }, { D::Texture, 0.5f } };
        case Genre::Reggaeton:        return { { D::Brightness, 0.6f }, { D::Space, 0.5f }, { D::Punch, 0.6f } };
        case Genre::Dembow:           return { { D::Punch, 0.8f }, { D::Energy, 0.8f }, { D::Brightness, 0.6f } };
        case Genre::Phonk:            return { { D::Grit, 0.7f }, { D::Vintage, 0.6f } };
        case Genre::Afrobeats:        return { { D::Warmth, 0.7f }, { D::Brightness, 0.6f }, { D::Space, 0.5f } };
        case Genre::Ambient:          return { { D::Space, 1.0f }, { D::Length, 0.9f }, { D::Movement, 0.6f }, { D::Energy, 0.1f } };
        case Genre::Generic: case Genre::Count:
            break;
    }
    return {};
}

void applyVariety (Patch& p, Role r, std::mt19937& rng, float amount, Character c)
{
    // A character still makes its swaps at Mutate 0 (characterChance keeps a floor); only Direct stays put.
    if ((amount <= 0.0f && c == Character::Direct) || isDrumRole (r))
        return;

    std::uniform_real_distribution<float> u (0.0f, 1.0f);
    auto chance = [&] (float prob) { return u (rng) < prob * amount; };
    // Character swaps are the point of the variation: likelier than random detail, still scaled by Mutate.
    auto characterChance = [&] (float prob) { return u (rng) < prob * (0.4f + 0.6f * amount); };
    auto pick = [&] (std::initializer_list<float> options) { return *(options.begin() + (size_t) (u (rng) * ((float) options.size() - 0.001f))); };
    const bool keepsOscillator = r == Role::Sub808 || r == Role::Kick || r == Role::Bell;   // their identity
    // Basses, plus the hoover: a rave lead whose weight is its low mids.
    const bool bassKind = r == Role::Bass || r == Role::Sub808 || r == Role::Reese || r == Role::AcidBass || r == Role::Growl
                       || r == Role::Rumble || r == Role::OrganBass || r == Role::LogDrum || r == Role::Hoover;

    // Oscillator character
    if (p.choice (P::ATable) == Analog && ! keepsOscillator && chance (0.6f))
    {
        switch (c)
        {
            case Character::Darker:     set (p, P::APos, pick ({ pos::triangle, pos::triSaw, pos::saw })); break;
            case Character::Aggressive: set (p, P::APos, pick ({ pos::saw, pos::sawSquare, pos::square, pos::pulse25 })); break;
            case Character::Direct: case Character::Experimental:
                set (p, P::APos, pick ({ pos::saw, pos::sawSquare, pos::square, pos::pulse25, pos::triSaw })); break;
        }
    }
    if (! keepsOscillator)
    {
        if (c == Character::Experimental && characterChance (0.5f))
            set (p, P::ATable, (float) (u (rng) < 0.7f ? Digital : Metallic));
        else if ((c == Character::Darker || c == Character::Aggressive) && p.choice (P::ATable) == Digital && characterChance (0.4f))
            set (p, P::ATable, (float) Analog);                     // warm or raw: back to the analog shapes
        else if (c == Character::Direct && chance (0.25f))
            set (p, P::ATable, (float) (u (rng) < 0.5f ? Digital : Analog));
    }
    if (p.on (P::BOn) && chance (0.5f))
        set (p, P::BFine, p[P::BFine] + (u (rng) - 0.5f) * 14.0f);
    if (chance (0.3f))
        set (p, P::BOct, (float) (u (rng) < 0.5f ? 0 : (u (rng) < 0.5f ? 1 : -1)));

    // Filter flavour: only low-pass sounds change model (a band-pass or formant patch is built around its filter).
    const auto type = (FilterType) p.choice (P::FltType);
    const bool lowPass = type == FilterType::LP12 || type == FilterType::LP24 || type == FilterType::Ladder;
    switch (c)
    {
        case Character::Direct:
            if (chance (0.35f) && type == FilterType::LP24)
                set (p, P::FltType, (float) FilterType::Ladder);
            break;
        case Character::Darker:
            if (type == FilterType::LP12 && characterChance (0.6f)) set (p, P::FltType, (float) FilterType::LP24);
            else if (type == FilterType::LP24 && characterChance (0.5f)) set (p, P::FltType, (float) FilterType::Ladder);
            break;
        case Character::Aggressive:
            if (lowPass && r != Role::Sub808 && characterChance (0.5f))
            {
                const bool scream = ! bassKind && u (rng) < 0.5f;
                set (p, P::FltType, (float) (scream ? FilterType::Scream : FilterType::Diode));
                set (p, P::FltRes, p[P::FltRes] + 0.1f);
            }
            break;
        case Character::Experimental:
            if (lowPass && r != Role::Sub808 && characterChance (0.45f))
            {
                if (! bassKind)
                {
                    const bool formant = u (rng) < 0.6f;
                    set (p, P::FltType, (float) (formant ? FilterType::Formant : FilterType::Comb));
                    if (! formant)
                    {
                        set (p, P::FltCutoff, 261.6f);           // tuned like the comb recipe: rings at the played note
                        set (p, P::FltKeytrack, 1.0f);
                        set (p, P::FltEnvAmt, 0.0f);             // a swept comb is out of tune and spiky
                    }
                }
                else if (! p.on (P::Flt2On))
                {
                    // A formant filter is band-pass: in place of the low-pass it takes the fundamental and the sub
                    // with it. A bass keeps its low-pass and talks through a formant filter beside it.
                    on (p, P::Flt2On);
                    set (p, P::Flt2Type, (float) FilterType::Formant);
                    set (p, P::FltRouting, (float) FilterRouting::Parallel);
                    set (p, P::Flt2Cutoff, 400.0f + 1600.0f * u (rng));
                    set (p, P::Flt2Res, 0.4f + 0.3f * u (rng));
                    set (p, P::Flt2Follow, 0.6f);
                }
            }
            break;
    }
    set (p, P::FltRes, p[P::FltRes] + (u (rng) - 0.5f) * 0.2f * amount);

    // Modulation colour
    if (chance (0.4f))
    {
        static constexpr int divs[] { div2Bars, div1Bar, divHalf, divQuarter, divEighthDotted };
        set (p, P::Lfo1Div, (float) divs[(size_t) (u (rng) * 4.999f)]);
    }

    // FX flavour
    if (p.on (P::DlyOn) && chance (0.5f))
    {
        static constexpr int divs[] { divEighthDotted, divEighth, divQuarter, divQuarterDotted };
        set (p, P::DlyDiv, (float) divs[(size_t) (u (rng) * 3.999f)]);
    }
    if (p.on (P::MfxOn) && chance (0.4f))
        set (p, P::MfxMode, (float) (int) (u (rng) * 3.999f));   // chorus / ensemble / flanger / phaser
    p.clampAll();
}

} // namespace vf::archetypes
