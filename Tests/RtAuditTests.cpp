// PF-011b: fixes from the real-time audit (docs/RT_AUDIT.md).
#include "TestHelpers.h"
#include "dsp/Fft.h"

using namespace vf;
using namespace vftest;

namespace
{
    // Noise-only voice, filter wide open, no effects.
    Patch noisePatch (int type)
    {
        Patch p = Patch::defaults();
        p[P::ALevel] = 0.0f;
        p[P::AOn] = 0.0f;
        p[P::NoiseLevel] = 1.0f;
        p[P::NoiseType] = (float) type;
        p[P::FltType] = (float) FilterType::LP12;
        p[P::FltCutoff] = 20000.0f;
        p[P::FltKeytrack] = 0.0f;
        p[P::FltEnvAmt] = 0.0f;
        p[P::AmpA] = 0.001f;
        p[P::AmpS] = 1.0f;
        return p;
    }

    // Energy per Hz in [lo, hi) Hz, from averaged 4096-point spectra (dB).
    double bandDensityDb (const Stereo& s, double sr, double lo, double hi)
    {
        constexpr int n = 4096;
        double sum = 0.0;
        int frames = 0;
        for (int start = (int) (0.2 * sr); start + n <= s.size(); start += n, ++frames)
        {
            std::vector<std::complex<double>> buf ((size_t) n);
            for (int i = 0; i < n; ++i)
            {
                const double w = 0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * i / (n - 1));
                buf[(size_t) i] = s.l[(size_t) (start + i)] * w;
            }
            fftInPlace (buf, false);
            for (int k = 1; k < n / 2; ++k)
            {
                const double f = k * sr / n;
                if (f >= lo && f < hi)
                    sum += std::norm (buf[(size_t) k]);
            }
        }
        // Per-Hz density: bins are sr / n wide, so (band power / band width) = sum over the bins / Hz.
        // (White noise of the same variance has less power per Hz at a higher rate.)
        return 10.0 * std::log10 (sum / std::max (1, frames) / (hi - lo) + 1.0e-30);
    }
}

class RtAuditTests final : public juce::UnitTest
{
public:
    RtAuditTests() : juce::UnitTest ("RT audit fixes (PF-011b)", "Prismatic") {}

    void runTest() override
    {
        beginTest ("pink noise has the same spectrum per Hz at 44.1 and 96 kHz (audit #1)");
        {
            const auto a = renderNote (noisePatch (1), 60, 3.0, 3.0, 44100.0);
            const auto b = renderNote (noisePatch (1), 60, 3.0, 3.0, 96000.0);
            expect (a.finite() && b.finite());
            for (auto [lo, hi] : { std::pair { 100.0, 200.0 }, std::pair { 800.0, 1600.0 }, std::pair { 4000.0, 8000.0 } })
            {
                const double da = bandDensityDb (a, 44100.0, lo, hi), db = bandDensityDb (b, 96000.0, lo, hi);
                logMessage ("pink " + juce::String (lo) + "-" + juce::String (hi) + " Hz: " + juce::String (db - da, 2) + " dB (96k - 44.1k)");
                expect (std::abs (da - db) < 1.5, juce::String (lo) + "-" + juce::String (hi) + " Hz: 44.1k " + juce::String (da, 2)
                                                      + " dB vs 96k " + juce::String (db, 2) + " dB");
            }
            // Still pink: about -3 dB per octave of density (100-200 Hz vs 800-1600 Hz = 3 octaves).
            const double slope = bandDensityDb (b, 96000.0, 800.0, 1600.0) - bandDensityDb (b, 96000.0, 100.0, 200.0);
            expect (slope < -6.0 && slope > -12.0, "slope over 3 octaves: " + juce::String (slope, 2) + " dB");
        }

        beginTest ("crackle keeps its level at 44.1 and 96 kHz (decay from the sample rate)");
        {
            const auto a = renderNote (noisePatch (2), 60, 3.0, 3.0, 44100.0);
            const auto b = renderNote (noisePatch (2), 60, 3.0, 3.0, 96000.0);
            const double ra = 20.0 * std::log10 (a.rms ((int) (0.2 * 44100), a.size()));
            const double rb = 20.0 * std::log10 (b.rms ((int) (0.2 * 96000), b.size()));
            expect (std::abs (ra - rb) < 2.0, "crackle rms 44.1k " + juce::String (ra, 2) + " dB vs 96k " + juce::String (rb, 2) + " dB");
        }
    }
};

static RtAuditTests rtAuditTests;
