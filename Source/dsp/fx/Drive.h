#pragma once

#include "FxUtil.h"
#include "../Filter.h"
#include "../../params/Patch.h"
#include <juce_dsp/juce_dsp.h>

namespace vf
{

// Tube / fold / crush / hard-clip / tape / transformer distortion, 4x oversampled. The signal always runs through
// the oversampler so the reported latency is constant whether the drive is on or off.
class Drive
{
public:
    void prepare (double sr, int maxBlock)
    {
        sampleRate = sr;
        oversampler = std::make_unique<juce::dsp::Oversampling<float>> (
            2, 2, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true, false);
        oversampler->initProcessing ((size_t) maxBlock);
        ramp.prepare (sr);
        dcR = (float) std::exp (-2.0 * juce::MathConstants<double>::pi * 10.0 / sr);
        reset();
    }

    void reset()
    {
        dcX[0] = dcX[1] = dcY[0] = dcY[1] = 0.0f;
        if (oversampler) oversampler->reset();
        tone[0].reset(); tone[1].reset();
        lows[0].reset(); lows[1].reset();
        holdCounter[0] = holdCounter[1] = 0; held[0] = held[1] = 0.0f;
    }

    // The oversampler's delay in host samples, fractional (4.43): FIX-02 adds it to the voices' before rounding.
    double delaySamples() const { return oversampler ? (double) oversampler->getLatencyInSamples() : 0.0; }
    int latencySamples() const { return (int) std::lround (delaySamples()); }

    void settle (const Patch& p) noexcept { ramp.settle (p.on (P::DrvOn)); }

    void process (float* left, float* right, int n, const Patch& p) noexcept
    {
        float g0, g1;
        const bool active = ramp.update (p.on (P::DrvOn), n, g0, g1);

        float* chans[2] { left, right };
        juce::dsp::AudioBlock<float> block (chans, 2, (size_t) n);
        auto up = oversampler->processSamplesUp (block);

        if (active)
        {
            const auto shaper = makeShaper ((DriveType) p.choice (P::DrvType), p[P::DrvAmt]);
            const float mix = p[P::DrvMix];
            const double osRate = sampleRate * 4.0;
            const float toneHz = 700.0f * std::exp2 (p[P::DrvTone] * 4.8f);
            const int upN = (int) up.getNumSamples();
            const float gStep = (g1 - g0) / (float) upN;

            for (int c = 0; c < 2; ++c)
            {
                tone[c].setCutoff (std::fmin (toneHz, (float) (osRate * 0.45)), osRate);
                lows[c].setCutoff (180.0f, osRate);
                float* x = up.getChannelPointer ((size_t) c);
                for (int i = 0; i < upN; ++i)
                {
                    const float dry = x[i];
                    const float wet = tone[c].lp (shape (shaper, dry, c));
                    const float m = mix * (g0 + gStep * (float) i);
                    x[i] = dry + m * (wet - dry);
                }
            }
        }

        oversampler->processSamplesDown (block);

        // DC blocker (~10 Hz): tube bias would otherwise leave an offset that Pump turns into thumps.
        if (active)
            for (int c = 0; c < 2; ++c)
            {
                float* x = chans[c];
                for (int i = 0; i < n; ++i)
                {
                    const float y = x[i] - dcX[c] + dcR * dcY[c];
                    dcX[c] = x[i];
                    dcY[c] = y;
                    x[i] = y;
                }
            }
    }

private:
    struct Shaper
    {
        DriveType type = DriveType::Tube;
        float gain = 1.0f, norm = 1.0f, bias = 0.0f, biasOut = 0.0f, levels = 65536.0f;
        int holdLen = 1;
    };

    static Shaper makeShaper (DriveType type, float amt) noexcept
    {
        Shaper s;
        s.type = type;
        switch (type)
        {
            case DriveType::Tube:
                s.gain = 1.0f + amt * 14.0f;
                s.bias = 0.18f * amt;
                s.biasOut = fastTanh (s.bias);
                s.norm = 1.0f / std::pow (s.gain, 0.45f);
                break;
            case DriveType::Fold:
                s.gain = 1.0f + amt * 9.0f;
                s.norm = 1.0f / (0.6f + 0.4f * std::sqrt (s.gain));
                break;
            case DriveType::Crush:
                s.levels = std::exp2 (16.0f - amt * 13.0f);
                s.holdLen = 1 + (int) (amt * amt * 24.0f);
                break;
            case DriveType::Hard:
                s.gain = 1.0f + amt * 20.0f;
                s.norm = 1.0f / std::pow (s.gain, 0.35f);
                break;
            case DriveType::Tape:
                // Softer knee than tube, a touch of bias for even harmonics.
                s.gain = 1.0f + amt * 8.0f;
                s.bias = 0.08f * amt;
                s.biasOut = s.bias / std::sqrt (1.0f + s.bias * s.bias);
                s.norm = 1.0f / std::pow (s.gain, 0.4f);
                break;
            case DriveType::Transformer:
                // The lows saturate (and thicken), the rest stays nearly clean.
                s.gain = 1.0f + amt * 6.0f;
                s.norm = 1.0f / std::pow (s.gain, 0.7f);
                s.bias = 0.3f * amt;              // soft clip on the whole signal (bounded by 1 / sqrt (bias))
                break;
        }
        return s;
    }

    inline float shape (const Shaper& s, float x, int ch) noexcept
    {
        switch (s.type)
        {
            case DriveType::Tube:  return (fastTanh (s.gain * x + s.bias) - s.biasOut) * s.norm;
            case DriveType::Fold:  return std::sin (1.5707963f * s.gain * x) * s.norm;
            case DriveType::Crush:
                if (++holdCounter[ch] >= s.holdLen) holdCounter[ch] = 0;
                if (holdCounter[ch] == 0) held[ch] = std::round (x * s.levels) / s.levels;
                return held[ch];
            case DriveType::Hard:  return std::fmax (-1.0f, std::fmin (1.0f, s.gain * x)) * s.norm;
            case DriveType::Tape:
            {
                const float v = s.gain * x + s.bias;
                return (v / std::sqrt (1.0f + v * v) - s.biasOut) * s.norm;
            }
            case DriveType::Transformer:
            {
                const float low = lows[ch].lp (x);
                const float y = (x - low) + fastTanh (s.gain * low) * s.norm;
                // Monotonic and bounded (review I6: the old cubic folded over and exploded on hot input).
                return y / std::sqrt (1.0f + s.bias * y * y);
            }
        }
        return x;
    }

    double sampleRate = 44100.0;
    std::unique_ptr<juce::dsp::Oversampling<float>> oversampler;
    OnePole tone[2], lows[2];
    EnableRamp ramp;
    int holdCounter[2] {};
    float dcX[2] {}, dcY[2] {}, dcR = 0.9986f;
    float held[2] {};
};

} // namespace vf
