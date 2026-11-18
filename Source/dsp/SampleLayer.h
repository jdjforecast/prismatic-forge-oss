#pragma once

#include "SampleData.h"
#include "Oscillator.h"
#include <array>

namespace vf
{

// Per-voice reader for the shared sample: pitched sampler or granular cloud.
class SampleLayer
{
public:
    struct Settings
    {
        bool granular = false;
        double pitchRatio = 1.0;     // playback speed relative to the sample's native rate at root
        float start = 0.0f;          // sampler start 0..1
        bool loop = false;
        float grainPos = 0.3f;       // 0..1 (already modulated)
        float grainSizeMs = 80.0f;
        float grainDensity = 20.0f;  // grains per second (already modulated)
        float spray = 0.1f;
        float pitchRand = 0.0f;      // semitones
        float reverse = 0.0f;        // probability
    };

    void prepare (double sr) noexcept { sampleRate = sr; }

    void start (const SampleData* data, const Settings& s, uint32_t seed) noexcept;

    // Adds into left/right. gainStart/gainEnd ramp the layer level across the chunk.
    void render (const SampleData* data, const Settings& s, float* left, float* right, int n,
                 float gainStart, float gainEnd) noexcept;

    // False once a one-shot sampler playback has passed the end (granular and loops keep sounding).
    bool isSounding() const noexcept { return ! finished; }

private:
    struct Grain
    {
        bool active = false;
        double pos = 0.0, step = 1.0;
        int age = 0, length = 1;
        float panL = 0.707f, panR = 0.707f;
    };

    void spawnGrain (const SampleData& data, const Settings& s) noexcept;

    static constexpr int kMaxGrains = 24;
    double sampleRate = 44100.0;
    double playPos = 0.0;
    bool finished = false;
    double samplesToNextGrain = 0.0;
    std::array<Grain, kMaxGrains> grains {};
    FastRandom rng;
};

} // namespace vf
