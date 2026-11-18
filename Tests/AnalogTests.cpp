// A2: analog life (engine 5) - drift, voice variance, warmth, Unison Stack x2. Older engines and engine 5 with every
// control at 0 null against engine 4; each control does what it says; renders repeat; nothing allocates.
#include "TestHelpers.h"
#include "ai/PatchGenerator.h"
#include "ai/PromptParser.h"
#include "presets/PresetManager.h"
#include "render/Guards.h"
#include "render/OfflineRenderer.h"

using namespace vf;
using namespace vftest;

namespace
{
    juce::AudioBuffer<float> render (const Patch& p, std::vector<RenderNote> notes, double seconds = 1.5, double sr = 48000.0)
    {
        RenderSpec spec;
        spec.sampleRate = sr;
        spec.seconds = seconds;
        spec.notes = std::move (notes);
        return offline::render (p, spec);
    }

    float maxDiff (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
    {
        float d = 0.0f;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < std::min (a.getNumSamples(), b.getNumSamples()); ++i)
                d = std::max (d, std::abs (a.getSample (ch, i) - b.getSample (ch, i)));
        return d;
    }

    Patch saw()
    {
        Patch p = Patch::defaults();
        p[P::ATable] = 0.0f; p[P::BOn] = 0.0f; p[P::AUnison] = 1.0f; p[P::FltType] = (float) FilterType::LP24;
        p[P::FltCutoff] = 2000.0f; p[P::FltEnvAmt] = 0.0f; p[P::AmpS] = 1.0f; p[P::RevOn] = 0.0f;
        p[P::OscPhase] = 0.0f;
        return p;
    }

    // Odd over even harmonic energy (dB) of a held note's middle, from a long FFT.
    double oddEven (const juce::AudioBuffer<float>& b, double sr, double f0)
    {
        constexpr int order = 15, size = 1 << order;
        std::vector<float> buf ((size_t) size * 2, 0.0f);
        const int start = (int) (0.3 * sr);
        for (int i = 0; i < size && start + i < b.getNumSamples(); ++i)
            buf[(size_t) i] = b.getSample (0, start + i) * (float) (0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * i / size));
        juce::dsp::FFT (order).performFrequencyOnlyForwardTransform (buf.data(), true);
        double odd = 0.0, even = 0.0;
        for (int k = 2; k <= 12; ++k)
        {
            const int bin = (int) std::lround (k * f0 * size / sr);
            double peak = 0.0;
            for (int j = bin - 3; j <= bin + 3; ++j) peak = std::max (peak, (double) buf[(size_t) j] * buf[(size_t) j]);
            (k % 2 == 1 ? odd : even) += peak;
        }
        return 10.0 * std::log10 (odd / std::max (1.0e-30, even));
    }
}

class AnalogTests final : public juce::UnitTest
{
public:
    AnalogTests() : juce::UnitTest ("Analog life (A2)", "Prismatic") {}

    void runTest() override
    {
        beginTest ("engine 5 with every analog control at 0 nulls against engine 4 (factory sounds)");
        {
            uint32_t seed = 1000;
            int checked = 0;
            float worst = 0.0f;
            for (const auto& entry : presets::factoryPrompts())
            {
                GenerateOptions options;
                options.seed = ++seed;
                auto sounds = generator::generate (prompt::parse (entry.first, false), options);
                if (sounds.empty()) continue;
                guards::run (sounds.front(), 0);
                Patch p4 = sounds.front().patch, p5 = p4;
                p4[P::EngineVersion] = 4.0f;
                p5[P::EngineVersion] = 5.0f;
                for (auto prm : { P::Drift, P::VoiceVariance, P::Warmth, P::UnisonStack })
                    p4[prm] = p5[prm] = 0.0f;
                worst = std::max (worst, maxDiff (render (p4, { { 0.0, 0.6, 48, 0.8f }, { 0.0, 0.6, 55, 0.8f } }, 1.0),
                                                  render (p5, { { 0.0, 0.6, 48, 0.8f }, { 0.0, 0.6, 55, 0.8f } }, 1.0)));
                if (++checked >= 40) break;
            }
            expect (checked >= 40);
            expectEquals (worst, 0.0f, "bit for bit");
        }

        beginTest ("older engines ignore the analog controls");
        {
            Patch on = saw(), off = saw();
            for (auto* p : { &on, &off }) (*p)[P::EngineVersion] = 4.0f;
            on[P::Drift] = 1.0f; on[P::VoiceVariance] = 1.0f; on[P::Warmth] = 1.0f; on[P::UnisonStack] = 1.0f; on[P::AUnison] = 7.0f;
            off[P::AUnison] = 7.0f;
            expectEquals (maxDiff (render (on, { { 0.0, 1.0, 48, 0.8f } }), render (off, { { 0.0, 1.0, 48, 0.8f } })), 0.0f);
        }

        beginTest ("drift moves the pitch slowly; the same note repeats exactly");
        {
            Patch p = saw();
            p[P::EngineVersion] = 5.0f;
            p[P::Drift] = 1.0f;
            const auto a = render (p, { { 0.0, 1.4, 60, 0.8f } }), b = render (p, { { 0.0, 1.4, 60, 0.8f } });
            expectEquals (maxDiff (a, b), 0.0f, "deterministic per note");
            Patch still = p;
            still[P::Drift] = 0.0f;
            expect (maxDiff (a, render (still, { { 0.0, 1.4, 60, 0.8f } })) > 1.0e-3f, "drift changes the sound");
        }

        beginTest ("warmth adds even harmonics to a square (and keeps the level)");
        {
            Patch sq = saw();
            sq[P::EngineVersion] = 5.0f;
            sq[P::ATable] = 3.0f;                               // a square: odd harmonics only
            sq[P::FltCutoff] = 18000.0f;
            const double f0 = 440.0 * std::pow (2.0, (48 - 69) / 12.0);
            const auto dry = render (sq, { { 0.0, 1.2, 48, 0.8f } });
            Patch warm = sq;
            warm[P::Warmth] = 1.0f;
            const auto wet = render (warm, { { 0.0, 1.2, 48, 0.8f } });
            const double before = oddEven (dry, 48000.0, f0), after = oddEven (wet, 48000.0, f0);
            expect (after < before - 6.0, "odd/even " + juce::String (before, 1) + " -> " + juce::String (after, 1) + " dB");
            const double ratio = wet.getRMSLevel (0, 0, wet.getNumSamples()) / std::max (1.0e-9f, dry.getRMSLevel (0, 0, dry.getNumSamples()));
            expect (ratio > 0.6 && ratio < 1.6, "level ratio " + juce::String (ratio, 2));
        }

        beginTest ("Unison Stack x2 doubles the voices, inside the 16 x 7 x 2 budget");
        {
            SynthEngine e;
            e.prepare (48000.0, 512);
            Patch p = saw();
            p[P::EngineVersion] = 5.0f;
            p[P::AUnison] = 7.0f;
            p[P::BOn] = 1.0f;
            p[P::BUnison] = 7.0f;
            p[P::UnisonStack] = 1.0f;
            // 8 stacked notes use 8 x 28 = 224 voices: the ceiling; a ninth starts unstacked.
            for (int n = 0; n < 9; ++n) e.noteOn (40 + n, 0.8f, p);
            std::vector<float> l (64), r (64);
            Transport t;
            t.sampleRate = 48000.0;
            e.render (l.data(), r.data(), 64, p, t);
            expectEquals (e.oscVoicesForTests(), 8 * 28 + 14, "stacked notes give up their stack, never a note");
            const auto stackedRender = render (p, { { 0.0, 1.0, 48, 0.8f } });
            Patch single = p;
            single[P::UnisonStack] = 0.0f;
            expect (maxDiff (stackedRender, render (single, { { 0.0, 1.0, 48, 0.8f } })) > 1.0e-3f, "x2 sounds different");
        }

        beginTest ("analog life allocates nothing on the audio thread");
        {
            SynthEngine e;
            e.prepare (48000.0, 512);
            Patch p = saw();
            p[P::EngineVersion] = 5.0f;
            p[P::Drift] = 0.7f; p[P::VoiceVariance] = 0.7f; p[P::Warmth] = 0.7f; p[P::UnisonStack] = 1.0f; p[P::AUnison] = 5.0f;
            std::vector<float> l (512), r (512);
            Transport t;
            t.sampleRate = 48000.0;
            ScopedAllocCount counter;
            for (int n = 0; n < 4; ++n) e.noteOn (48 + 3 * n, 0.8f, p);
            for (int b = 0; b < 40; ++b) e.render (l.data(), r.data(), 512, p, t);
            expectEquals ((int) counter.count(), 0);
        }
    }
};

static AnalogTests analogTests;
