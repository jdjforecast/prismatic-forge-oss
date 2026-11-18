// SQ-07: Squash as a 3-band OTT - per-band amounts, split points, auto gain, click-free switching.
#include "TestHelpers.h"
#include "dsp/fx/Squash.h"
#include <random>

using namespace vf;

namespace
{
    constexpr double kRate = 48000.0;

    std::vector<float> swellAndNoise (int n)
    {
        std::mt19937 rng (3);
        std::uniform_real_distribution<float> u (-1.0f, 1.0f);
        std::vector<float> x ((size_t) n);
        for (int i = 0; i < n; ++i)
            x[(size_t) i] = 0.25f * (0.4f * u (rng) + 0.6f * (float) (std::sin (2.0 * juce::MathConstants<double>::pi * 110.0 * i / kRate)
                                                                         * (0.5 + 0.5 * std::sin (2.0 * juce::MathConstants<double>::pi * 2.0 * i / kRate))));
        return x;
    }

    // Out / in loudness (dB) over the second half, Squash at the given settings.
    double loudnessChange (const std::vector<float>& in, Patch p)
    {
        auto l = in, r = in;
        Squash s;
        s.prepare (kRate, 512);
        s.settle (p);
        const int n = (int) in.size();
        for (int pos = 0; pos < n; pos += 512)
            s.process (l.data() + pos, r.data() + pos, std::min (512, n - pos), p);
        double a = 0.0, b = 0.0;
        for (int i = n / 2; i < n; ++i)
        {
            a += (double) l[(size_t) i] * l[(size_t) i];
            b += (double) in[(size_t) i] * in[(size_t) i];
        }
        return 10.0 * std::log10 (a / b);
    }
}

class SquashTests final : public juce::UnitTest
{
public:
    SquashTests() : juce::UnitTest ("Squash OTT (SQ-07)", "Prismatic") {}

    void runTest() override
    {
        beginTest ("auto gain keeps the loudness that goes in, at any depth");
        {
            const auto in = swellAndNoise ((int) (3.0 * kRate));
            for (float depth : { 0.3f, 0.7f, 1.0f })
            {
                auto p = Patch::defaults();
                p[P::SqOn] = 1.0f;
                p[P::SqDepth] = depth;
                p[P::SqAutoGain] = 1.0f;
                const double change = loudnessChange (in, p);
                p[P::SqAutoGain] = 0.0f;
                const double fixed = loudnessChange (in, p);
                logMessage ("depth " + juce::String (depth) + ": auto " + juce::String (change, 2) + " dB, fixed +3 dB " + juce::String (fixed, 2) + " dB");
                expect (std::abs (change) < 1.0, "depth " + juce::String (depth) + ": " + juce::String (change, 2) + " dB");
            }
        }

        beginTest ("a band's amount at 0 leaves that band's level alone");
        {
            // A quiet 60 Hz tone (-46 dBFS) sits below the upward threshold: Low 1 lifts it, Low 0 only adds the +3 dB.
            std::vector<float> tone ((size_t) (2.0 * kRate));
            for (size_t i = 0; i < tone.size(); ++i)
                tone[i] = 0.005f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 60.0 * (double) i / kRate);
            auto p = Patch::defaults();
            p[P::SqOn] = 1.0f;
            p[P::SqDepth] = 1.0f;
            const double lifted = loudnessChange (tone, p);
            p[P::SqLow] = 0.0f;
            const double kept = loudnessChange (tone, p);
            expect (lifted > 6.0, juce::String (lifted, 2));
            expectWithinAbsoluteError (kept, 3.0, 0.1);
        }

        beginTest ("switching on and off under a held bass does not click");
        {
            const int n = (int) (1.5 * kRate);
            std::vector<float> l ((size_t) n), r;
            for (int i = 0; i < n; ++i)
                l[(size_t) i] = 0.5f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 110.0 * i / kRate);
            r = l;
            Squash s;
            s.prepare (kRate, 512);
            auto p = Patch::defaults();
            p[P::SqDepth] = 0.6f;
            for (int pos = 0; pos < n; pos += 512)
            {
                p[P::SqOn] = pos >= (int) (0.5 * kRate) && pos < (int) (1.0 * kRate) ? 1.0f : 0.0f;
                s.process (l.data() + pos, r.data() + pos, std::min (512, n - pos), p);
            }
            // The largest step from one sample to the next, against the sine's own (2 pi f / sr x 0.5).
            float worst = 0.0f;
            for (int i = 1; i < n; ++i) worst = std::max (worst, std::abs (l[(size_t) i] - l[(size_t) i - 1]));
            const float sineStep = (float) (2.0 * juce::MathConstants<double>::pi * 110.0 / kRate * 0.5);
            expect (worst < 2.0f * sineStep, "largest step " + juce::String (worst, 5) + " against " + juce::String (sineStep, 5));
        }

        beginTest ("Auto gain switched on with Squash: no dip while it settles (review 2026-10-13 M1)");
        {
            const auto in = swellAndNoise ((int) (3.0 * kRate));
            auto l = in, r = in;
            auto p = Patch::defaults();
            p[P::SqDepth] = 1.0f;
            p[P::SqAutoGain] = 1.0f;
            Squash s;
            s.prepare (kRate, 512);
            const int on = (int) (0.5 * kRate);
            for (int pos = 0; pos < (int) in.size(); pos += 512)
            {
                p[P::SqOn] = pos >= on ? 1.0f : 0.0f;
                s.process (l.data() + pos, r.data() + pos, std::min (512, (int) in.size() - pos), p);
            }
            auto db = [&] (int from, int to)
            {
                double a = 0.0, b = 0.0;
                for (int i = from; i < to; ++i) { a += (double) l[(size_t) i] * l[(size_t) i]; b += (double) in[(size_t) i] * in[(size_t) i]; }
                return 10.0 * std::log10 (a / b);
            };
            const double settling = db (on + (int) (0.05 * kRate), on + (int) (0.25 * kRate)), settled = db (on + (int) (1.5 * kRate), on + (int) (2.5 * kRate));
            expect (std::abs (settling - settled) < 1.5, "50-250 ms after: " + juce::String (settling, 2) + " dB, settled " + juce::String (settled, 2) + " dB");
        }
    }
};

static SquashTests squashTests;
