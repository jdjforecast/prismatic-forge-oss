#include "ParamTable.h"

namespace vf
{

//==============================================================================
juce::NormalisableRange<float> ParamSpec::range() const
{
    switch (kind)
    {
        case Kind::Bool:   return { 0.0f, 1.0f, 1.0f };
        case Kind::Int:    return { min, max, 1.0f };
        case Kind::Choice: return { 0.0f, (float) juce::jmax (1, choices.size() - 1), 1.0f };
        case Kind::Float:  break;
    }

    juce::NormalisableRange<float> r { min, max };
    if (skewCentre > min && skewCentre < max)
        r.setSkewForCentre (skewCentre);
    return r;
}

float ParamSpec::normalise (float real) const   { return range().convertTo0to1 (clamp (real)); }
float ParamSpec::denormalise (float norm) const { return clamp (range().convertFrom0to1 (juce::jlimit (0.0f, 1.0f, norm))); }

float ParamSpec::clamp (float real) const
{
    if (! std::isfinite (real))
        return def;

    switch (kind)
    {
        case Kind::Bool:   return real >= 0.5f ? 1.0f : 0.0f;
        case Kind::Int:    return juce::jlimit (min, max, std::round (real));
        case Kind::Choice: return juce::jlimit (0.0f, (float) (choices.size() - 1), std::round (real));
        case Kind::Float:  break;
    }
    return juce::jlimit (min, max, real);
}

//==============================================================================
namespace choices
{
    const juce::StringArray& tables()
    {
        static const juce::StringArray s { "Analog", "Digital", "Formant", "Metallic", "Keys", "Growl" };
        return s;
    }

    const juce::StringArray& syncDivisions()
    {
        static const juce::StringArray s { "8 bars", "4 bars", "2 bars", "1 bar", "1/2", "1/2T", "1/4D", "1/4",
                                           "1/4T", "1/8D", "1/8", "1/8T", "1/16D", "1/16", "1/16T", "1/32", "1/64" };
        return s;
    }

    double divisionInBeats (int index)
    {
        static constexpr double beats[] { 32.0, 16.0, 8.0, 4.0, 2.0, 4.0 / 3.0, 1.5, 1.0,
                                          2.0 / 3.0, 0.75, 0.5, 1.0 / 3.0, 0.375, 0.25, 1.0 / 6.0, 0.125, 0.0625 };
        return beats[juce::jlimit (0, (int) std::size (beats) - 1, index)];
    }

    const juce::StringArray& modSources()
    {
        static const juce::StringArray s { "Off", "LFO 1", "LFO 2", "Mod Env", "Filter Env", "Velocity",
                                           "Mod Wheel", "Aftertouch", "Key Track", "Random" };
        return s;
    }

    const juce::StringArray& modDestinations()
    {
        static const juce::StringArray s { "Off", "Pitch", "Osc A Pos", "Osc B Pos", "Osc B Pitch", "FM", "Cutoff",
                                           "Resonance", "Amp", "Pan", "Noise", "Detune", "Sample Pos",
                                           "Grain Density", "Sub Level" };
        return s;
    }

    const juce::StringArray& keys()
    {
        static const juce::StringArray s { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        return s;
    }

    const juce::StringArray& scales()
    {
        static const juce::StringArray s { "Major", "Minor", "Dorian", "Phrygian", "Mixolydian", "Lydian",
                                           "Harmonic Minor", "Pentatonic Major", "Pentatonic Minor" };
        return s;
    }

    const juce::StringArray& voicings()
    {
        static const juce::StringArray s { "Triad", "7th", "9th", "Sus", "Power", "Stab", "Deep House", "Spread" };
        return s;
    }

    const juce::StringArray& patternStyles()
    {
        static const juce::StringArray s { "Arp Up", "Arp Down", "Arp Up/Down", "Arp Random", "Offbeat Bass",
                                           "Rolling 16ths", "Trance Gate", "Dembow", "Tresillo", "UK Garage",
                                           "Techno Stab", "Broken Chord", "Hip-Hop Bounce", "Pluck Sequence",
                                           "Acid Line", "Reese Roll", "Chord Pump", "Afro Groove", "Sustain" };
        return s;
    }

    const juce::StringArray& patternRates()
    {
        static const juce::StringArray s { "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32" };
        return s;
    }

    double patternRateInBeats (int index)
    {
        static constexpr double beats[] { 1.0, 0.5, 1.0 / 3.0, 0.25, 1.0 / 6.0, 0.125 };
        return beats[juce::jlimit (0, (int) std::size (beats) - 1, index)];
    }

    const juce::StringArray& sceneLengths()
    {
        static const juce::StringArray s { "1 bar", "2 bars", "4 bars", "8 bars", "16 bars" };
        return s;
    }

    int sceneLengthBars (int index)
    {
        static constexpr int bars[] { 1, 2, 4, 8, 16 };
        return bars[juce::jlimit (0, (int) std::size (bars) - 1, index)];
    }

    const juce::StringArray& modFxModes()
    {
        static const juce::StringArray s { "Chorus", "Ensemble", "Flanger", "Phaser", "Tape" };
        return s;
    }

    const juce::StringArray& filterTypes()
    {
        static const juce::StringArray s { "LP12", "LP24", "BP", "HP", "Notch", "Ladder", "Formant", "Comb", "Diode", "Scream" };
        return s;
    }
}

//==============================================================================
namespace
{
    struct Builder
    {
        std::vector<ParamSpec> specs;
        juce::String group;
        int versionHint = 1;

        void add (P p, const char* id, const char* name, Kind kind, float mn, float mx, float def,
                  float centre = 0.0f, const char* unit = "", juce::StringArray ch = {})
        {
            jassert ((int) specs.size() == idx (p)); // entries must follow enum order
            ParamSpec s;
            s.index = p;
            s.id = id;
            s.name = name;
            s.kind = kind;
            s.min = mn;
            s.max = mx;
            s.def = def;
            s.skewCentre = centre;
            s.unit = unit;
            s.choices = std::move (ch);
            s.group = group;
            s.versionHint = versionHint;
            s.scope = group == "macro" || group == "motion"  ? Scope::Performance
                    : group == "vibe" || group == "settings" ? Scope::Session
                    : group == "fx"                         ? Scope::Fx
                                                            : Scope::Sound;
            if (p == P::MasterGain)
                s.scope = Scope::Session;
            specs.push_back (std::move (s));
        }

        void f (P p, const char* id, const char* name, float mn, float mx, float def, float centre = 0.0f, const char* unit = "")
        { add (p, id, name, Kind::Float, mn, mx, def, centre, unit); }

        void i (P p, const char* id, const char* name, int mn, int mx, int def, const char* unit = "")
        { add (p, id, name, Kind::Int, (float) mn, (float) mx, (float) def, 0.0f, unit); }

        void b (P p, const char* id, const char* name, bool def)
        { add (p, id, name, Kind::Bool, 0.0f, 1.0f, def ? 1.0f : 0.0f); }

        void c (P p, const char* id, const char* name, const juce::StringArray& ch, int def)
        { add (p, id, name, Kind::Choice, 0.0f, (float) (ch.size() - 1), (float) def, 0.0f, "", ch); }
    };

    std::vector<ParamSpec> buildTable()
    {
        using namespace choices;
        Builder t;
        t.specs.reserve (kNumParams);

        t.group = "global";
        t.f (P::MasterGain, "master_gain", "Master Gain", -36.0f, 6.0f, -6.0f, 0.0f, "dB");
        t.c (P::VoiceMode, "voice_mode", "Voice Mode", { "Poly", "Mono", "Legato" }, 0);
        t.f (P::Glide, "glide", "Glide", 0.0f, 2.0f, 0.06f, 0.25f, "s");
        t.i (P::BendRange, "bend_range", "Bend Range", 0, 24, 2, "st");
        t.c (P::OscPhase, "osc_phase", "Osc Phase", { "Reset", "Random" }, 1);

        t.group = "osc";
        t.b (P::AOn, "a_on", "Osc A On", true);
        t.c (P::ATable, "a_table", "Osc A Table", tables(), 0);
        t.f (P::APos, "a_pos", "Osc A Position", 0.0f, 1.0f, 0.43f);
        t.f (P::ALevel, "a_level", "Osc A Level", 0.0f, 1.0f, 0.8f);
        t.i (P::AOct, "a_oct", "Osc A Octave", -3, 3, 0);
        t.i (P::ASemi, "a_semi", "Osc A Semi", -12, 12, 0, "st");
        t.f (P::AFine, "a_fine", "Osc A Fine", -100.0f, 100.0f, 0.0f, 0.0f, "ct");
        t.i (P::AUnison, "a_unison", "Osc A Unison", 1, 7, 1);
        t.f (P::ADetune, "a_detune", "Osc A Detune", 0.0f, 1.0f, 0.2f);
        t.f (P::ASpread, "a_spread", "Osc A Spread", 0.0f, 1.0f, 0.6f);

        t.b (P::BOn, "b_on", "Osc B On", false);
        t.c (P::BTable, "b_table", "Osc B Table", tables(), 0);
        t.f (P::BPos, "b_pos", "Osc B Position", 0.0f, 1.0f, 0.71f);
        t.f (P::BLevel, "b_level", "Osc B Level", 0.0f, 1.0f, 0.6f);
        t.i (P::BOct, "b_oct", "Osc B Octave", -3, 3, 0);
        t.i (P::BSemi, "b_semi", "Osc B Semi", -12, 12, 0, "st");
        t.f (P::BFine, "b_fine", "Osc B Fine", -100.0f, 100.0f, 0.0f, 0.0f, "ct");
        t.i (P::BUnison, "b_unison", "Osc B Unison", 1, 7, 1);
        t.f (P::BDetune, "b_detune", "Osc B Detune", 0.0f, 1.0f, 0.2f);
        t.f (P::BSpread, "b_spread", "Osc B Spread", 0.0f, 1.0f, 0.6f);
        t.b (P::BSync, "b_sync", "Osc B Sync", false);
        t.f (P::FmAmount, "fm_amount", "FM B > A", 0.0f, 1.0f, 0.0f);

        t.f (P::SubLevel, "sub_level", "Sub Level", 0.0f, 1.0f, 0.0f);
        t.c (P::SubShape, "sub_shape", "Sub Shape", { "Sine", "Triangle", "Square" }, 0);
        t.c (P::SubOct, "sub_oct", "Sub Octave", { "-1 Oct", "-2 Oct" }, 0);
        t.f (P::NoiseLevel, "noise_level", "Noise Level", 0.0f, 1.0f, 0.0f);
        t.c (P::NoiseType, "noise_type", "Noise Type", { "White", "Pink", "Crackle" }, 0);

        t.f (P::SmpLevel, "smp_level", "Sample Level", 0.0f, 1.0f, 0.0f);
        t.c (P::SmpMode, "smp_mode", "Sample Mode", { "Sampler", "Granular" }, 0);
        t.i (P::SmpRoot, "smp_root", "Sample Root", 0, 127, 60);
        t.i (P::SmpTune, "smp_tune", "Sample Tune", -24, 24, 0, "st");
        t.f (P::SmpStart, "smp_start", "Sample Start", 0.0f, 1.0f, 0.0f);
        t.b (P::SmpLoop, "smp_loop", "Sample Loop", false);
        t.f (P::GrPos, "gr_pos", "Grain Position", 0.0f, 1.0f, 0.3f);
        t.f (P::GrSize, "gr_size", "Grain Size", 10.0f, 500.0f, 80.0f, 100.0f, "ms");
        t.f (P::GrDensity, "gr_density", "Grain Density", 1.0f, 80.0f, 20.0f, 20.0f, "/s");
        t.f (P::GrSpray, "gr_spray", "Grain Spray", 0.0f, 1.0f, 0.1f);
        t.f (P::GrPitchRand, "gr_pitch_rand", "Grain Pitch Rand", 0.0f, 12.0f, 0.0f, 0.0f, "st");
        t.f (P::GrReverse, "gr_reverse", "Grain Reverse", 0.0f, 1.0f, 0.0f);

        t.group = "filter";
        t.c (P::FltType, "flt_type", "Filter Type", filterTypes(), 1);
        t.f (P::FltCutoff, "flt_cutoff", "Cutoff", 20.0f, 20000.0f, 9000.0f, 1000.0f, "Hz");
        t.f (P::FltRes, "flt_res", "Resonance", 0.0f, 1.0f, 0.15f);
        t.f (P::FltDrive, "flt_drive", "Filter Drive", 0.0f, 1.0f, 0.0f);
        t.f (P::FltKeytrack, "flt_keytrack", "Key Track", 0.0f, 1.0f, 0.3f);
        t.f (P::FltEnvAmt, "flt_env_amt", "Filter Env Amount", -1.0f, 1.0f, 0.2f);

        t.group = "env";
        t.f (P::AmpA, "amp_a", "Amp Attack", 0.0005f, 10.0f, 0.003f, 0.5f, "s");
        t.f (P::AmpD, "amp_d", "Amp Decay", 0.001f, 10.0f, 0.3f, 0.5f, "s");
        t.f (P::AmpS, "amp_s", "Amp Sustain", 0.0f, 1.0f, 0.8f);
        t.f (P::AmpR, "amp_r", "Amp Release", 0.001f, 12.0f, 0.25f, 0.5f, "s");
        t.f (P::AmpVel, "amp_vel", "Velocity Sens", 0.0f, 1.0f, 0.5f);
        t.f (P::FltA, "flt_a", "Filter Attack", 0.0005f, 10.0f, 0.003f, 0.5f, "s");
        t.f (P::FltD, "flt_d", "Filter Decay", 0.001f, 10.0f, 0.4f, 0.5f, "s");
        t.f (P::FltS, "flt_s", "Filter Sustain", 0.0f, 1.0f, 0.3f);
        t.f (P::FltR, "flt_r", "Filter Release", 0.001f, 12.0f, 0.3f, 0.5f, "s");
        t.f (P::ModA, "mod_a", "Mod Attack", 0.0005f, 10.0f, 0.003f, 0.5f, "s");
        t.f (P::ModD, "mod_d", "Mod Decay", 0.001f, 10.0f, 0.5f, 0.5f, "s");
        t.f (P::ModS, "mod_s", "Mod Sustain", 0.0f, 1.0f, 0.0f);
        t.f (P::ModR, "mod_r", "Mod Release", 0.001f, 12.0f, 0.3f, 0.5f, "s");
        t.f (P::PenvAmt, "penv_amt", "Pitch Env Amount", -48.0f, 48.0f, 0.0f, 0.0f, "st");
        t.f (P::PenvDecay, "penv_decay", "Pitch Env Decay", 0.005f, 2.0f, 0.12f, 0.2f, "s");

        t.group = "mod";
        const juce::StringArray lfoShapes { "Sine", "Triangle", "Saw", "Square", "S&H", "Smooth" };
        t.c (P::Lfo1Shape, "lfo1_shape", "LFO 1 Shape", lfoShapes, 0);
        t.b (P::Lfo1Sync, "lfo1_sync", "LFO 1 Sync", true);
        t.f (P::Lfo1Rate, "lfo1_rate", "LFO 1 Rate", 0.01f, 30.0f, 2.0f, 2.0f, "Hz");
        t.c (P::Lfo1Div, "lfo1_div", "LFO 1 Division", syncDivisions(), 7);
        t.b (P::Lfo1Retrig, "lfo1_retrig", "LFO 1 Retrigger", false);
        t.c (P::Lfo2Shape, "lfo2_shape", "LFO 2 Shape", lfoShapes, 1);
        t.b (P::Lfo2Sync, "lfo2_sync", "LFO 2 Sync", true);
        t.f (P::Lfo2Rate, "lfo2_rate", "LFO 2 Rate", 0.01f, 30.0f, 0.5f, 2.0f, "Hz");
        t.c (P::Lfo2Div, "lfo2_div", "LFO 2 Division", syncDivisions(), 3);
        t.b (P::Lfo2Retrig, "lfo2_retrig", "LFO 2 Retrigger", false);

        static const char* srcIds[] { "mod1_src", "mod2_src", "mod3_src", "mod4_src", "mod5_src", "mod6_src", "mod7_src", "mod8_src" };
        static const char* dstIds[] { "mod1_dst", "mod2_dst", "mod3_dst", "mod4_dst", "mod5_dst", "mod6_dst", "mod7_dst", "mod8_dst" };
        static const char* amtIds[] { "mod1_amt", "mod2_amt", "mod3_amt", "mod4_amt", "mod5_amt", "mod6_amt", "mod7_amt", "mod8_amt" };
        static const char* srcNames[] { "Mod 1 Source", "Mod 2 Source", "Mod 3 Source", "Mod 4 Source", "Mod 5 Source", "Mod 6 Source", "Mod 7 Source", "Mod 8 Source" };
        static const char* dstNames[] { "Mod 1 Dest", "Mod 2 Dest", "Mod 3 Dest", "Mod 4 Dest", "Mod 5 Dest", "Mod 6 Dest", "Mod 7 Dest", "Mod 8 Dest" };
        static const char* amtNames[] { "Mod 1 Amount", "Mod 2 Amount", "Mod 3 Amount", "Mod 4 Amount", "Mod 5 Amount", "Mod 6 Amount", "Mod 7 Amount", "Mod 8 Amount" };

        for (int s = 0; s < 8; ++s)                          // the v1 slots (9-16 are appended below)
        {
            const auto base = modSrc (s);
            const bool movementSlot = (s == kMovementSlot);
            t.c (base, srcIds[s], srcNames[s], modSources(), movementSlot ? (int) ModSrc::Lfo1 : 0);
            t.c (base + 1, dstIds[s], dstNames[s], modDestinations(), movementSlot ? (int) ModDst::Cutoff : 0);
            t.f (base + 2, amtIds[s], amtNames[s], -1.0f, 1.0f, 0.0f);
        }

        t.group = "macro";
        t.f (P::MacroEnergy, "macro_energy", "Energy", 0.0f, 1.0f, 0.5f);
        t.f (P::MacroTone, "macro_tone", "Tone", 0.0f, 1.0f, 0.5f);
        t.f (P::MacroSpace, "macro_space", "Space", 0.0f, 1.0f, 0.5f);
        t.f (P::MacroMovement, "macro_movement", "Movement", 0.0f, 1.0f, 0.5f);
        t.f (P::MacroGrit, "macro_grit", "Grit", 0.0f, 1.0f, 0.5f);
        t.f (P::MacroLength, "macro_length", "Length", 0.0f, 1.0f, 0.5f);
        t.f (P::MacroPump, "macro_pump", "Pump", 0.0f, 1.0f, 0.5f);
        t.f (P::MacroTexture, "macro_texture", "Texture", 0.0f, 1.0f, 0.5f);

        t.group = "fx";
        t.b (P::DrvOn, "drv_on", "Drive On", false);
        t.c (P::DrvType, "drv_type", "Drive Type", { "Tube", "Fold", "Crush", "Hard", "Tape", "Transformer" }, 0);
        t.f (P::DrvAmt, "drv_amt", "Drive Amount", 0.0f, 1.0f, 0.3f);
        t.f (P::DrvTone, "drv_tone", "Drive Tone", 0.0f, 1.0f, 0.5f);
        t.f (P::DrvMix, "drv_mix", "Drive Mix", 0.0f, 1.0f, 1.0f);

        t.b (P::MfxOn, "mfx_on", "Mod FX On", false);
        t.c (P::MfxMode, "mfx_mode", "Mod FX Mode", modFxModes(), 0);
        t.f (P::MfxRate, "mfx_rate", "Mod FX Rate", 0.05f, 5.0f, 0.5f, 0.8f, "Hz");
        t.f (P::MfxDepth, "mfx_depth", "Mod FX Depth", 0.0f, 1.0f, 0.4f);
        t.f (P::MfxFeedback, "mfx_feedback", "Mod FX Feedback", 0.0f, 0.9f, 0.3f);
        t.f (P::MfxMix, "mfx_mix", "Mod FX Mix", 0.0f, 1.0f, 0.4f);

        t.b (P::GfxOn, "gfx_on", "Granular On", false);
        t.f (P::GfxSize, "gfx_size", "Granular Size", 20.0f, 500.0f, 120.0f, 120.0f, "ms");
        t.f (P::GfxDensity, "gfx_density", "Granular Density", 1.0f, 60.0f, 12.0f, 12.0f, "/s");
        t.i (P::GfxPitch, "gfx_pitch", "Granular Pitch", -12, 12, 0, "st");
        t.f (P::GfxShimmer, "gfx_shimmer", "Granular Shimmer", 0.0f, 1.0f, 0.0f);
        t.f (P::GfxSpray, "gfx_spray", "Granular Spray", 0.0f, 1.0f, 0.3f);
        t.f (P::GfxReverse, "gfx_reverse", "Granular Reverse", 0.0f, 1.0f, 0.0f);
        t.b (P::GfxFreeze, "gfx_freeze", "Granular Freeze", false);
        t.f (P::GfxFeedback, "gfx_feedback", "Granular Feedback", 0.0f, 0.9f, 0.0f);
        t.f (P::GfxMix, "gfx_mix", "Granular Mix", 0.0f, 1.0f, 0.3f);

        t.b (P::DlyOn, "dly_on", "Delay On", false);
        t.c (P::DlyDiv, "dly_div", "Delay Time", syncDivisions(), 9);
        t.f (P::DlyFeedback, "dly_feedback", "Delay Feedback", 0.0f, 0.95f, 0.35f);
        t.b (P::DlyPingPong, "dly_pingpong", "Delay Ping-Pong", true);
        t.f (P::DlyTone, "dly_tone", "Delay Tone", 0.0f, 1.0f, 0.5f);
        t.f (P::DlyMix, "dly_mix", "Delay Mix", 0.0f, 1.0f, 0.2f);

        t.b (P::RevOn, "rev_on", "Reverb On", true);
        t.f (P::RevSize, "rev_size", "Reverb Size", 0.0f, 1.0f, 0.5f);
        t.f (P::RevDecay, "rev_decay", "Reverb Decay", 0.2f, 20.0f, 2.5f, 3.0f, "s");
        t.f (P::RevDamp, "rev_damp", "Reverb Damping", 0.0f, 1.0f, 0.4f);
        t.f (P::RevPredelay, "rev_predelay", "Reverb Pre-Delay", 0.0f, 200.0f, 10.0f, 40.0f, "ms");
        t.f (P::RevMix, "rev_mix", "Reverb Mix", 0.0f, 1.0f, 0.15f);

        t.b (P::PumpOn, "pump_on", "Pump On", false);
        t.c (P::PumpRate, "pump_rate", "Pump Rate", { "1/8", "1/4", "1/2", "1 bar" }, 1);
        t.f (P::PumpDepth, "pump_depth", "Pump Depth", 0.0f, 1.0f, 0.6f);
        t.f (P::PumpCurve, "pump_curve", "Pump Curve", 0.0f, 1.0f, 0.5f);

        t.b (P::SqOn, "sq_on", "Squash On", false);
        t.f (P::SqDepth, "sq_depth", "Squash Depth", 0.0f, 1.0f, 0.3f);
        t.f (P::SqTime, "sq_time", "Squash Time", 0.0f, 1.0f, 0.5f);

        t.f (P::OutWidth, "out_width", "Width", 0.0f, 2.0f, 1.0f);
        t.f (P::OutHp, "out_hp", "Output High-Pass", 20.0f, 2000.0f, 20.0f, 200.0f, "Hz");
        t.f (P::OutLp, "out_lp", "Output Low-Pass", 500.0f, 20000.0f, 20000.0f, 5000.0f, "Hz");
        t.f (P::OutTilt, "out_tilt", "Tilt EQ", -1.0f, 1.0f, 0.0f);
        t.b (P::OutMonoBass, "out_monobass", "Mono Bass", true);
        t.f (P::PatchLevel, "patch_level", "Patch Level", -24.0f, 24.0f, 0.0f, 0.0f, "dB");   // loudness match per preset (state stores dB, so widening is safe)

        t.group = "vibe";
        t.b (P::VibeOn, "vibe_on", "Vibe On", false);
        t.c (P::VibeKey, "vibe_key", "Key", keys(), 9);
        t.c (P::VibeScale, "vibe_scale", "Scale", scales(), 1);
        t.b (P::VibeLock, "vibe_lock", "Scale Lock", true);
        t.c (P::VibeChords, "vibe_chords", "Chord Mode", { "Off", "Any Key", "White Keys" }, 0);
        t.c (P::VibeVoicing, "vibe_voicing", "Voicing", voicings(), 1);
        t.b (P::VibeVoiceLead, "vibe_voicelead", "Voice Leading", true);
        t.i (P::VibeOctave, "vibe_octave", "Chord Octave", -2, 2, 0);
        t.b (P::PatOn, "pat_on", "Pattern On", false);
        t.c (P::PatStyle, "pat_style", "Pattern Style", patternStyles(), 0);
        t.c (P::PatRate, "pat_rate", "Pattern Rate", patternRates(), 3);
        t.f (P::PatSwing, "pat_swing", "Swing", 0.0f, 1.0f, 0.0f);
        // 1.0 = each style's designed note length; lower = stabbier (saved sets keep their value).
        t.f (P::PatGate, "pat_gate", "Gate", 0.05f, 1.0f, 1.0f);
        t.i (P::PatOctaves, "pat_octaves", "Octaves", 1, 3, 1);
        t.c (P::MidiOut, "midi_out", "MIDI Out", { "Off", "Vibe Notes" }, 0);

        t.group = "motion";
        t.b (P::SceneBuild, "scene_build", "Scene Build", false);
        t.b (P::SceneDrop, "scene_drop", "Scene Drop", false);
        t.b (P::SceneBreakdown, "scene_breakdown", "Scene Breakdown", false);
        t.b (P::SceneFill, "scene_fill", "Scene Fill", false);
        t.b (P::SceneTapeStop, "scene_tapestop", "Scene Tape Stop", false);
        t.b (P::SceneWashOut, "scene_washout", "Scene Wash Out", false);
        t.c (P::SceneLength, "scene_length", "Scene Length", sceneLengths(), 3);
        t.f (P::MotionAmount, "motion_amount", "Motion Amount", 0.0f, 1.0f, 1.0f);

        t.group = "osc";
        // Direct: the sample bypasses the synth filter and amp envelope (layering a sample as-is).
        t.c (P::SmpRoute, "smp_route", "Sample Route", { "Filter + Amp", "Direct" }, 0);
        t.group = "vibe";
        // Held Keys: patterns play the keys / chords you hold. Chord Track: they play the chord
        // track with the transport, no keys needed.
        t.c (P::PatSource, "pat_source", "Pattern Source", { "Held Keys", "Chord Track" }, 0);
        t.group = "motion";
        // On: scenes are written as real parameter automation (Ableton records it with Automation Arm).
        t.b (P::MotionPrint, "motion_print", "Print Motion", false);
        t.group = "vibe";
        // Jam: chords you play keep looping after you let go, until the next chord; the lanes
        // follow the sound type and tempo automatically.
        t.b (P::VibeJam, "vibe_jam", "Jam Mode", false);
        t.group = "fx";
        // Reverb character. Hall is the original algorithm (older presets sound the same).
        t.c (P::RevType, "rev_type", "Reverb Type", { "Hall", "Plate", "Room", "Spring", "Shimmer" }, 0);
        // Delay character. Digital is the original delay; ping-pong works with every mode.
        t.c (P::DlyMode, "dly_mode", "Delay Mode", { "Digital", "Tape", "Reverse" }, 0);
        t.group = "filter";
        // Filter 2: serial (after filter 1) or parallel (beside it). Follow = how much it moves with
        // filter 1's key track, envelope and modulation.
        t.b (P::Flt2On, "flt2_on", "Filter 2 On", false);
        t.c (P::Flt2Type, "flt2_type", "Filter 2 Type", filterTypes(), 3);
        t.f (P::Flt2Cutoff, "flt2_cutoff", "Filter 2 Cutoff", 20.0f, 20000.0f, 250.0f, 1000.0f, "Hz");
        t.f (P::Flt2Res, "flt2_res", "Filter 2 Resonance", 0.0f, 1.0f, 0.1f);
        t.c (P::FltRouting, "flt_routing", "Filter Routing", { "Serial", "Parallel" }, 0);
        t.f (P::Flt2Follow, "flt2_follow", "Filter 2 Follow", 0.0f, 1.0f, 0.0f);
        t.group = "motion";
        // XY morph between the four variations (A top-left, B top-right, C bottom-left, D bottom-right).
        t.b (P::MorphOn, "morph_on", "Morph On", false);
        t.f (P::MorphX, "morph_x", "Morph X", 0.0f, 1.0f, 0.0f);
        t.f (P::MorphY, "morph_y", "Morph Y", 0.0f, 1.0f, 0.0f);
        // Dice: each press (rising edge) rolls four new variations around the current sound.
        t.b (P::Dice, "dice", "Dice", false);
        t.f (P::DiceAmount, "dice_amount", "Dice Amount", 0.0f, 1.0f, 0.35f);

        // ---- Prismatic Forge additions: version hint 2, append-only from here -----------------
        t.versionHint = 2;
        t.group = "settings";
        // Host transport stop: voices fade in 5 ms (default), voices fade and the effect tails are
        // cleared, or everything releases naturally. Sequencer lanes and Jam stop in every mode.
        t.c (P::OnStop, "on_stop", "On Stop", { "Fade Voices", "Fade Voices + Clear FX", "Let Ring" }, 0);
        // Sound engine revision. A set saved before this parameter existed loads as 1 and keeps the sound it was made
        // with; new instances use the latest. 2 (SQ-06): the time-based and modulation effects add no bass below 120 Hz,
        // and Mono bass works on the voice bus before them (the mid untouched). 3 (SQ-04): the ladder keeps its bass as
        // the resonance rises and self-oscillates at full resonance. 4..16: room for later revisions. The default is the
        // newest (new instances); saved sets keep theirs. 6 (SEQ-3): the sum with the lane parts and drums has a ceiling (vibe::kLaneMixEngine).
        t.i (P::EngineVersion, "engine_version", "Engine Version", 1, 16, 6);
        // Human feel (PF-062): chord notes strummed apart (ms between notes, low to high), velocity and timing jitter
        // (deterministic per step: a loop repeats), and the whole sequencer pushed (-) or laid back (+).
        t.group = "vibe";
        t.f (P::PatStrum, "pat_strum", "Strum", 0.0f, 80.0f, 0.0f, 20.0f, "ms");
        t.f (P::PatVelJitter, "pat_vel_jitter", "Velocity Jitter", 0.0f, 1.0f, 0.0f);
        t.f (P::PatTimeJitter, "pat_time_jitter", "Timing Jitter", 0.0f, 1.0f, 0.0f);
        t.f (P::PatTimeShift, "pat_time_shift", "Timing Shift", -30.0f, 30.0f, 0.0f, 0.0f, "ms");
        // Chord splitter (AL-04): the held chord split by register - lowest note to the Bass lane (Split Sub adds an
        // octave under it), a far-above top note to the Free lane, the rest voice-led to the Chords and Arp lanes.
        t.b (P::VibeSplit, "vibe_split", "Chord Split", false);
        t.b (P::VibeSplitSub, "vibe_split_sub", "Split Sub", false);
        // Amp envelope curves (SQ-05): attack from nearly linear (0) to snappy (1), 0.5 = the curve before SQ-05;
        // decay and release from nearly linear (0) to exponential (1, the curve before). Stage times keep their meaning.
        t.group = "env";
        t.f (P::AmpACurve, "amp_a_curve", "Attack Curve", 0.0f, 1.0f, 0.5f);
        t.f (P::AmpDCurve, "amp_d_curve", "Decay Curve", 0.0f, 1.0f, 1.0f);
        t.f (P::AmpRCurve, "amp_r_curve", "Release Curve", 0.0f, 1.0f, 1.0f);
        // Unison (SQ-03). Phase per oscillator: Global follows Osc Phase (the behaviour before SQ-03); Reset starts its
        // unison voices at fixed offsets that start at their steady level (a single voice at 0); Random draws new phases each note
        // (seeded: offline renders repeat); Free lets them run on from the voice's last note. Detune curve: Super (the
        // law before SQ-03: dense centre, wide outer voices), Linear (even steps), Exponential (a tight centre).
        t.group = "osc";
        t.c (P::APhase, "a_phase", "Osc A Phase", { "Global", "Reset", "Random", "Free" }, 0);
        t.c (P::BPhase, "b_phase", "Osc B Phase", { "Global", "Reset", "Random", "Free" }, 0);
        t.c (P::ADetuneCurve, "a_detune_curve", "Osc A Detune Curve", { "Super", "Linear", "Exponential" }, 0);
        t.c (P::BDetuneCurve, "b_detune_curve", "Osc B Detune Curve", { "Super", "Linear", "Exponential" }, 0);
        // SVF morph (SQ-04): on the LP12 filter, the response slides LP (0) -> BP (0.5) -> HP (1).
        t.group = "filter";
        t.f (P::FltMorph, "flt_morph", "Filter Morph", 0.0f, 1.0f, 0.0f);
        // Quality (SQ-11): the voice's filter and drive (and an FM / sync oscillator pair) run at 1x (Draft), 2x (Standard)
        // or 4x (HQ) the host rate; a note keeps the mode it started with. HQ Offline: 4x when the host renders offline.
        t.group = "settings";
        t.c (P::Quality, "quality", "Quality", { "Draft", "Standard", "HQ" }, 1);
        t.b (P::QualityOfflineHq, "quality_offline_hq", "HQ Offline", true);
        // Modulation slots 9-16 and an invert switch per slot (PF-043): invert flips the source - 1 - x for a
        // one-way source (envelopes, velocity, wheel, pressure), -x for a two-way one (LFOs, key track, random).
        t.group = "mod";
        for (int s = 8; s < kNumModSlots; ++s)
        {
            const juce::String n (s + 1);
            t.c (modSrc (s), ("mod" + n + "_src").toRawUTF8(), ("Mod " + n + " Source").toRawUTF8(), modSources(), 0);
            t.c (modDst (s), ("mod" + n + "_dst").toRawUTF8(), ("Mod " + n + " Dest").toRawUTF8(), modDestinations(), 0);
            t.f (modAmt (s), ("mod" + n + "_amt").toRawUTF8(), ("Mod " + n + " Amount").toRawUTF8(), -1.0f, 1.0f, 0.0f);
        }
        for (int s = 0; s < kNumModSlots; ++s)
        {
            const juce::String n (s + 1);
            t.b (modInv (s), ("mod" + n + "_inv").toRawUTF8(), ("Mod " + n + " Invert").toRawUTF8(), false);
        }
        // LFO phase and smooth (PF-047): where in its cycle the LFO starts (also when synced or retriggered), and a
        // slew that rounds its corners - its time is a share of the cycle, so it follows the rate and the tempo.
        t.f (P::Lfo1Phase, "lfo1_phase", "LFO 1 Phase", 0.0f, 360.0f, 0.0f, 0.0f, "deg");
        t.f (P::Lfo1Smooth, "lfo1_smooth", "LFO 1 Smooth", 0.0f, 1.0f, 0.0f);
        t.f (P::Lfo2Phase, "lfo2_phase", "LFO 2 Phase", 0.0f, 360.0f, 0.0f, 0.0f, "deg");
        t.f (P::Lfo2Smooth, "lfo2_smooth", "LFO 2 Smooth", 0.0f, 1.0f, 0.0f);
        // Keyboard (PF-044, SPEC 13.1): Auto takes the MIDI device names and the notes played; a size always wins.
        t.group = "settings";
        t.c (P::ControllerKeys, "controller_keys", "Keyboard", { "Auto", "25 keys", "37 keys", "49 keys", "61 keys", "88 keys" }, 0);
        // MPE (PF-045, SPEC 13.2): lower zone, master channel 1, member channels 2-16. Off plays every channel as one.
        t.b (P::MpeOn, "mpe_on", "MPE", false);
        t.c (P::MpeBendRange, "mpe_bend_range", "MPE Bend Range", { "2 semitones", "12 semitones", "24 semitones", "48 semitones", "96 semitones" }, 3);
        // Fit chords to the keyboard (PF-044's zone): on for new instances; sets saved before it load with it off, so
        // their chords play as they were made (review 2026-10-08 C1).
        t.b (P::ControllerZone, "controller_zone", "Fit Chords to Keyboard", true);
        // Squash as a 3-band OTT (SQ-07): how much each band compresses (1 = as before), where the bands split, and
        // makeup gain that keeps the loudness of what goes in (off: the fixed +3 dB of before).
        t.group = "fx";
        t.f (P::SqLow, "sq_low", "Squash Low", 0.0f, 1.0f, 1.0f);
        t.f (P::SqMid, "sq_mid", "Squash Mid", 0.0f, 1.0f, 1.0f);
        t.f (P::SqHigh, "sq_high", "Squash High", 0.0f, 1.0f, 1.0f);
        t.f (P::SqSplitLow, "sq_split_low", "Squash Low Split", 40.0f, 500.0f, 120.0f, 120.0f, "Hz");
        t.f (P::SqSplitHigh, "sq_split_high", "Squash High Split", 1000.0f, 10000.0f, 2500.0f, 2500.0f, "Hz");
        t.b (P::SqAutoGain, "sq_auto_gain", "Squash Auto Gain", false);
        // Dimension expander (SQ-09): side only, from two modulated taps of the mid; the mono sum never changes.
        t.b (P::DimOn, "dim_on", "Dimension On", false);
        t.f (P::DimMix, "dim_mix", "Dimension Mix", 0.0f, 1.0f, 0.5f);
        t.f (P::DimTime, "dim_time", "Dimension Time", 5.0f, 15.0f, 10.0f, 0.0f, "ms");
        t.f (P::DimRate, "dim_rate", "Dimension Rate", 0.05f, 2.0f, 0.4f, 0.4f, "Hz");
        t.f (P::DimDepth, "dim_depth", "Dimension Depth", 0.0f, 1.0f, 0.5f);
        // Transient layer (SQ-10): a short attack on every note, after the amp envelope, with its own decay.
        t.group = "transient";
        t.b (P::TrOn, "tr_on", "Transient On", false);
        t.c (P::TrType, "tr_type", "Transient Type", { "Click", "Noise burst", "Metal tick", "Chiff", "Sample" }, 0);
        t.f (P::TrLevel, "tr_level", "Transient Level", 0.0f, 1.0f, 0.5f);
        t.f (P::TrLength, "tr_length", "Transient Length", 5.0f, 50.0f, 15.0f, 15.0f, "ms");
        t.f (P::TrTone, "tr_tone", "Transient Tone", 0.0f, 1.0f, 0.5f);
        t.f (P::TrHp, "tr_hp", "Transient High-pass", 20.0f, 2000.0f, 100.0f, 200.0f, "Hz");
        t.f (P::TrStart, "tr_start", "Transient Sample Start", 0.0f, 1.0f, 0.0f);

        // Analog life (A2, engine 5 and later): per-note drift, per-voice variance, warmth before the filter, wider unison.
        t.group = "analog";
        t.f (P::Drift, "drift", "Drift", 0.0f, 1.0f, 0.0f);
        t.f (P::VoiceVariance, "voice_variance", "Voice Variance", 0.0f, 1.0f, 0.0f);
        t.f (P::Warmth, "warmth", "Warmth", 0.0f, 1.0f, 0.0f);
        t.c (P::UnisonStack, "unison_stack", "Unison Stack", { "x1", "x2" }, 0);

        jassert ((int) t.specs.size() == kNumParams);
        for (auto p : hostOrder())
            t.specs[(size_t) idx (p)].automatable = true;
        // D7 (proposal, the maintainer decides): three of the last four automatable slots, where they already sit (host order is
        // never changed: moving them into hostOrder() would renumber every parameter after them). The fourth is kept for
        // AL-01's Chaos depth.
        for (auto p : automatableInPlace())
            t.specs[(size_t) idx (p)].automatable = true;
        return std::move (t.specs);
    }
}

const std::vector<ParamSpec>& paramTable()
{
    static const std::vector<ParamSpec> table = buildTable();
    return table;
}

const ParamSpec& spec (P p) { return paramTable()[(size_t) idx (p)]; }

int findParamIndex (const juce::String& id)
{
    static const std::unordered_map<juce::String, int> lookup = []
    {
        std::unordered_map<juce::String, int> m;
        for (const auto& s : paramTable())
            m[s.id] = idx (s.index);
        return m;
    }();

    const auto it = lookup.find (id);
    return it == lookup.end() ? -1 : it->second;
}

const std::vector<P>& automatableInPlace()
{
    static const std::vector<P> list { P::FltMorph, P::DimMix, P::TrLevel };
    return list;
}

const std::vector<P>& hostOrder()
{
    // Append-only. Ableton auto-populates its device panel only for <= 64 automatable parameters.
    static const std::vector<P> order {
        // Macros (hardware banks / Push / MPK DAW mode land here first)
        P::MacroEnergy, P::MacroTone, P::MacroSpace, P::MacroMovement,
        P::MacroGrit, P::MacroLength, P::MacroPump, P::MacroTexture,
        // Motion scenes
        P::SceneBuild, P::SceneDrop, P::SceneBreakdown, P::SceneFill,
        P::SceneTapeStop, P::SceneWashOut, P::SceneLength, P::MotionAmount,
        // Sound performance controls
        P::FltCutoff, P::FltRes, P::FltEnvAmt, P::FltDrive, P::APos, P::BPos, P::FmAmount, P::Glide,
        P::SmpLevel, P::SubLevel, P::NoiseLevel, P::GrPos, P::AmpA, P::AmpR,
        // FX performance controls
        P::DrvAmt, P::SqDepth, P::MfxMix, P::GfxMix, P::GfxFreeze, P::DlyMix, P::DlyFeedback,
        P::RevMix, P::RevDecay, P::PumpDepth, P::OutWidth, P::OutHp, P::OutLp, P::OutTilt,
        P::Lfo1Rate, P::MasterGain,
        // Vibe
        P::VibeOn, P::VibeKey, P::VibeScale, P::VibeChords, P::VibeVoicing,
        P::PatOn, P::PatStyle, P::PatRate, P::PatSwing, P::PatGate,
        P::VibeJam,
        // Performance: XY morph and dice (MIDI / pad mappable)
        P::MorphX, P::MorphY, P::Dice
    };
    jassert (order.size() <= 64);
    return order;
}

#if ! VF_HEADLESS
juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    std::vector<bool> added ((size_t) kNumParams, false);
    std::vector<P> ordered = hostOrder();
    for (auto p : ordered)
        added[(size_t) idx (p)] = true;
    for (int i = 0; i < kNumParams; ++i)
        if (! added[(size_t) i])
            ordered.push_back ((P) i);

    for (auto p : ordered)
    {
        const auto& s = spec (p);
        const juce::ParameterID pid { s.id, s.versionHint };

        switch (s.kind)
        {
            case Kind::Float:
            {
                // Readable values in the host and the knob popups ("1.00", not "1.0000000").
                const float span = s.max - s.min;
                const int decimals = span <= 2.0f ? 2 : (span <= 50.0f ? 1 : 0);
                layout.add (std::make_unique<juce::AudioParameterFloat> (pid, s.name, s.range(), s.def,
                    juce::AudioParameterFloatAttributes().withLabel (s.unit).withAutomatable (s.automatable)
                        .withStringFromValueFunction ([decimals] (float v, int) { return juce::String (v, decimals); })));
            }
                break;
            case Kind::Int:
                layout.add (std::make_unique<juce::AudioParameterInt> (pid, s.name, (int) s.min, (int) s.max, (int) s.def,
                    juce::AudioParameterIntAttributes().withLabel (s.unit).withAutomatable (s.automatable)));
                break;
            case Kind::Bool:
                layout.add (std::make_unique<juce::AudioParameterBool> (pid, s.name, s.def >= 0.5f,
                    juce::AudioParameterBoolAttributes().withAutomatable (s.automatable)));
                break;
            case Kind::Choice:
                layout.add (std::make_unique<juce::AudioParameterChoice> (pid, s.name, s.choices, (int) s.def,
                    juce::AudioParameterChoiceAttributes().withAutomatable (s.automatable)));
                break;
        }
    }

    return layout;
}
#endif

} // namespace vf
