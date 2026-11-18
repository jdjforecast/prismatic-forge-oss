#pragma once

#include "OfflineRenderer.h"
#include "../ai/PatchGenerator.h"
#include <atomic>

namespace vf
{

// Spectral guards on generated sounds (GEN-04, ENGINE §5.6, docs/gen_v3/generator_rules.json "guards"). Each sound plays
// a short test (its role's notes from generator_rules' render spec) through the offline renderer and is measured; what
// fails is fixed in small steps and measured again. They render: worker threads only.
namespace guards
{
    enum class Guard { Silence, Clip, Mud, Piercing, Transient, KickAttack, SubMono, Count };
    constexpr int kNumGuards = (int) Guard::Count;
    constexpr uint32_t bit (Guard g) noexcept { return 1u << (uint32_t) g; }
    const char* name (Guard g);

    struct Measures
    {
        bool finite = true;
        float noteRmsDb = -100.0f;     // RMS of the loudest 10 ms while the note is held
        float peakDb = -100.0f;        // sample peak, both channels
        float mudDb = -100.0f;         // 200-400 Hz power re the whole spectrum (20 Hz up), mono sum
        float centroidHz = 0.0f;       // spectral centroid, power-weighted over the whole render
        float transientShare = 1.0f;   // energy in the first 25 ms re all of it, from the note-on
        float timeToPeakMs = 0.0f;     // note-on to the first time within 1 dB of the peak
        float sideLowDb = -100.0f;     // side under 120 Hz re mid under 120 Hz (-100: under 1 % of the power is bass)
        // log10 of the attack in seconds (10 % to 90 % of the 1 ms RMS envelope's maximum): the transient guard's.
        float logAttack = -3.0f;
        // Diversity features (GEN-05), with centroidHz: log10 of the onset (10 % to 50 % of that maximum: GEN-07e, a held
        // level's ripple can't move it) and of the decay (the onset's end until it stays 20 dB below the maximum, a gate's
        // gaps aside) in seconds, and the energy-weighted spectral flux (0 = static .. 1).
        float logOnset = -3.0f, logDecay = -2.3f, flux = 0.0f;
    };

    // generator_rules.json's render spec: 48 kHz, velocity 100, the category's notes and note length, an 800 ms tail.
    // The synthesized drums are pitched, so they play at their phrase's pitch (kick C1, snare / clap / perc C2, hat C4).
    RenderSpec testSpec (Role role, double sampleRate = 48000.0);
    Measures measure (const juce::AudioBuffer<float>& audio, const RenderSpec& spec);

    // The guards that apply to a sound (Silence, Clip and SubMono always).
    uint32_t applicable (Role role, const SoundIntent& intent, Character character);
    // The applicable guards these measures fail (Clip: NaN / Inf only; its peak check runs after loudness matching).
    uint32_t failing (const Measures& m, Role role, uint32_t applicable);

    struct Outcome
    {
        uint32_t applicable = 0;
        uint32_t failedBefore = 0;     // before any fix
        uint32_t failedAfter = 0;      // still failing when done
        int renders = 0;
        Measures before, after;        // after: the kept patch, measured at Patch Level 0 dB
        // Silent or broken (NaN / Inf): the generator makes the sound again with another seed.
        bool reject() const noexcept { return (failedAfter & (bit (Guard::Silence) | bit (Guard::Clip))) != 0; }
    };

    // Runs the guards (all but Clip's peak check) on a generated sound and fixes what fails, guard by guard in a few steps
    // (generator_rules' fixes). A fix is kept only when it clears its guard, fails nothing that passed and takes no other
    // failing guard further out; locked sections are left alone. Mono bass goes on (unless locked). A sound playing the
    // sample layer, or a cancelled run, is not checked. Sets sound.guardsFailing and sound.guardPeakDb.
    Outcome run (GeneratedPatch& sound, uint32_t locks, const std::atomic<bool>* cancel = nullptr);

    // Clip, after loudness matching: the test render's peak stays at or below -1 dBFS (lowers Patch Level). Predicted from
    // the guard peak (GeneratedPatch::guardPeakAt) when it was measured under the output's soft clip; renders otherwise,
    // and keeps the last render's peak with its level. Sets the Clip bit in guardsFailing if it cannot get there. Returns
    // how far Patch Level went down (dB).
    float limitPeak (GeneratedPatch& sound, const std::atomic<bool>* cancel = nullptr);

    constexpr float kPeakMaxDb = -1.0f;
}

} // namespace vf
