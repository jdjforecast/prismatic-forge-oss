#pragma once

#include "Filter.h"
#include "Oscillator.h"
#include "SampleData.h"
#include "../params/Patch.h"
#include <array>
#include <cmath>

namespace vf
{

// Transient layer (SQ-10): a short attack added to every note - a click, a noise burst, a metallic tick, an organ-pipe
// chiff, or the first 10-50 ms of the loaded sample - with its own decay, tone and high-pass. It is added after the amp
// envelope (a slow attack does not hide it) and starts on the note's first audible sample: when the voice runs
// oversampled, after the same 3-4 samples its half-band filters delay the body. Real-time safe; no allocation.
class TransientLayer
{
public:
    enum class Type { Click, NoiseBurst, MetalTick, Chiff, Sample };

    void prepare (double sr) noexcept { sampleRate = sr; }

    // At the note's start. noteHz: the chiff's band follows the note. delaySamples: the body's oversampling delay.
    void start (const Patch& p, const SampleData* sample, double noteHz, uint32_t seed, int delaySamples) noexcept
    {
        remaining = 0;
        if (! p.on (P::TrOn))
            return;
        type = (Type) std::clamp (p.choice (P::TrType), 0, 4);
        src = type == Type::Sample ? sample : nullptr;
        if (type == Type::Sample && (src == nullptr || src->length() < 2))
            return;                                            // no sample loaded: nothing to play
        const float ms = type == Type::Sample ? std::clamp (p[P::TrLength], 10.0f, 50.0f) : std::clamp (p[P::TrLength], 5.0f, 50.0f);
        length = std::max (8, (int) std::lround (ms * 0.001f * (float) sampleRate));
        fadeLen = std::max (2, std::min (length / 4, (int) std::lround (0.001 * sampleRate)));
        delay = std::max (0, delaySamples);
        remaining = length + delay;
        pos = 0;
        level = std::clamp (p[P::TrLevel], 0.0f, 1.0f);
        groupGain = 1.0f;
        decay = std::exp (-5.0f / (float) length);             // -43 dB by the end, then a 1 ms fade to silence
        env = 1.0f;
        fade = 1.0f;
        fadeStep = 0.0f;
        rng = FastRandom (seed ^ 0x51ed270bu);

        const float tone = std::clamp (p[P::TrTone], 0.0f, 1.0f);
        const float nyq = 0.45f * (float) sampleRate;
        for (auto& h : hp)
        {
            h.set (prewarp (std::clamp (p[P::TrHp], 20.0f, 2000.0f), sampleRate), 1.41421356f);
            h.reset();
        }
        switch (type)
        {
            case Type::Click:
                inc[0] = std::fmin (nyq, 1500.0f * std::exp2 (2.5f * tone)) / (float) sampleRate;   // 1.5-8.5 kHz
                phase[0] = 0.0f;
                break;
            case Type::NoiseBurst:
                lpA = 1.0f - std::exp (-6.2831853f * std::fmin (nyq, 2000.0f * std::exp2 (3.2f * tone)) / (float) sampleRate);
                lpZ = 0.0f;
                break;
            case Type::MetalTick:
            {
                static constexpr float ratios[6] { 1.0f, 1.483f, 1.618f, 2.139f, 2.472f, 3.031f };   // inharmonic, cymbal-like
                const float base = 700.0f * std::exp2 (2.0f * tone);
                for (size_t k = 0; k < 6; ++k)
                {
                    inc[k] = std::fmin (nyq, base * ratios[k]) / (float) sampleRate;
                    phase[k] = 0.5f + 0.5f * rng.bipolar();      // per voice: a chord's ticks do not add up in phase (review I2)
                }
                break;
            }
            case Type::Chiff:
                band.set (prewarp ((float) std::fmin ((double) nyq, noteHz * (1.0 + 3.0 * tone)), sampleRate), 0.25f);   // Q 4
                band.reset();
                break;
            case Type::Sample:
                readPos = std::clamp (p[P::TrStart], 0.0f, 1.0f) * (double) (src->length() - 2);
                readInc = src->sampleRate / sampleRate;
                break;
        }
    }

    bool isSounding() const noexcept { return remaining > 0; }

    // k notes started on this same sample (a chord): their Click and Sample attacks are the same waveform and add up in
    // phase, so each plays at 1 / k - a chord's click sounds like one note's; Metal ticks (random phases) at 1 / sqrt k;
    // noise and chiff are already different per note (review 2026-10-13 I2).
    void setGroupSize (int k) noexcept
    {
        const float n = (float) std::max (1, k);
        groupGain = type == Type::Click || type == Type::Sample ? 1.0f / n : type == Type::MetalTick ? 1.0f / std::sqrt (n) : 1.0f;
    }

    // A stolen or stopped voice: the layer fades out over `samples` instead of stopping dead.
    void fadeOut (int samples) noexcept
    {
        if (remaining > 0)
            fadeStep = std::fmax (fadeStep, 1.0f / (float) std::max (1, samples));
    }
    void stop() noexcept { remaining = 0; }

    // Adds into left / right (host rate). gainL / gainR: the voice's velocity, amp modulation and pan. current: the sample
    // loaded now - a Sample attack stops if it is no longer the one it started with (the old one may already be freed;
    // only the pointers are compared, review 2026-10-13 C2).
    void render (float* left, float* right, int n, float gainL, float gainR, const SampleData* current) noexcept
    {
        if (type == Type::Sample && current != src)
        {
            remaining = 0;
            return;
        }
        for (int i = 0; i < n && remaining > 0; ++i, --remaining)
        {
            if (delay > 0)
            {
                --delay;
                continue;
            }
            float xl = 0.0f, xr = 0.0f;
            switch (type)
            {
                case Type::Click:
                    xl = std::cos (6.2831853f * phase[0]);          // starts at full scale: the click is the edge
                    phase[0] += inc[0];
                    if (phase[0] >= 1.0f) phase[0] -= 1.0f;
                    xr = xl;
                    break;
                case Type::NoiseBurst:
                    lpZ += lpA * (rng.bipolar() - lpZ);
                    xl = xr = 1.5f * lpZ;
                    break;
                case Type::MetalTick:
                    for (size_t k = 0; k < 6; ++k)
                    {
                        xl += phase[k] < 0.5f ? 0.17f : -0.17f;      // square partials: a bright, metallic ring
                        phase[k] += inc[k];
                        if (phase[k] >= 1.0f) phase[k] -= 1.0f;
                    }
                    xr = xl;
                    break;
                case Type::Chiff:
                    xl = xr = 3.0f * band.tick (rng.bipolar()).bp;
                    break;
                case Type::Sample:
                {
                    const float fadeIn = std::fmin (1.0f, (float) (pos + 1) / 8.0f);   // a cut into a waveform: no step
                    xl = src->read (0, readPos) * fadeIn;
                    xr = src->channels() > 1 ? src->read (1, readPos) * fadeIn : xl;
                    readPos += readInc;
                    break;
                }
            }
            const int rest = length - pos;                    // samples left in the layer
            const float tail = rest < fadeLen ? (float) rest / (float) fadeLen : 1.0f;
            const float g = level * groupGain * env * tail * fade;
            left[i] += hp[0].tick (xl).hp * g * gainL;
            right[i] += hp[1].tick (xr).hp * g * gainR;
            env *= decay;
            ++pos;
            if (fadeStep > 0.0f && (fade -= fadeStep) <= 0.0f)
            {
                remaining = 1;                                    // the loop's --remaining ends it
                fade = 0.0f;
            }
        }
    }

private:
    double sampleRate = 44100.0;
    Type type = Type::Click;
    const SampleData* src = nullptr;
    int length = 0, fadeLen = 1, delay = 0, remaining = 0, pos = 0;
    float level = 0.0f, groupGain = 1.0f, env = 1.0f, decay = 1.0f, fade = 1.0f, fadeStep = 0.0f;
    std::array<float, 6> phase {}, inc {};
    float lpA = 1.0f, lpZ = 0.0f;
    Svf band;
    std::array<Svf, 2> hp;
    double readPos = 0.0, readInc = 1.0;
    FastRandom rng;
};

} // namespace vf
