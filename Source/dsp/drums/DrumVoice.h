#pragma once

#include "../Oscillator.h"
#include <array>
#include <cmath>
#include <cstdint>

namespace vf::drums
{

// Drum-lane rows (same order as vibe::DrumVoice). The clap row is the snare model in clap mode.
enum class Row : uint8_t { Kick, Snare, Clap, ClosedHat, OpenHat, Perc };
constexpr int kRows = 6;

enum class SnareMode : uint8_t { Snare, Clap, Rim };
enum class HatSource : uint8_t { Metallic6, Noise };
enum class PercMode : uint8_t { Bell, Rim, Tom };

// A drum kit's sound (SPEC 11.2; defaults = the schema defaults). Plain data, copied into the
// audio thread. Every "decay" is the T60 of the voice's tail: the time its level falls by 60 dB.
struct KitParams
{
    struct Kick  { float startHz = 180.0f, endHz = 45.0f, pitchDecayMs = 35.0f, bodyDecayMs = 320.0f, drive = 0.4f, click = 0.5f; } kick;
    struct Snare { SnareMode mode = SnareMode::Snare; float toneHz = 195.0f, noiseMix = 0.65f, decayMs = 240.0f, noiseHpHz = 4500.0f; } snare;
    struct Hat   { HatSource source = HatSource::Metallic6; float hpHz = 7500.0f, closedDecayMs = 45.0f, openDecayMs = 350.0f; } hat;
    struct Perc  { PercMode mode = PercMode::Bell; float freqHz = 840.0f, ratio = 2.76f, decayMs = 500.0f; } perc;
};

// The decay a row's tail is set to (ms), for tests and the UI.
float rowDecayMs (const KitParams& k, Row row) noexcept;

// Per-sample multiplier so a level falls 60 dB in `ms` at `sampleRate` (SPEC 10.1: from the rate).
inline float t60Coef (float ms, double sampleRate) noexcept
{
    return (float) std::exp (std::log (0.001) / (std::max (0.1, (double) ms) * 0.001 * sampleRate));
}

// Topology-preserving state-variable filter (stable at high Q; coefficients set per hit).
struct Svf
{
    float g = 0.0f, k = 1.0f, a1 = 0.0f, a2 = 0.0f, a3 = 0.0f, ic1 = 0.0f, ic2 = 0.0f;

    void set (float hz, float q, double sr) noexcept
    {
        g = (float) std::tan (3.14159265358979 * std::min ((double) hz, 0.49 * sr) / sr);
        k = 1.0f / std::max (0.05f, q);
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
    void reset() noexcept { ic1 = ic2 = 0.0f; }

    // Returns band-pass; low / high through the references.
    inline float process (float x, float& low, float& high) noexcept
    {
        const float v3 = x - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        low = v2;
        high = x - k * v1 - v2;
        return v1;
    }
    inline float bandPass (float x) noexcept { float l, h; return process (x, l, h); }
    inline float lowPass (float x) noexcept { float l, h; process (x, l, h); return l; }
    inline float highPass (float x) noexcept { float l, h; process (x, l, h); return h; }
};

// One drum hit (audio thread, no allocation). The models follow SPEC 10.1.
class DrumVoice
{
public:
    void prepare (double sr) noexcept { sampleRate = sr; stop(); }

    void start (Row row, const KitParams& kit, float velocity, uint64_t order, uint32_t seed) noexcept;
    void choke() noexcept;                       // ~3 ms fade (hat choke, same-row retrigger)
    void fade (float ms) noexcept;               // linear fade to silence (transport stop)
    void stop() noexcept { active = false; }

    // Adds up to n samples of the hit into left / right (right may be null: mono).
    void render (float* left, float* right, int n) noexcept;

    bool isActive() const noexcept { return active; }
    Row getRow() const noexcept { return row; }
    uint64_t getOrder() const noexcept { return order; }

private:
    float kick() noexcept;
    float snare (SnareMode mode) noexcept;
    float hat() noexcept;
    float perc() noexcept;
    float rim() noexcept;
    inline float noise() noexcept { return f3Svf.lowPass (rng.bipolar() * noiseScale); }

    double sampleRate = 44100.0;
    bool active = false;
    Row row = Row::Kick;
    uint64_t order = 0;
    float gain = 1.0f;
    float env = 1.0f, envCoef = 1.0f;            // the tail (T60 = the row's decay)
    float env2 = 1.0f, env2Coef = 1.0f;          // a second, faster envelope (snare body, bell index, click)
    float fadeGain = 1.0f, fadeStep = 0.0f;
    int64_t t = 0;                               // samples since the hit

    // oscillators / state
    double phase = 0.0, phase2 = 0.0;
    float pitchEnv = 0.0f, pitchCoef = 1.0f;
    float f0 = 0.0f, f1 = 0.0f, drive = 0.0f, click = 0.0f;
    float dcX = 0.0f, dcY = 0.0f, dcR = 0.999f;
    float noiseMix = 0.0f;
    SnareMode snareMode = SnareMode::Snare;
    PercMode percMode = PercMode::Bell;
    HatSource hatSource = HatSource::Metallic6;
    std::array<double, 6> hatPhase {};
    std::array<float, 6> hatInc {};
    int burst = 0;
    float noiseScale = 1.0f;                     // white noise: same level per Hz at any sample rate
    Svf f1Svf, f2Svf, f3Svf;                     // f3: 16 kHz low-pass on noise paths (no ultrasonic energy)
    FastRandom rng;
};

} // namespace vf::drums
