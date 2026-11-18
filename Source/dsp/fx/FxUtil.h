#pragma once

#include "../Filter.h"
#include <algorithm>
#include <array>
#include <vector>
#include <cmath>

namespace vf
{

// Fractional delay line (power-of-two circular buffer, allocated in prepare()).
class DelayLine
{
public:
    void prepare (int maxDelaySamples)
    {
        int size = 1;
        while (size < maxDelaySamples + 4)
            size <<= 1;
        buffer.assign ((size_t) size, 0.0f);
        mask = size - 1;
        write = 0;
    }

    void clear() noexcept { std::fill (buffer.begin(), buffer.end(), 0.0f); }

    inline void push (float x) noexcept
    {
        buffer[(size_t) write] = x;
        write = (write + 1) & mask;
    }

    // delay in samples (>= 1), linear interpolation; valid after push() of the current sample.
    inline float read (float delay) const noexcept
    {
        const float d = std::fmax (1.0f, std::fmin (delay, (float) (mask - 2)));
        const int di = (int) d;
        const float frac = d - (float) di;
        const float a = buffer[(size_t) ((write - di) & mask)];
        const float b = buffer[(size_t) ((write - di - 1) & mask)];
        return a + frac * (b - a);
    }

    inline float readInt (int delay) const noexcept { return buffer[(size_t) ((write - delay) & mask)]; }

    int capacity() const noexcept { return mask - 2; }

private:
    std::vector<float> buffer { 0.0f, 0.0f, 0.0f, 0.0f };
    int mask = 3;
    int write = 0;
};

struct OnePole
{
    float z = 0.0f, a = 1.0f;
    void setCutoff (float hz, double sr) noexcept { a = 1.0f - std::exp (-6.2831853f * hz / (float) sr); }
    inline float lp (float x) noexcept { z += a * (x - z); return z; }
    inline float hp (float x) noexcept { return x - lp (x); }
    void reset() noexcept { z = 0.0f; }
};

// Ramps a 0..1 enable gain so switching effects on/off never clicks.
struct EnableRamp
{
    float value = 0.0f, step = 0.001f;
    void prepare (double sr) noexcept { step = (float) (1.0 / (0.012 * sr)); }
    // Returns true if the effect needs processing this block.
    bool update (bool on, int n, float& startGain, float& endGain) noexcept
    {
        startGain = value;
        const float target = on ? 1.0f : 0.0f;
        const float delta = step * (float) n;
        value = value < target ? std::fmin (target, value + delta) : std::fmax (target, value - delta);
        endGain = value;
        return startGain > 0.0f || endGain > 0.0f;
    }
    bool justEnabled (bool on) const noexcept { return on && value <= 0.0f; }
    // Jumps to the end of the ramp: a sound that is already loaded, when nothing is playing yet.
    void settle (bool on) noexcept { value = on ? 1.0f : 0.0f; }
};

// Linear TPT state-variable filter (no soft limit, unlike Svf): for crossovers, which must stay linear at any level.
struct LinearSvf
{
    float ic1 = 0.0f, ic2 = 0.0f, a1 = 1.0f, a2 = 0.0f, a3 = 0.0f, k = 1.41421356f;

    void set (float g, float damping) noexcept
    {
        k = damping;
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
    void reset() noexcept { ic1 = ic2 = 0.0f; }

    struct Out { float lp, hp; };
    inline Out tick (float v0) noexcept
    {
        const float v3 = v0 - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        return { v2, v0 - k * v1 - v2 };
    }
};

// Steep 120 Hz high-pass (SQ-06, engine 2): 8th-order inverse Chebyshev (Chebyshev II), at least 50 dB down
// everywhere below 120 Hz, flat above (-3 dB at ~161 Hz, -0.04 dB at 200 Hz). Engine 1's two Butterworth sections at
// 120 Hz take only 7.7 dB off a 110 Hz chord root. Double precision: poles within 0.1 % of the unit circle at 192 kHz.
struct MonoBassFilter
{
    static constexpr int kOrder = 8;

    // stopHz / stopDb: the stopband edge and depth (at least stopDb down everywhere below stopHz).
    void prepare (double sr, double stopHz = 120.0, double stopDb = 50.0) noexcept
    {
        constexpr double pi = 3.14159265358979323846;
        const double k = 2.0 * sr, kk = k * k;
        const double w0 = k * std::tan (pi * stopHz / sr);                          // prewarped stopband edge
        const double mu = std::asinh (std::sqrt (std::pow (10.0, stopDb / 10.0) - 1.0)) / kOrder;
        // Low-pass prototype with its stopband edge at 1 rad/s, moved to a high-pass by s -> w0 / s: each pole pair
        // becomes w0 (-sinh(mu) sin(t) +- j cosh(mu) cos(t)), each zero pair +-j w0 cos(t). Bilinear transform per
        // section, unity gain at Nyquist. Lowest-Q section first.
        for (int i = 0; i < kOrder / 2; ++i)
        {
            const double t = pi * (double) (kOrder - 1 - 2 * i) / (2.0 * kOrder);
            const double re = w0 * std::sinh (mu) * std::sin (t), im = w0 * std::cosh (mu) * std::cos (t);
            const double c1 = 2.0 * re, c0 = re * re + im * im, z0 = w0 * w0 * std::cos (t) * std::cos (t);
            const double a0 = kk + c1 * k + c0;
            auto& s = sections[(size_t) i];
            s.b0 = s.b2 = (kk + z0) / a0;
            s.b1 = 2.0 * (z0 - kk) / a0;
            s.a1 = 2.0 * (c0 - kk) / a0;
            s.a2 = (kk - c1 * k + c0) / a0;
        }
        reset();
    }

    void reset() noexcept { for (auto& s : sections) s.z1 = s.z2 = 0.0; }

    inline float tick (float in) noexcept
    {
        double x = in;
        for (auto& s : sections)
        {
            const double y = s.b0 * x + s.z1;
            s.z1 = s.b1 * x - s.a1 * y + s.z2;
            s.z2 = s.b2 * x - s.a2 * y;
            x = y;
        }
        return (float) x;
    }

    struct Section { double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0, z1 = 0.0, z2 = 0.0; };
    std::array<Section, kOrder / 2> sections {};
};

// Sub mono protection (SQ-06, engine 2), effects: a steep high-pass (Chebyshev II, 60 dB below 120 Hz, -3 dB at
// ~180 Hz) on an effect's wet signal, the same filter on both channels, before the mix. The dry signal is untouched (no crossover, no phase turn), so below 120 Hz the
// effect adds nothing: no widened, smeared or echoed bass. Filtering both sides alike keeps the wet's stereo image
// (a ping-pong echo lands exactly on its side). At 100 % wet a reverb or granular cloud has no bass, like a
// high-passed return. The filter sits inside the wet path, so the effect's own fade takes its memory out with it.
struct WetHighPass
{
    // 60 dB (-3 dB at ~180 Hz): a loud, distorted reverb or echo can carry more bass than the dry sound it follows.
    void prepare (double sr) noexcept { for (auto& f : hp) f.prepare (sr, 120.0, 60.0); }
    void reset() noexcept { for (auto& f : hp) f.reset(); }
    inline float apply (int c, float wet) noexcept { return hp[c].tick (wet); }

    MonoBassFilter hp[2];
};

// Sub mono protection (SQ-06, engine 2), voices: Mono bass takes the side below 120 Hz out of the voice bus, before
// the time-based effects, so it never turns their image. The mid passes sample for sample (kicks and 808s keep
// their shape). The cost: dry voice panning (unison spread, pan modulation) between ~150 and 400 Hz turns in the
// image; that content is diffuse or rare (SQ info rows mono_bass_image_*). The filter runs all the time, so
// switching Mono bass crossfades (10 ms) from a warm filter.
class MonoBassStage
{
public:
    void prepare (double sr) noexcept
    {
        sampleRate = sr;
        side.prepare (sr);
        reset();
    }
    void reset() noexcept { side.reset(); amount = -1.0f; }

    void process (float* left, float* right, int n, bool on) noexcept
    {
        const float target = on ? 1.0f : 0.0f;
        if (amount < 0.0f) amount = target;
        const float step = 1.0f / (0.01f * (float) sampleRate);
        for (int i = 0; i < n; ++i)
        {
            const float m = 0.5f * (left[i] + right[i]), s = 0.5f * (left[i] - right[i]);
            const float filtered = side.tick (s);
            amount = amount < target ? std::fmin (target, amount + step) : std::fmax (target, amount - step);
            const float so = s + amount * (filtered - s);
            left[i] = m + so;
            right[i] = m - so;
        }
    }

private:
    MonoBassFilter side;
    double sampleRate = 44100.0;
    float amount = -1.0f;
};

inline float dbToGain (float db) noexcept { return std::pow (10.0f, db * 0.05f); }
inline float gainToDb (float g) noexcept { return 20.0f * std::log10 (std::fmax (g, 1.0e-9f)); }

} // namespace vf
