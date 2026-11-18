#pragma once

#include "FxUtil.h"
#include "../Oscillator.h"
#include "../../params/Patch.h"
#include <array>

namespace vf
{

// Granular cloud over the synth output: 4 s stereo buffer, pitch / shimmer / reverse / spray,
// freeze (stops recording) and feedback.
class GranularFx
{
public:
    void prepare (double sr, int)
    {
        sampleRate = sr;
        bufferLen = (int) (4.0 * sr);
        buf[0].assign ((size_t) bufferLen, 0.0f);
        buf[1].assign ((size_t) bufferLen, 0.0f);
        ramp.prepare (sr);
        wetHp.prepare (sr);
        reset();
    }

    void reset()
    {
        std::fill (buf[0].begin(), buf[0].end(), 0.0f);
        std::fill (buf[1].begin(), buf[1].end(), 0.0f);
        writePos = 0;
        samplesToNext = 0.0;
        wetHp.reset();
        for (auto& g : grains) g.active = false;
        fbL = fbR = 0.0f;
    }

    void settle (const Patch& p) noexcept { ramp.settle (p.on (P::GfxOn)); }

    void process (float* left, float* right, int n, const Patch& p) noexcept
    {
        float g0, g1;
        const bool on = p.on (P::GfxOn);
        if (ramp.justEnabled (on)) reset();
        if (! ramp.update (on, n, g0, g1))
            return;
        const bool cleanLowEnd = engineVersion (p) >= 2;

        const bool freeze = p.on (P::GfxFreeze);
        const float mix = p[P::GfxMix];
        const float fb = p[P::GfxFeedback];
        const float density = p[P::GfxDensity];
        const float sizeMs = p[P::GfxSize];
        const double interval = sampleRate / std::fmax (0.5f, density);
        const float overlap = density * sizeMs * 0.001f;
        const float norm = 1.2f / std::sqrt (std::fmax (1.0f, overlap));
        const float gStep = (g1 - g0) / (float) n;

        for (int i = 0; i < n; ++i)
        {
            if (! freeze)
            {
                buf[0][(size_t) writePos] = left[i] + fbL * fb;
                buf[1][(size_t) writePos] = right[i] + fbR * fb;
                writePos = (writePos + 1) % bufferLen;
            }

            samplesToNext -= 1.0;
            if (samplesToNext <= 0.0)
            {
                spawn (p, sizeMs);
                samplesToNext += interval * (0.7 + 0.6 * rng.uniform());
            }

            float wl = 0.0f, wr = 0.0f;
            for (auto& g : grains)
            {
                if (! g.active) continue;
                const float w = 0.5f - 0.5f * std::cos (6.2831853f * (float) g.age / (float) g.length);
                const float sl = readBuf (0, g.pos), sr = readBuf (1, g.pos);
                wl += (sl * g.panL) * w;
                wr += (sr * g.panR) * w;
                g.pos += g.step;
                if (g.pos < 0.0) g.pos += bufferLen;
                if (g.pos >= bufferLen) g.pos -= bufferLen;
                if (++g.age >= g.length) g.active = false;
            }
            wl *= norm;
            wr *= norm;
            fbL = fastTanhLocal (wl);
            fbR = fastTanhLocal (wr);
            if (cleanLowEnd) { wl = wetHp.apply (0, wl); wr = wetHp.apply (1, wr); }   // after the feedback tap

            const float m = mix * (g0 + gStep * (float) i);
            left[i] = left[i] * (1.0f - m) + wl * m;
            right[i] = right[i] * (1.0f - m) + wr * m;
        }
    }

private:
    struct Grain
    {
        bool active = false;
        double pos = 0.0, step = 1.0;
        int age = 0, length = 1;
        float panL = 0.7f, panR = 0.7f;
    };

    static float fastTanhLocal (float x) noexcept { const float x2 = x * x; return x > 3.f ? 1.f : (x < -3.f ? -1.f : x * (27.f + x2) / (27.f + 9.f * x2)); }

    float readBuf (int ch, double pos) const noexcept
    {
        const int i = (int) pos;
        const int j = (i + 1) % bufferLen;
        const float t = (float) (pos - i);
        const auto& b = buf[(size_t) ch];
        return b[(size_t) i] + t * (b[(size_t) j] - b[(size_t) i]);
    }

    void spawn (const Patch& p, float sizeMs) noexcept
    {
        Grain* slot = nullptr;
        for (auto& g : grains)
            if (! g.active) { slot = &g; break; }
        if (slot == nullptr) return;

        double semis = (double) p[P::GfxPitch];
        if (rng.uniform() < p[P::GfxShimmer]) semis += 12.0;
        const bool reversed = rng.uniform() < p[P::GfxReverse];
        const double ratio = std::exp2 (semis / 12.0);

        slot->active = true;
        slot->age = 0;
        slot->length = std::max (16, (int) (sizeMs * 0.001 * sampleRate));
        slot->step = reversed ? -ratio : ratio;

        // Start far enough behind the write head that the grain never overtakes it.
        const double travel = ratio * slot->length;
        const double minBack = (reversed ? 0.0 : std::fmax (0.0, travel - slot->length)) + slot->length + 64.0;
        const double back = minBack + rng.uniform() * p[P::GfxSpray] * 1.5 * sampleRate;
        double start = (double) writePos - std::fmin (back, (double) bufferLen - travel - 8.0);
        while (start < 0.0) start += bufferLen;
        slot->pos = start;

        const float pan = rng.bipolar() * (0.3f + 0.7f * p[P::GfxSpray]);
        const float angle = (pan + 1.0f) * 0.25f * 3.14159265f;
        slot->panL = std::cos (angle) * 1.41421356f;
        slot->panR = std::sin (angle) * 1.41421356f;
    }

    double sampleRate = 44100.0;
    std::array<std::vector<float>, 2> buf;
    int bufferLen = 1, writePos = 0;
    double samplesToNext = 0.0;
    std::array<Grain, 48> grains {};
    FastRandom rng { 0xabcdefu };
    EnableRamp ramp;
    WetHighPass wetHp;                  // SQ-06 (engine 2): grains without bass
    float fbL = 0.0f, fbR = 0.0f;
};

} // namespace vf
