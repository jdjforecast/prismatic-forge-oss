#pragma once

#if VF_HEADLESS
 // OSS-04: the headless build has JUCE's parameter classes but not the parameter tree (juce_audio_processors needs the GUI).
 #include <juce_audio_processors_headless/juce_audio_processors_headless.h>
 #include <juce_data_structures/juce_data_structures.h>
#else
 #include <juce_audio_processors/juce_audio_processors.h>
#endif
#include <array>

namespace vf
{

// Single source of truth for every parameter. The enum order is internal only;
// hosts identify parameters by the string IDs in ParamTable.cpp, which must never change.
enum class P : int
{
    // Global
    MasterGain, VoiceMode, Glide, BendRange, OscPhase,

    // Oscillator A
    AOn, ATable, APos, ALevel, AOct, ASemi, AFine, AUnison, ADetune, ASpread,

    // Oscillator B
    BOn, BTable, BPos, BLevel, BOct, BSemi, BFine, BUnison, BDetune, BSpread, BSync, FmAmount,

    // Sub + noise
    SubLevel, SubShape, SubOct, NoiseLevel, NoiseType,

    // Sample layer
    SmpLevel, SmpMode, SmpRoot, SmpTune, SmpStart, SmpLoop,
    GrPos, GrSize, GrDensity, GrSpray, GrPitchRand, GrReverse,

    // Filter
    FltType, FltCutoff, FltRes, FltDrive, FltKeytrack, FltEnvAmt,

    // Envelopes
    AmpA, AmpD, AmpS, AmpR, AmpVel,
    FltA, FltD, FltS, FltR,
    ModA, ModD, ModS, ModR,
    PenvAmt, PenvDecay,

    // LFOs
    Lfo1Shape, Lfo1Sync, Lfo1Rate, Lfo1Div, Lfo1Retrig,
    Lfo2Shape, Lfo2Sync, Lfo2Rate, Lfo2Div, Lfo2Retrig,

    // Mod matrix (8 slots; slot 8 is the "Movement" slot driven by the Movement macro)
    M1Src, M1Dst, M1Amt, M2Src, M2Dst, M2Amt, M3Src, M3Dst, M3Amt, M4Src, M4Dst, M4Amt,
    M5Src, M5Dst, M5Amt, M6Src, M6Dst, M6Amt, M7Src, M7Dst, M7Amt, M8Src, M8Dst, M8Amt,

    // Macros
    MacroEnergy, MacroTone, MacroSpace, MacroMovement, MacroGrit, MacroLength, MacroPump, MacroTexture,

    // FX: drive
    DrvOn, DrvType, DrvAmt, DrvTone, DrvMix,
    // FX: modulation (chorus / ensemble / flanger / phaser / tape)
    MfxOn, MfxMode, MfxRate, MfxDepth, MfxFeedback, MfxMix,
    // FX: granular
    GfxOn, GfxSize, GfxDensity, GfxPitch, GfxShimmer, GfxSpray, GfxReverse, GfxFreeze, GfxFeedback, GfxMix,
    // FX: delay
    DlyOn, DlyDiv, DlyFeedback, DlyPingPong, DlyTone, DlyMix,
    // FX: reverb
    RevOn, RevSize, RevDecay, RevDamp, RevPredelay, RevMix,
    // FX: pump
    PumpOn, PumpRate, PumpDepth, PumpCurve,
    // FX: squash
    SqOn, SqDepth, SqTime,
    // Output
    OutWidth, OutHp, OutLp, OutTilt, OutMonoBass, PatchLevel,

    // Vibe mode
    VibeOn, VibeKey, VibeScale, VibeLock, VibeChords, VibeVoicing, VibeVoiceLead, VibeOctave,
    PatOn, PatStyle, PatRate, PatSwing, PatGate, PatOctaves, MidiOut,

    // Motion scenes
    SceneBuild, SceneDrop, SceneBreakdown, SceneFill, SceneTapeStop, SceneWashOut, SceneLength, MotionAmount,

    // Appended after v1 layout (append-only: string IDs and order stay stable)
    SmpRoute,
    PatSource,
    MotionPrint,
    VibeJam,
    RevType,
    DlyMode,
    Flt2On, Flt2Type, Flt2Cutoff, Flt2Res, FltRouting, Flt2Follow,
    MorphOn, MorphX, MorphY, Dice, DiceAmount,

    // Prismatic Forge (version hint 2)
    OnStop,
    EngineVersion,
    // PF-062: human feel of the sequencer (non-automatable)
    PatStrum, PatVelJitter, PatTimeJitter, PatTimeShift,
    // AL-04: chord splitter (non-automatable)
    VibeSplit, VibeSplitSub,
    // SQ-05: amp envelope curves (non-automatable)
    AmpACurve, AmpDCurve, AmpRCurve,
    // SQ-03: unison phase modes and detune curves per oscillator (non-automatable)
    APhase, BPhase, ADetuneCurve, BDetuneCurve,
    // SQ-04: SVF morph on the LP12 filter (non-automatable)
    FltMorph,
    // SQ-11: quality modes (non-automatable)
    Quality, QualityOfflineHq,
    // PF-043: modulation slots 9-16 and an invert switch per slot (non-automatable)
    M9Src, M9Dst, M9Amt, M10Src, M10Dst, M10Amt, M11Src, M11Dst, M11Amt, M12Src, M12Dst, M12Amt,
    M13Src, M13Dst, M13Amt, M14Src, M14Dst, M14Amt, M15Src, M15Dst, M15Amt, M16Src, M16Dst, M16Amt,
    M1Inv, M2Inv, M3Inv, M4Inv, M5Inv, M6Inv, M7Inv, M8Inv, M9Inv, M10Inv, M11Inv, M12Inv, M13Inv, M14Inv, M15Inv, M16Inv,
    // PF-047: LFO start phase and smoothing (non-automatable)
    Lfo1Phase, Lfo1Smooth, Lfo2Phase, Lfo2Smooth,
    // PF-044: the keyboard size override (non-automatable)
    ControllerKeys,
    // PF-045: MPE (non-automatable)
    MpeOn, MpeBendRange,
    // Review 2026-10-08 C1: whether chords fit the keyboard (older sets load with it off)
    ControllerZone,
    // SQ-07: Squash per-band amounts, split points and auto gain (non-automatable; defaults keep the old Squash)
    SqLow, SqMid, SqHigh, SqSplitLow, SqSplitHigh, SqAutoGain,
    // SQ-09: Dimension expander (non-automatable; off by default)
    DimOn, DimMix, DimTime, DimRate, DimDepth,
    // SQ-10: transient layer (non-automatable; off by default)
    TrOn, TrType, TrLevel, TrLength, TrTone, TrHp, TrStart,
    // A2: analog life (engine 5; non-automatable; off by default)
    Drift, VoiceVariance, Warmth, UnisonStack,

    Count
};

constexpr int kNumParams = (int) P::Count;
constexpr int kNumModSlots = 16;          // PF-043: 1-8 from the v1 layout, 9-16 appended
constexpr int kMovementSlot = 7;          // slot 8: the Movement macro scales its amount
constexpr int kNumMacros = 8;

constexpr int idx (P p) noexcept { return (int) p; }
constexpr P operator+ (P p, int offset) noexcept { return (P) ((int) p + offset); }

// A modulation slot's parameters (slot 0..15): 1-8 sit in the v1 layout, 9-16 were appended (PF-043).
constexpr P modSrc (int slot) noexcept { return slot < 8 ? P::M1Src + slot * 3 : P::M9Src + (slot - 8) * 3; }
constexpr P modDst (int slot) noexcept { return modSrc (slot) + 1; }
constexpr P modAmt (int slot) noexcept { return modSrc (slot) + 2; }
constexpr P modInv (int slot) noexcept { return P::M1Inv + slot; }
// Any of a slot's parameters (routing colour, morph).
constexpr bool isModParam (P p) noexcept
{
    return (idx (p) >= idx (P::M1Src) && idx (p) <= idx (P::M8Amt)) || (idx (p) >= idx (P::M9Src) && idx (p) <= idx (P::M16Inv));
}

enum class Kind { Float, Int, Bool, Choice };

// Sound + Fx are replaced by patch apply / presets; Performance + Session are left alone.
enum class Scope { Sound, Fx, Performance, Session };

struct ParamSpec
{
    P index {};
    juce::String id;
    juce::String name;
    Kind kind = Kind::Float;
    float min = 0.0f, max = 1.0f, def = 0.0f;
    float skewCentre = 0.0f;   // 0 = linear, otherwise the value shown at normalised 0.5
    juce::String unit;
    juce::StringArray choices;
    juce::String group;        // UI / reroll-lock section: "global","osc","filter","env","mod","macro","fx","vibe","motion","settings"
    Scope scope = Scope::Sound;
    bool automatable = false;  // only the <= 64 performance parameters are host-automatable (Ableton panel limit)
    int versionHint = 1;       // juce::ParameterID version hint: 1 = VibeForge v1 layout, 2 = Prismatic Forge additions

    juce::NormalisableRange<float> range() const;
    float normalise (float real) const;
    float denormalise (float norm) const;
    float clamp (float real) const;
};

const std::vector<ParamSpec>& paramTable();
const ParamSpec& spec (P p);
int findParamIndex (const juce::String& id);   // -1 if unknown

// Host-visible order: automatable performance parameters first (macros at 0..7), then the rest.
const std::vector<P>& hostOrder();
// D7: parameters that are automatable where they already sit in the list (appended after the host order was full of
// older ones; moving them into hostOrder() would renumber the rest). hostOrder() + these stay within Live's 64.
const std::vector<P>& automatableInPlace();
#if ! VF_HEADLESS
juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
#endif

// Shared choice lists (other modules depend on these orders).
namespace choices
{
    const juce::StringArray& tables();          // Analog, Digital, Formant, Metallic, Keys, Growl
    const juce::StringArray& syncDivisions();   // 8 bars ... 1/64
    double divisionInBeats (int index);
    const juce::StringArray& modSources();
    const juce::StringArray& modDestinations();
    const juce::StringArray& keys();
    const juce::StringArray& scales();
    const juce::StringArray& voicings();
    const juce::StringArray& patternStyles();
    const juce::StringArray& patternRates();
    double patternRateInBeats (int index);
    const juce::StringArray& sceneLengths();
    int sceneLengthBars (int index);
    const juce::StringArray& modFxModes();      // Chorus, Ensemble, Flanger, Phaser, Tape
    const juce::StringArray& filterTypes();     // FilterType order
}

enum class ModSrc { Off, Lfo1, Lfo2, ModEnv, FiltEnv, Velocity, ModWheel, Aftertouch, KeyTrack, Random, Count };
// Two-way sources (-1..1): a slot's invert negates them; the one-way ones (0..1) become 1 - x (PF-043).
constexpr bool isBipolar (ModSrc s) noexcept { return s == ModSrc::Lfo1 || s == ModSrc::Lfo2 || s == ModSrc::KeyTrack || s == ModSrc::Random; }
enum class ModDst { Off, Pitch, OscAPos, OscBPos, OscBPitch, Fm, Cutoff, Resonance, Amp, Pan, Noise, Detune, SmpPos, GrainDensity, SubLevel, Count };
enum class FilterType { LP12, LP24, BP, HP, Notch, Ladder, Formant, Comb, Diode, Scream };
enum class FilterRouting { Serial, Parallel };
enum class VoiceMode { Poly, Mono, Legato };
enum class LfoShape { Sine, Triangle, Saw, Square, SampleHold, SmoothRandom };
enum class DriveType { Tube, Fold, Crush, Hard, Tape, Transformer };
enum class ReverbType { Hall, Plate, Room, Spring, Shimmer };
enum class DelayMode { Digital, Tape, Reverse };
enum class ModFxMode { Chorus, Ensemble, Flanger, Phaser, Tape };
// What the host's transport stop does to the sound (the sequencer and Jam always stop).
enum class OnStop { FadeVoices, FadeVoicesClearFx, LetRing };

} // namespace vf
