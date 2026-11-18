#pragma once

#include "PromptParser.h"
#include "../params/Patch.h"
#include <cmath>
#include <functional>
#include <limits>
#include <random>

namespace vf
{

// Section locks: locked sections keep the current patch's values on generate / reroll.
enum LockBits : uint32_t { LockOsc = 1, LockFilter = 2, LockEnv = 4, LockMod = 8, LockFx = 16 };

struct GeneratedPatch;

struct GenerateOptions
{
    float mutate = 0.35f;         // how far variations stray (0..1)
    uint32_t seed = 1;            // reroll counter / prompt hash
    bool reroll = false;          // Reroll: even variation A strays a little from the most likely sound
    uint32_t locks = 0;           // LockBits
    const Patch* current = nullptr;
    // Called on every sound made (index = its place in the result), before the next one is made; it may change the sound
    // (GEN-04 guards). False rejects it (silent or broken): the sound is made again with another seed, at most 3 times,
    // and the last try is kept.
    std::function<bool (GeneratedPatch&, int index)> check;
    // Optional executor: runs job (0 .. count-1), possibly on several threads, and returns when all are done. Given, the
    // variations of a single-sound prompt are checked in parallel (check must then be thread-safe).
    std::function<void (int count, const std::function<void (int)>& job)> parallel;
    bool finish = true;           // A3: add the role's finishing chain (off only for A / B comparisons)
    // B3: a judge scores sounds against the prompt (the AI pack's CLAP, ai/PromptMatch): it sets match, and the diversity
    // features from its own render, on every sound it is given. Given, a single-sound prompt makes generator::kCandidates
    // sounds before the guards (6 direct, 2 of each other character; the first of each the sound made without a judge):
    // A is the best match of all, B / C / D the best darker / aggressive / experimental one that passes the diversity rule
    // (else today's sound for that chip). Without it the generator is unchanged, bit for bit.
    std::function<void (std::vector<GeneratedPatch>& sounds)> judge;
};

struct GeneratedPatch
{
    Patch patch;
    juce::String name;            // "Icy Ambient Pad"
    juce::String label;           // chip label: "A" or the role for multi-sound prompts
    juce::String summary;         // "Pad · Ambient · cold, spacey"
    SoundIntent intent;
    Role role = Role::Pad;
    Genre genre = Genre::Generic;
    uint32_t seed = 0;
    Character character = Character::Direct;   // B darker, C aggressive, D experimental (GEN-03)
    // Spectral guards (GEN-04, render/Guards): the guards still failing after their fixes, and the guard render's peak at
    // Patch Level guardPeakLevelDb (NaN: not checked). Under the output's soft clip it moves with the level exactly.
    uint32_t guardsFailing = 0;
    float guardPeakDb = std::numeric_limits<float>::quiet_NaN();
    float guardPeakLevelDb = 0.0f;
    // The guard render's peak at the given Patch Level, when it can be told without rendering (NaN otherwise).
    float guardPeakAt (float level) const noexcept
    {
        constexpr float softClipDb = -0.92f;
        const float peak = guardPeakDb + (level - guardPeakLevelDb);
        return std::isfinite (guardPeakDb) && guardPeakDb < softClipDb - 0.05f && peak < softClipDb - 0.05f
                 ? peak : std::numeric_limits<float>::quiet_NaN();
    }
    // Diversity features from the guard render (GEN-05): log10 onset s (GEN-07e; the attack before), log2 centroid Hz,
    // spectral flux, log10 decay s
    // (NaN: not measured).
    std::array<float, 4> features { std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN(),
                                    std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN() };
    // B3: CLAP prompt match, the cosine of this sound's audio embedding (its guard test render) and the prompt's text
    // embedding, -1..1 (NaN: not judged - no AI pack, a tweak). AiService sets it on the sound as delivered.
    float match = std::numeric_limits<float>::quiet_NaN();
};

namespace generator
{
    // Single-sound prompts give 4 variations: A the most likely sound, B darker, C aggressive, D experimental
    // (named characters, GEN-03; D is also the wild card).
    // Multi-sound / kit prompts give one patch per requested sound (padded to 4 with alternates for 2).
    std::vector<GeneratedPatch> generate (const ParsedPrompt& prompt, const GenerateOptions& options);

    GeneratedPatch makeOne (const SoundIntent& intent, Role role, Genre genre, uint32_t seed,
                            float jitter, float variety, bool wild, const GenerateOptions& options,
                            Character character = Character::Direct);

    // Relative change of the current sound along one dimension ("make it darker", "more space").
    Patch tweak (const Patch& current, Dim dim, float direction, float amount, Role roleHint = Role::Lead);

    // Maps dimension targets (with weights) onto a patch, relative to its current values.
    void applyDimensions (Patch& p, const std::array<float, kNumDims>& dim, const std::array<float, kNumDims>& weight, Role role);

    // Distance of two sounds in the diversity feature space (z-scores; NaN when either was not measured), and
    // generator_rules' limits for variations: at least kMinDistance apart, at most kMaxDistanceFromA from A (GEN-05).
    // GEN-07b re-derived the latter on the GEN-07 render and kept it (VibeForgeSQ gen_ab_diversity_far_limit); so did
    // GEN-07c after its decay fix and refreshed z-scores (2.43, 90 % interval 2.25-2.61). GEN-07d derived the former from
    // replays of the same patch (gen_ab_diversity_close_limit 1.07, 0.86-1.37) and kept 0.35: attack and decay jump between
    // replays, so that row measures their instability (tools/SQ.cpp). GEN-07e made onset and decay hold still on a replay
    // and re-derived it: 0.411, 90 % interval 0.370-0.464, which leaves out 0.35, so the limit moved to 0.41 (once gate
    // gaps stopped ending the decay: 0.411, 0.373-0.472); the far limit stays (2.41, 2.23-2.60).
    float featureDistance (const GeneratedPatch& a, const GeneratedPatch& b);
    constexpr float kMinDistance = 0.41f, kMaxDistanceFromA = 2.5f;

    // B3 (GenerateOptions::judge): candidates per character (direct, darker, aggressive, experimental).
    constexpr std::array<int, 4> kCandidatesPer { 6, 2, 2, 2 };
    constexpr int kCandidates = 12;

    void applyLocks (Patch& generated, const Patch& current, uint32_t locks);
    bool isLocked (P id, uint32_t locks);         // the parameter's section is locked (LockBits)

    juce::String makeName (const SoundIntent& intent, Role role, Genre genre,
                           const std::array<float, kNumDims>& dim, const std::array<float, kNumDims>& weight, std::mt19937& rng);
}

} // namespace vf
