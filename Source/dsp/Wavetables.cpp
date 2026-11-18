#include "Wavetables.h"
#include "Fft.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <functional>
#include <random>

namespace vf
{

namespace
{
    constexpr int kHarmonics = Wavetables::kSize / 2; // 1024
    using Spectrum = std::vector<std::complex<double>>; // index = harmonic number, size kHarmonics + 1

    Spectrum emptySpectrum() { return Spectrum ((size_t) kHarmonics + 1, { 0.0, 0.0 }); }

    // x(t) = sum a_k cos(2 pi k t) + b_k sin(2 pi k t)  <=>  X[k] = a_k - i b_k (up to scale)
    void addSin (Spectrum& s, int k, double amp) { if (k >= 1 && k <= kHarmonics) s[(size_t) k] += std::complex<double> (0.0, -amp); }
    void addCos (Spectrum& s, int k, double amp) { if (k >= 1 && k <= kHarmonics) s[(size_t) k] += std::complex<double> (amp, 0.0); }

    Spectrum mix (const Spectrum& a, const Spectrum& b, double t)
    {
        Spectrum r = emptySpectrum();
        for (size_t k = 0; k < r.size(); ++k)
            r[k] = a[k] * (1.0 - t) + b[k] * t;
        return r;
    }

    Spectrum sine()
    {
        auto s = emptySpectrum();
        addSin (s, 1, 1.0);
        return s;
    }

    Spectrum saw()
    {
        auto s = emptySpectrum();
        for (int k = 1; k <= kHarmonics; ++k)
            addSin (s, k, 2.0 / (M_PI * k) * ((k % 2) ? 1.0 : -1.0));
        return s;
    }

    Spectrum square()
    {
        auto s = emptySpectrum();
        for (int k = 1; k <= kHarmonics; k += 2)
            addSin (s, k, 4.0 / (M_PI * k));
        return s;
    }

    Spectrum triangle()
    {
        auto s = emptySpectrum();
        for (int k = 1; k <= kHarmonics; k += 2)
            addSin (s, k, 8.0 / (M_PI * M_PI * k * k) * (((k - 1) / 2) % 2 ? -1.0 : 1.0));
        return s;
    }

    Spectrum pulse (double w)
    {
        auto s = emptySpectrum();
        for (int k = 1; k <= kHarmonics; ++k)
        {
            const double c = 2.0 / (k * M_PI);
            addCos (s, k, c * std::sin (2.0 * M_PI * k * w));
            addSin (s, k, c * (1.0 - std::cos (2.0 * M_PI * k * w)));
        }
        return s;
    }

    Spectrum powerLaw (double exponent, bool oddOnly = false, double evenGain = 1.0, bool alternate = false)
    {
        auto s = emptySpectrum();
        for (int k = 1; k <= kHarmonics; ++k)
        {
            double a = 1.0 / std::pow ((double) k, exponent);
            if (k % 2 == 0)
                a *= oddOnly ? 0.0 : evenGain;
            if (alternate && (k % 2 == 0))
                a = -a;
            addSin (s, k, a);
        }
        return s;
    }

    Spectrum partials (std::initializer_list<std::pair<int, double>> list)
    {
        auto s = emptySpectrum();
        for (const auto& [k, a] : list)
            addSin (s, k, a);
        return s;
    }

    // Formant-shaped spectrum: harmonic k of a reference 130 Hz tone weighted by vowel formants.
    Spectrum vowel (double f1, double f2, double f3)
    {
        auto s = emptySpectrum();
        const double ref = 130.0;
        for (int k = 1; k <= kHarmonics; ++k)
        {
            const double f = k * ref;
            const double g = 1.0 * std::exp (-std::pow ((f - f1) / 140.0, 2.0))
                           + 0.55 * std::exp (-std::pow ((f - f2) / 170.0, 2.0))
                           + 0.3 * std::exp (-std::pow ((f - f3) / 220.0, 2.0))
                           + 0.015;
            addSin (s, k, g / std::pow ((double) k, 0.6));
        }
        return s;
    }

    // Band-limited spectrum of a time-domain single-cycle function, via 8x oversampled FFT.
    Spectrum fromTimeDomain (const std::function<double (double)>& fn)
    {
        constexpr int over = 8;
        const int n = Wavetables::kSize * over;
        std::vector<std::complex<double>> buf ((size_t) n);
        for (int i = 0; i < n; ++i)
            buf[(size_t) i] = { fn ((double) i / n), 0.0 };

        fftInPlace (buf, false);

        auto s = emptySpectrum();
        for (int k = 1; k <= kHarmonics; ++k)
            s[(size_t) k] = buf[(size_t) k] * (2.0 / n); // matches a_k - i b_k convention
        return s;
    }

    Spectrum fm (int c, int m, double index)
    {
        return fromTimeDomain ([=] (double t) { return std::sin (2.0 * M_PI * c * t + index * std::sin (2.0 * M_PI * m * t)); });
    }

    Spectrum syncSaw (double ratio, double drive = 0.0)
    {
        return fromTimeDomain ([=] (double t)
        {
            const double ph = std::fmod (t * ratio, 1.0);
            double x = 2.0 * ph - 1.0;
            if (drive > 0.0)
                x = std::tanh (drive * x);
            return x;
        });
    }

    Spectrum fold (double gain)
    {
        return fromTimeDomain ([=] (double t) { return std::sin (gain * std::sin (2.0 * M_PI * t)); });
    }

    std::vector<Spectrum> buildSet (int table)
    {
        switch (table)
        {
            case 0: // Analog
                return { sine(), triangle(), mix (triangle(), saw(), 0.5), saw(), mix (saw(), square(), 0.5),
                         square(), pulse (0.25), pulse (0.1) };

            case 1: // Digital
            {
                auto peak = [] (double centre, double width)
                {
                    auto s = emptySpectrum();
                    for (int k = 1; k <= kHarmonics; ++k)
                        addSin (s, k, 1.0 / k + 1.6 * std::exp (-std::pow ((k - centre) / width, 2.0)));
                    return s;
                };
                auto comb = emptySpectrum();
                for (int k = 1; k <= kHarmonics; ++k)
                    if (k % 3 != 0)
                        addSin (comb, k, 1.0 / std::pow ((double) k, 0.9));

                auto noisy = emptySpectrum();
                std::mt19937 rng (1234);
                std::uniform_real_distribution<double> ph (0.0, 2.0 * M_PI);
                for (int k = 1; k <= kHarmonics; ++k)
                    noisy[(size_t) k] = std::polar (1.0 / std::pow ((double) k, 0.55), ph (rng));

                return { powerLaw (2.0), powerLaw (1.0, false, 0.2), powerLaw (1.2), peak (6.0, 2.0), peak (12.0, 3.0),
                         comb, powerLaw (0.7, false, 1.0, true), noisy };
            }

            case 2: // Formant: U, U/O, O, O/A, A, A/E, E, I
            {
                const auto u = vowel (300, 870, 2240), o = vowel (570, 840, 2410), a = vowel (730, 1090, 2440);
                const auto e = vowel (530, 1840, 2480), i = vowel (270, 2290, 3010);
                return { u, mix (u, o, 0.5), o, mix (o, a, 0.5), a, mix (a, e, 0.5), e, i };
            }

            case 3: // Metallic (FM)
                return { fm (1, 1, 0.5), fm (1, 1, 1.5), fm (1, 2, 1.0), fm (1, 2, 2.5),
                         fm (1, 3, 1.5), fm (2, 3, 2.0), fm (1, 4, 3.0), fm (3, 4, 4.0) };

            case 4: // Keys / organ
            {
                auto clav = emptySpectrum();
                for (int k = 1; k <= 40; ++k)
                    if (k % 5 != 0)
                        addSin (clav, k, 1.0 / std::pow ((double) k, 0.8));
                return { partials ({ { 1, 1.0 }, { 2, 0.5 } }),
                         partials ({ { 1, 1.0 }, { 2, 0.7 }, { 3, 0.5 } }),
                         partials ({ { 1, 1.0 }, { 2, 0.8 }, { 3, 0.6 }, { 4, 0.6 }, { 6, 0.4 }, { 8, 0.4 } }),
                         partials ({ { 1, 1.0 }, { 2, 0.35 }, { 3, 0.1 }, { 7, 0.05 }, { 14, 0.04 } }),
                         partials ({ { 1, 1.0 }, { 2, 0.15 }, { 3, 0.45 }, { 5, 0.2 }, { 7, 0.08 } }),
                         clav,
                         partials ({ { 1, 1.0 }, { 4, 0.6 }, { 9, 0.4 }, { 13, 0.3 }, { 18, 0.2 } }),
                         partials ({ { 1, 1.0 }, { 5, 0.5 }, { 9, 0.35 }, { 17, 0.2 } }) };
            }

            case 5: // Growl (sync / fold)
            default:
                return { syncSaw (1.5), syncSaw (2.3), syncSaw (3.2), syncSaw (4.6),
                         fold (2.0), fold (4.0), fold (7.0), syncSaw (2.7, 3.0) };
        }
    }
}

Wavetables::Wavetables()
{
    for (int m = 0; m < kMips; ++m)
    {
        sizes[(size_t) m] = frameSize (m);
        offsets[(size_t) m] = perFrame;
        perFrame += sizes[(size_t) m] + kGuards;
    }
    data.assign ((size_t) kNumTables * kFrames * (size_t) perFrame, 0.0f);

    std::vector<std::complex<double>> buf;
    legacy.assign ((size_t) kNumTables * kFrames * kLegacyMips * kLegacyStride, 0.0f);

    for (int t = 0; t < kNumTables; ++t)
    {
        const auto set = buildSet (t);

        // Engines 1 and 2: the tables as they were before SQ-02 (normalised on their own 1024-harmonic level).
        for (int f = 0; f < kFrames; ++f)
        {
            const auto& spec = set[(size_t) f];
            double norm = 1.0;
            buf.assign ((size_t) kSize, std::complex<double> (0.0, 0.0));
            for (int m = 0; m < kLegacyMips; ++m)
            {
                const int maxH = kLegacyHarmonics >> m;
                std::fill (buf.begin(), buf.end(), std::complex<double> (0.0, 0.0));
                for (int k = 1; k <= maxH && k < kSize / 2; ++k)
                {
                    buf[(size_t) k] = spec[(size_t) k] * 0.5;
                    buf[(size_t) (kSize - k)] = std::conj (spec[(size_t) k]) * 0.5;
                }
                fftInPlace (buf, true);
                float* dst = legacy.data() + ((size_t) ((t * kFrames + f) * kLegacyMips + m)) * kLegacyStride;
                if (m == 0)
                {
                    double peak = 0.0, sumSq = 0.0;
                    for (int i = 0; i < kSize; ++i)
                    {
                        const double v = buf[(size_t) i].real() * kSize;
                        peak = std::max (peak, std::abs (v));
                        sumSq += v * v;
                    }
                    const double rms = std::sqrt (sumSq / kSize);
                    constexpr double targetRms = 0.5;
                    norm = (peak > 1.0e-9 && rms > 1.0e-9) ? std::min (targetRms / rms, 1.0 / peak) : 1.0;
                }
                for (int i = 0; i < kSize; ++i)
                    dst[i] = (float) (buf[(size_t) i].real() * kSize * norm);
                dst[kSize] = dst[0];
            }
        }

        for (int f = 0; f < kFrames; ++f)
        {
            const auto& spec = set[(size_t) f];
            double norm = 1.0;

            for (int m = 0; m < kMips; ++m)
            {
                const int n = sizes[(size_t) m];
                const int maxH = harmonics (m);
                buf.assign ((size_t) n, std::complex<double> (0.0, 0.0));

                for (int k = 1; k <= maxH && k < n / 2; ++k)
                {
                    buf[(size_t) k] = spec[(size_t) k] * 0.5;
                    buf[(size_t) (n - k)] = std::conj (spec[(size_t) k]) * 0.5;
                }

                fftInPlace (buf, true);

                float* dst = data.data() + (size_t) (t * kFrames + f) * (size_t) perFrame + (size_t) offsets[(size_t) m] + 1;

                if (m == 0)
                {
                    // Loudness-normalise frames (RMS target) with a peak ceiling, so morphing the
                    // position (e.g. square -> narrow pulse) doesn't change the perceived level.
                    double peak = 0.0, sumSq = 0.0;
                    for (int i = 0; i < n; ++i)
                    {
                        const double v = buf[(size_t) i].real() * n;
                        peak = std::max (peak, std::abs (v));
                        sumSq += v * v;
                    }
                    const double rms = std::sqrt (sumSq / n);
                    constexpr double targetRms = 0.5;
                    norm = (peak > 1.0e-9 && rms > 1.0e-9) ? std::min (targetRms / rms, 1.0 / peak) : 1.0;
                }

                for (int i = 0; i < n; ++i)
                    dst[i] = (float) (buf[(size_t) i].real() * n * norm);
                dst[-1] = dst[n - 1];                    // wrap guards for the Hermite read
                dst[n] = dst[0];
                dst[n + 1] = dst[1];
                dst[n + 2] = dst[2];
            }
        }
    }
}

const Wavetables& Wavetables::get()
{
    static const Wavetables instance;
    return instance;
}

int Wavetables::legacyMipFor (double f0, double sampleRate) noexcept
{
    if (f0 <= 0.0)
        return 0;
    // As before SQ-02: harmonics up to (sr - 18 kHz) - anything above Nyquist aliases to >= 18 kHz.
    const double limit = std::max (sampleRate - 18000.0, sampleRate * 0.5);
    const double maxHarm = limit / f0;
    if (maxHarm >= kLegacyHarmonics)
        return 0;
    if (maxHarm < 1.0)
        return kLegacyMips - 1;
    return std::clamp ((int) std::ceil (std::log2 ((double) kLegacyHarmonics / maxHarm)), 0, kLegacyMips - 1);
}

int Wavetables::harmonics (int mip) noexcept
{
    return std::max (1, (int) std::floor (kTopHarmonics * std::exp2 (-(double) mip / kMipsPerOctave) + 1.0e-9));
}

namespace
{
    // Level units above the brightest safe one: mip m is safe (aliases fold above 18 kHz) when m >= exact.
    double exactMip (double f0, double sampleRate) noexcept
    {
        const double limit = std::max (sampleRate - 18000.0, sampleRate * 0.5);
        return Wavetables::kMipsPerOctave * std::log2 (Wavetables::kTopHarmonics * f0 / limit);
    }
}

int Wavetables::mipForFrequency (double f0, double sampleRate) noexcept
{
    if (f0 <= 0.0)
        return 0;
    return std::clamp ((int) std::ceil (exactMip (f0, sampleRate) - 1.0e-9), 0, kMips - 1);
}

void Wavetables::mipBlend (double f0, double sampleRate, int& mip, float& fade) noexcept
{
    mip = 0;
    fade = 0.0f;
    if (f0 <= 0.0)
        return;
    const double exact = exactMip (f0, sampleRate);
    if (exact <= -1.0)
        return;
    const int c = std::max (0, (int) std::ceil (exact - 1.0e-9));
    if (c >= kMips - 1)
    {
        mip = kMips - 1;
        return;
    }
    mip = c;
    fade = (float) std::clamp (exact - (double) (c - 1), 0.0, 1.0);
}

} // namespace vf
