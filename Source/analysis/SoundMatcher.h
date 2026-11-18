#pragma once

#include "AudioFeatures.h"
#include "../ai/SoundIntent.h"
#include "../params/Patch.h"
#include "../render/OfflineRenderer.h"
#include <atomic>
#include <functional>
#include <optional>

namespace vf
{

struct MatchOptions
{
    double timeBudgetSeconds = 12.0;
    int maxEvaluations = 8000;
    int threads = 0;                 // 0 = hardware threads - 2 (min 1)
    uint32_t seed = 1;
    bool forceTimbreMode = false;    // phrases / previews (library import)
    int roleHint = -1;               // Role index from metadata (e.g. a preview's category code), -1 = guess
    std::optional<Patch> seedPatch;  // C2: the sound -> patch network's guess, searched as one more start
    bool useNetwork = true;          // C2: without a seedPatch, ask the AI pack's network for one (nothing without the pack)
};

struct MatchProgress
{
    int generation = 0;
    int evaluations = 0;
    float matchPercent = 0.0f;
    float elapsedSeconds = 0.0f;
};

struct MatchResult
{
    Patch patch;
    AudioFeatures target;
    Role role = Role::Lead;
    float distance = 1.0e9f;
    float matchPercent = 0.0f;
    int evaluations = 0;
    bool timbreMode = false;
    bool cancelled = false;
    juce::String description;        // "A#1 (58 Hz) · pitched · pluck-like · bright"
};

// Finds synth settings that imitate a recorded sound: heuristic first guess, then a separable
// CMA-ES over ~22 parameters with multi-start (table / filter families), candidates rendered in
// parallel through the real engine (no time-based FX) and scored on perceptual features.
namespace matcher
{
    MatchResult match (const juce::AudioBuffer<float>& audio, double sampleRate, const MatchOptions& options,
                       std::function<void (const MatchProgress&)> progress = {}, const std::atomic<bool>* cancel = nullptr);

    Role guessRole (const AudioFeatures& f);
    Patch initialGuess (const AudioFeatures& f, Role role);
    RenderSpec renderSpecFor (const AudioFeatures& f, bool timbreMode);
    // Octaves are ambiguous from the spectrum alone (a sub-oscillator under a bass, an octave layer
    // over a lead): each detected note is rendered with the starting patch at its octave and the one
    // above (single notes also below) and the closer match to that part of the sample wins.
    RenderSpec fitOctaves (const juce::AudioBuffer<float>& audio, double sampleRate, const AudioFeatures& target,
                           RenderSpec spec, const Patch& guess, bool timbreMode);
    float score (const AudioFeatures& target, const Patch& candidate, const RenderSpec& spec, bool timbreMode);
    juce::String describe (const AudioFeatures& f, Role role);
    // Distance -> 0..100. The two distances have different scales.
    float distanceToPercent (float distance, bool timbreMode = false) noexcept;

    // The similarity shown to the user, calibrated (review I6): the patch is rendered at the
    // sample's own rate (like the target) and its distance is measured above its own
    // render-to-render variation (random phases, unison drift), so an exact patch reads ~100 %.
    float similarityPercent (const AudioFeatures& target, const Patch& patch, RenderSpec spec, bool timbreMode,
                             double renderRate, float* distanceOut = nullptr);
    // "close" (>= 80), "similar" (>= 55) or "loose".
    const char* similarityBand (float percent) noexcept;

    // C2: the search space as the network sees it - the matcher's continuous dimensions, each normalised 0..1 (log where
    // the matcher searches in log), and the discrete choices it predicts (oscillator A's table, the filter type).
    int searchDimensions();
    std::vector<float> toSearchVector (const Patch& p);
    Patch fromSearchVector (const Patch& base, const std::vector<float>& x);
    // Matching renders leave out time-based / rhythmic effects (faster, deterministic).
    void stripTimeFx (Patch& p);
}

} // namespace vf
