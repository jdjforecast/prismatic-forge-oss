#include "Features.h"
#include "../analysis/AudioFeatures.h"
#include <juce_dsp/juce_dsp.h>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <tuple>

namespace vf::ml
{

namespace
{
    double hzToMel (double hz) { return 2595.0 * std::log10 (1.0 + hz / 700.0); }
    double melToHz (double mel) { return 700.0 * (std::pow (10.0, mel / 2595.0) - 1.0); }

    // Triangular filters (bins x (fftSize / 2 + 1)), unit height.
    std::vector<std::vector<float>> filterBank (const MelSpec& s)
    {
        const int nBins = s.fftSize / 2 + 1;
        std::vector<std::vector<float>> bank ((size_t) s.bins, std::vector<float> ((size_t) nBins, 0.0f));
        const double lo = hzToMel (s.minHz), hi = hzToMel (s.maxHz);
        std::vector<double> edges ((size_t) s.bins + 2);
        for (size_t i = 0; i < edges.size(); ++i)
            edges[i] = melToHz (lo + (hi - lo) * (double) i / (double) (s.bins + 1));
        for (int b = 0; b < s.bins; ++b)
        {
            const double left = edges[(size_t) b], centre = edges[(size_t) b + 1], right = edges[(size_t) b + 2];
            for (int k = 0; k < nBins; ++k)
            {
                const double hz = (double) k * s.sampleRate / (double) s.fftSize;
                double w = 0.0;
                if (hz > left && hz <= centre) w = (hz - left) / (centre - left);
                else if (hz > centre && hz < right) w = (right - hz) / (right - centre);
                bank[(size_t) b][(size_t) k] = (float) w;
            }
        }
        return bank;
    }

    struct Plan
    {
        std::unique_ptr<juce::dsp::FFT> fft;
        std::vector<float> window;
        std::vector<std::vector<float>> bank;
    };

    // One plan per spec, built once and shared by every thread (read-only after construction).
    const Plan& planFor (const MelSpec& s)
    {
        static std::mutex lock;
        static std::map<std::tuple<double, int, int, int, float, float>, std::unique_ptr<Plan>> plans;
        std::lock_guard<std::mutex> l (lock);
        auto& p = plans[{ s.sampleRate, s.fftSize, s.hop, s.bins, s.minHz, s.maxHz }];
        if (p == nullptr)
        {
            p = std::make_unique<Plan>();
            p->fft = std::make_unique<juce::dsp::FFT> ((int) std::lround (std::log2 ((double) s.fftSize)));
            p->window.resize ((size_t) s.fftSize);
            for (int i = 0; i < s.fftSize; ++i)
                p->window[(size_t) i] = (float) (0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * i / s.fftSize));
            p->bank = filterBank (s);
        }
        return *p;
    }
}

int melFrames (int samples, const MelSpec& spec)
{
    return std::max (1, (samples + spec.hop - 1) / spec.hop);
}

std::vector<float> logMel (const float* samples, int count, const MelSpec& spec)
{
    const auto& plan = planFor (spec);
    const int frames = melFrames (count, spec), nBins = spec.fftSize / 2 + 1;
    std::vector<float> out ((size_t) spec.bins * (size_t) frames, 0.0f);
    std::vector<float> buf ((size_t) spec.fftSize * 2);
    for (int f = 0; f < frames; ++f)
    {
        std::fill (buf.begin(), buf.end(), 0.0f);
        const int start = f * spec.hop;
        for (int i = 0; i < spec.fftSize; ++i)
            if (start + i < count)
                buf[(size_t) i] = samples[start + i] * plan.window[(size_t) i];
        plan.fft->performFrequencyOnlyForwardTransform (buf.data(), true);
        for (int b = 0; b < spec.bins; ++b)
        {
            double power = 0.0;
            const auto& w = plan.bank[(size_t) b];
            for (int k = 0; k < nBins; ++k)
                if (w[(size_t) k] > 0.0f)
                    power += (double) w[(size_t) k] * (double) buf[(size_t) k] * (double) buf[(size_t) k];
            out[(size_t) b * (size_t) frames + (size_t) f] = (float) std::log (power + 1.0e-10);
        }
    }
    return out;
}

MelSpec soundToPatchSpec()
{
    MelSpec s;
    s.sampleRate = 32000.0;
    s.fftSize = 1024;
    s.hop = 320;
    s.bins = 96;
    s.minHz = 30.0f;
    s.maxHz = 15000.0f;
    return s;
}

std::vector<float> soundToPatchFeatures (const juce::AudioBuffer<float>& audio, double sampleRate)
{
    const auto spec = soundToPatchSpec();
    const int samples = kSoundToPatchFrames * spec.hop;                      // 2 s
    const auto at32 = std::abs (sampleRate - spec.sampleRate) < 1.0 ? audio : features::resample (audio, sampleRate, spec.sampleRate);
    std::vector<float> mid ((size_t) samples, 0.0f), side ((size_t) samples, 0.0f);
    const float* l = at32.getReadPointer (0);
    const float* r = at32.getReadPointer (std::min (1, at32.getNumChannels() - 1));
    for (int i = 0; i < std::min (samples, at32.getNumSamples()); ++i)
    {
        mid[(size_t) i] = 0.5f * (l[i] + r[i]);
        side[(size_t) i] = 0.5f * (l[i] - r[i]);
    }
    auto out = logMel (mid.data(), samples, spec);
    const auto s = logMel (side.data(), samples, spec);
    out.insert (out.end(), s.begin(), s.end());
    return out;
}

std::vector<float> monoOf (const juce::AudioBuffer<float>& buffer)
{
    std::vector<float> m ((size_t) buffer.getNumSamples(), 0.0f);
    const int channels = buffer.getNumChannels();
    for (int ch = 0; ch < channels; ++ch)
    {
        const float* x = buffer.getReadPointer (ch);
        for (size_t i = 0; i < m.size(); ++i)
            m[i] += x[i] / (float) channels;
    }
    return m;
}

} // namespace vf::ml
