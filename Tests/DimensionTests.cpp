// SQ-09: the Dimension expander adds side only; the mono sum stays the dry one.
#include "TestHelpers.h"
#include "dsp/fx/Dimension.h"
#include <random>

using namespace vf;

class DimensionTests final : public juce::UnitTest
{
public:
    DimensionTests() : juce::UnitTest ("Dimension expander (SQ-09)", "Prismatic") {}

    void runTest() override
    {
        constexpr double sr = 48000.0;
        const int n = (int) sr;
        std::mt19937 rng (11);
        std::uniform_real_distribution<float> u (-0.3f, 0.3f);
        std::vector<float> inL ((size_t) n), inR ((size_t) n);
        for (int i = 0; i < n; ++i) { inL[(size_t) i] = u (rng); inR[(size_t) i] = 0.5f * inL[(size_t) i] + u (rng) * 0.5f; }

        auto run = [&] (float mix, float depth, std::vector<float>& l, std::vector<float>& r)
        {
            l = inL; r = inR;
            auto p = Patch::defaults();
            p[P::DimOn] = 1.0f; p[P::DimMix] = mix; p[P::DimDepth] = depth;
            Dimension d;
            d.prepare (sr, 256);
            d.settle (p);
            for (int pos = 0; pos < n; pos += 256)
                d.process (l.data() + pos, r.data() + pos, std::min (256, n - pos), p);
        };

        beginTest ("the mono sum is the dry mono sum (-90 dB or better), at any setting");
        for (float mix : { 0.3f, 1.0f })
            for (float depth : { 0.0f, 1.0f })
            {
                std::vector<float> l, r;
                run (mix, depth, l, r);
                float worst = 0.0f, peak = 0.0f;
                for (int i = 0; i < n; ++i)
                {
                    worst = std::max (worst, std::abs ((l[(size_t) i] + r[(size_t) i]) - (inL[(size_t) i] + inR[(size_t) i])));
                    peak = std::max (peak, std::abs (inL[(size_t) i] + inR[(size_t) i]));
                }
                expect (20.0f * std::log10 (std::max (1.0e-12f, worst / peak)) < -90.0f, "mix " + juce::String (mix) + " depth " + juce::String (depth));
            }

        beginTest ("at Time 5 ms and Depth 0 it still adds width (its two taps never meet, review 2026-10-13 M4)");
        {
            std::vector<float> l = inL, r = inL;                  // a mono input: any side is the effect's
            auto p = Patch::defaults();
            p[P::DimOn] = 1.0f; p[P::DimMix] = 1.0f; p[P::DimDepth] = 0.0f; p[P::DimTime] = 5.0f;
            Dimension d;
            d.prepare (sr, 256);
            d.settle (p);
            for (int pos = 0; pos < n; pos += 256)
                d.process (l.data() + pos, r.data() + pos, std::min (256, n - pos), p);
            double side = 0.0, mid = 0.0;
            for (int i = n / 2; i < n; ++i)
            {
                side += 0.25 * (double) (l[(size_t) i] - r[(size_t) i]) * (l[(size_t) i] - r[(size_t) i]);
                mid += 0.25 * (double) (l[(size_t) i] + r[(size_t) i]) * (l[(size_t) i] + r[(size_t) i]);
            }
            expect (side > 0.01 * mid, "side " + juce::String (10.0 * std::log10 (std::max (1.0e-12, side / mid)), 1) + " dB re mid");
        }

        beginTest ("it adds width: the side grows with Mix");
        {
            std::vector<float> l1, r1, l2, r2;
            run (0.3f, 0.5f, l1, r1);
            run (1.0f, 0.5f, l2, r2);
            auto sideRms = [] (const std::vector<float>& l, const std::vector<float>& r)
            {
                double s = 0.0;
                for (int i = n / 2; i < n; ++i) { const double d = 0.5 * (l[(size_t) i] - r[(size_t) i]); s += d * d; }
                return std::sqrt (s / (n / 2));
            };
            double dry = 0.0;
            for (int i = n / 2; i < n; ++i) { const double d = 0.5 * (inL[(size_t) i] - inR[(size_t) i]); dry += d * d; }
            dry = std::sqrt (dry / (n / 2));
            expect (sideRms (l1, r1) > dry * 1.01 && sideRms (l2, r2) > sideRms (l1, r1) * 1.2,
                    juce::String (dry) + " / " + juce::String (sideRms (l1, r1)) + " / " + juce::String (sideRms (l2, r2)));
        }
    }
};

static DimensionTests dimensionTests;
