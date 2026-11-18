#pragma once

#include "../ai/SoundIntent.h"
#include "../dsp/SampleData.h"
#include "../params/Patch.h"
#include <atomic>
#include <functional>

namespace vf
{

struct RenderNote
{
    double start = 0.0, length = 0.5;   // seconds
    int note = 60;
    float velocity = 0.9f;
};

struct RenderSpec
{
    double sampleRate = 44100.0;
    double seconds = 1.0;
    double bpm = 120.0;
    bool fx = true;
    std::vector<RenderNote> notes;
    const std::atomic<bool>* cancel = nullptr;   // worker jobs: stop early (partial buffer) when set
    uint32_t seed = 0;                            // voice randomness (phases, unison); 0 = the default
};

// Deterministic offline rendering of a patch through the same engine + FX as the plugin
// (macros applied, 64-sample sub-blocks). Allocates freely: worker threads only.
namespace offline
{
    juce::AudioBuffer<float> render (const Patch& patch, const RenderSpec& spec, const SampleData* sample = nullptr);

    // Like render(), with automation: called every 64-sample block with the time (0..1 of the
    // render) to adjust the (pre-macro) patch and a global pitch offset in semitones.
    using Automation = std::function<void (float progress, Patch& patch, float& pitchSemis)>;
    juce::AudioBuffer<float> render (const Patch& patch, const RenderSpec& spec, const Automation& automation,
                                     const SampleData* sample = nullptr);

    // A short phrase that suits the role (bass note, chord for pads/keys, drum hit at its pitch).
    RenderSpec phraseFor (Role role, double sampleRate = 44100.0);

    // Momentary loudness (LUFS-style: K-weighted, maximum 400 ms window) of a rendered buffer.
    float loudnessDb (const juce::AudioBuffer<float>& buffer, double sampleRate = 44100.0);
    float peakDb (const juce::AudioBuffer<float>& buffer);
    constexpr float kTargetLoudness = -18.0f;    // every generated / imported sound lands here
    constexpr float kPeakCeilingDb = -3.0f;      // unless its peak would pass this

    // Sets PatchLevel so the patch's role phrase reaches the target (peak-limited). Returns the loudness at Patch Level
    // 0 dB; peakAtUnity: the phrase's peak there.
    float matchLoudness (Patch& patch, Role role, float targetDb = kTargetLoudness, float* peakAtUnity = nullptr);
}

} // namespace vf
