#include <juce_core/juce_core.h>
#include "TestHelpers.h"
#include "dsp/Fft.h"
#include "dsp/Filter.h"
#include "dsp/Envelope.h"
#include "dsp/Wavetables.h"
#if ! VF_HEADLESS
#include "ui/Visualizers.h"
#endif

using namespace vf;
using namespace vftest;

class DspTests final : public juce::UnitTest
{
public:
    DspTests() : juce::UnitTest ("DSP primitives", "M1") {}

    static double energyAboveHarmonic (const float* frame, int size, int harmonicLimit)
    {
        std::vector<std::complex<double>> buf ((size_t) size);
        for (int i = 0; i < size; ++i)
            buf[(size_t) i] = { frame[i], 0.0 };
        fftInPlace (buf, false);
        double above = 0.0, total = 0.0;
        for (int k = 1; k < size / 2; ++k)
        {
            const double e = std::norm (buf[(size_t) k]);
            total += e;
            if (k > harmonicLimit) above += e;
        }
        return total > 0.0 ? above / total : 0.0;
    }

    void runTest() override
    {
        const auto& wt = Wavetables::get();

        beginTest ("wavetables bounded, finite, band-limited per mip");
        for (int t = 0; t < Wavetables::kNumTables; ++t)
            for (int f = 0; f < Wavetables::kFrames; ++f)
                for (int m = 0; m < Wavetables::kMips; ++m)
                {
                    const float* d = wt.frame (t, f, m);
                    const int size = Wavetables::frameSize (m);
                    float peak = 0.0f;
                    for (int i = -1; i <= size + 2; ++i)
                    {
                        expect (std::isfinite (d[i]));
                        peak = std::max (peak, std::abs (d[i]));
                    }
                    expect (peak <= 1.3f, "table " + juce::String (t) + " frame " + juce::String (f) + " peak " + juce::String (peak));
                    expectWithinAbsoluteError (d[size], d[0], 1e-6f);
                    expectWithinAbsoluteError (d[-1], d[size - 1], 1e-6f);
                    expectWithinAbsoluteError (d[size + 2], d[2], 1e-6f);
                    expect (energyAboveHarmonic (d, size, Wavetables::harmonics (m)) < 1e-9, "mip leaks harmonics");
                    expect (size >= 8 * Wavetables::harmonics (m), "four samples per period of the top harmonic");
                }

        beginTest ("engines 1 and 2 keep the tables from before SQ-02 (saved sets keep their sound)");
        {
            expectEquals (Wavetables::legacyMipFor (20.0, 48000.0), 0);
            expectEquals (Wavetables::legacyMipFor (440.0, 48000.0), 4);         // 1024 >> 4 = 64 harmonics: 28 kHz, folding above 18
            expectEquals (Wavetables::legacyMipFor (20000.0, 48000.0), Wavetables::kLegacyMips - 1);
            // The old read: linear between samples; a 100 Hz saw at mip 0 keeps 1024 harmonics.
            const auto r = wt.legacyReader (0, 3.0f / 7.0f, 0);
            std::vector<float> one (Wavetables::kSize);
            for (int i = 0; i < Wavetables::kSize; ++i) one[(size_t) i] = r.read ((double) i / Wavetables::kSize);
            expect (energyAboveHarmonic (one.data(), Wavetables::kSize, 1024) < 1.0e-9);
            expect (energyAboveHarmonic (one.data(), Wavetables::kSize, 600) > 1.0e-6, "the top harmonics are there");
            expect (std::isfinite (r.read (1.0)) && std::isfinite (r.read (std::nextafter (1.0, 0.0))), "a phase at 1.0 stays in the frame");
        }

        beginTest ("mip selection and blending (SQ-02)");
        expectEquals (Wavetables::mipForFrequency (20.0, 48000.0), 0);
        expect (Wavetables::mipForFrequency (440.0, 48000.0) >= 4);
        expectEquals (Wavetables::harmonics (Wavetables::mipForFrequency (20000.0, 48000.0)), 1);
        for (double sr : { 44100.0, 48000.0, 96000.0 })
        {
            // Every level's top harmonic is safe (aliases at 18 kHz or above), and the blend is continuous in f0.
            int lastMip = 0;
            float lastFade = 0.0f;
            double worstJump = 0.0;
            for (double note = 12.0; note <= 132.0; note += 0.01)
            {
                const double f0 = 440.0 * std::exp2 ((note - 69.0) / 12.0);
                int mip = 0;
                float fade = 0.0f;
                Wavetables::mipBlend (f0, sr, mip, fade);
                expect (Wavetables::harmonics (mip) * f0 <= std::max (sr - 18000.0, 0.5 * sr) * (1.0 + 1.0e-9) || mip == Wavetables::kMips - 1,
                        juce::String (f0) + " Hz at " + juce::String (sr));
                const double position = (double) mip + (double) fade, last = (double) lastMip + (double) lastFade;
                worstJump = std::max (worstJump, std::abs (position - last));
                lastMip = mip;
                lastFade = fade;
            }
            expect (worstJump < 0.02, "blend jumps by " + juce::String (worstJump, 3) + " levels at " + juce::String (sr));
        }

        beginTest ("oscillator pitch accuracy (sine, 440 Hz)");
        {
            Oscillator osc;
            osc.prepare (48000.0);
            FastRandom rng (1);
            osc.reset (Oscillator::PhaseMode::Zero, rng);
            osc.setup (0, 0.0f, 440.0, 1, 0.0f, 0.0f);
            const int n = 48000;
            std::vector<float> l ((size_t) n), r ((size_t) n);
            for (int pos = 0; pos < n; pos += 32)
            {
                osc.setup (0, 0.0f, 440.0, 1, 0.0f, 0.0f);
                osc.render (l.data() + pos, r.data() + pos, 32, 1.0f, 1.0f, nullptr, nullptr, nullptr);
            }
            int crossings = 0;
            for (int i = 1; i < n; ++i)
                if (l[(size_t) i - 1] < 0.0f && l[(size_t) i] >= 0.0f)
                    ++crossings;
            expect (std::abs (crossings - 440) <= 1, "crossings " + juce::String (crossings));
        }

        beginTest ("SVF low-pass attenuates above cutoff");
        {
            auto response = [] (float freq)
            {
                Svf f;
                f.set (prewarp (1000.0f, 48000.0), 1.414f);
                double peak = 0.0;
                for (int i = 0; i < 48000; ++i)
                {
                    const float y = f.tick (std::sin (2.0f * 3.14159265f * freq * (float) i / 48000.0f)).lp;
                    if (i > 24000) peak = std::max (peak, (double) std::abs (y));
                }
                return peak;
            };
            expect (response (100.0f) > 0.9);
            expect (response (10000.0f) < 0.02);
        }

        beginTest ("all filter types stable at max resonance with loud noise");
        for (int type = 0; type <= (int) FilterType::Scream; ++type)
        {
            VoiceFilter f;
            f.prepare (48000.0);
            juce::Random rng (42);
            std::vector<float> l (32), r (32);
            float peak = 0.0f;
            for (int block = 0; block < 48000 * 5 / 32; ++block)
            {
                for (int i = 0; i < 32; ++i) { l[(size_t) i] = rng.nextFloat() * 4.0f - 2.0f; r[(size_t) i] = l[(size_t) i]; }
                const float cutoff = 20.0f + 19000.0f * (float) ((block % 300) / 300.0);
                f.setup ((FilterType) type, cutoff, 1.0f, 1.0f);
                f.process (l.data(), r.data(), 32);
                for (int i = 0; i < 32; ++i)
                {
                    expect (std::isfinite (l[(size_t) i]));
                    peak = std::max (peak, std::abs (l[(size_t) i]));
                }
            }
            expect (peak < 60.0f, "filter " + juce::String (type) + " peak " + juce::String (peak));
        }

        beginTest ("filter models: comb rings at its pitch, diode and scream low-pass, all quiet on silence");
        {
            // Steady-state level of a sine through a filter type.
            auto sineGain = [] (FilterType type, float cutoff, float res, float freq)
            {
                VoiceFilter f;
                f.prepare (48000.0);
                std::vector<float> l (32), r (32);
                double sum = 0.0, in = 0.0;
                for (int block = 0; block < 48000 / 32; ++block)
                {
                    for (int i = 0; i < 32; ++i)
                        l[(size_t) i] = r[(size_t) i] = 0.25f * std::sin (6.2831853f * freq * (float) (block * 32 + i) / 48000.0f);
                    const auto dry = l;
                    f.setup (type, cutoff, res, 0.0f);
                    f.process (l.data(), r.data(), 32);
                    if (block > 750)
                        for (int i = 0; i < 32; ++i) { sum += (double) l[(size_t) i] * l[(size_t) i]; in += (double) dry[(size_t) i] * dry[(size_t) i]; }
                }
                return std::sqrt (sum / in);
            };
            // Comb: harmonics of the cutoff ring, the frequencies between are cut.
            const double onPitch = sineGain (FilterType::Comb, 440.0f, 0.9f, 880.0f);
            const double between = sineGain (FilterType::Comb, 440.0f, 0.9f, 660.0f);
            expect (onPitch > 4.0 * between, "comb peaks at harmonics: " + juce::String (onPitch) + " vs " + juce::String (between));
            for (auto type : { FilterType::Diode, FilterType::Scream })
            {
                const double low = sineGain (type, 600.0f, 0.2f, 100.0f), high = sineGain (type, 600.0f, 0.2f, 8000.0f);
                expect (low > 0.5 && high < 0.1 * low, "type " + juce::String ((int) type) + " low " + juce::String (low) + " high " + juce::String (high));
            }
            for (int type = 0; type <= (int) FilterType::Scream; ++type)
            {
                VoiceFilter f;
                f.prepare (48000.0);
                std::vector<float> l (32, 0.0f), r (32, 0.0f);
                f.setup ((FilterType) type, 440.0f, 1.0f, 1.0f);
                f.process (l.data(), r.data(), 32);
                expectEquals (l[31], 0.0f);
            }
        }

        beginTest ("filter 2: serial band, parallel sum, follow tracks filter 1");
        {
            // Energy of a held saw at a few frequencies (Goertzel), engine only.
            auto bands = [] (const Patch& p)
            {
                const auto out = renderNote (p, 36, 1.0, 1.0);
                std::array<double, 3> e {};
                const float freqs[3] { 131.0f, 1046.0f, 8372.0f };           // harmonics of C2 (65.4 Hz)
                for (int b = 0; b < 3; ++b)
                {
                    const double w = 2.0 * 3.14159265358979 * freqs[b] / 48000.0, c = 2.0 * std::cos (w);
                    double s1 = 0.0, s2 = 0.0;
                    for (int i = 24000; i < 48000; ++i)
                    {
                        const double s0 = out.l[(size_t) i] + c * s1 - s2;
                        s2 = s1; s1 = s0;
                    }
                    e[(size_t) b] = s1 * s1 + s2 * s2 - c * s1 * s2;
                }
                return e;
            };
            auto p = Patch::defaults();
            p[P::AmpS] = 1.0f; p[P::FltEnvAmt] = 0.0f; p[P::FltKeytrack] = 0.0f;
            p[P::FltType] = (float) FilterType::LP24; p[P::FltCutoff] = 3000.0f; p[P::FltRes] = 0.0f;
            const auto lpOnly = bands (p);
            p[P::Flt2On] = 1.0f; p[P::Flt2Type] = (float) FilterType::HP; p[P::Flt2Cutoff] = 700.0f; p[P::Flt2Res] = 0.0f;
            const auto serial = bands (p);
            expect (serial[0] < 0.05 * lpOnly[0], "serial HP removes the lows");
            expect (serial[1] > 0.3 * lpOnly[1], "serial keeps the band");
            expect (serial[2] < 0.2 * lpOnly[1], "serial LP still removes the highs");
            p[P::FltRouting] = (float) FilterRouting::Parallel;
            p[P::FltCutoff] = 300.0f; p[P::Flt2Cutoff] = 5000.0f;
            const auto parallel = bands (p);
            expect (parallel[0] > 0.3 * lpOnly[0], "parallel keeps the lows (LP)");
            expect (parallel[2] > 10.0 * lpOnly[2], "parallel keeps the highs (HP)");
            expect (parallel[1] < 0.1 * lpOnly[1], "parallel LP 300 + HP 5k dips the middle");

            // Follow: filter 1's envelope opening moves filter 2 too.
            auto q = Patch::defaults();
            q[P::AmpS] = 1.0f; q[P::FltKeytrack] = 0.0f; q[P::FltType] = (float) FilterType::LP12; q[P::FltCutoff] = 20000.0f;
            q[P::FltEnvAmt] = 1.0f; q[P::FltA] = 0.001f; q[P::FltD] = 5.0f; q[P::FltS] = 1.0f;
            q[P::Flt2On] = 1.0f; q[P::Flt2Type] = (float) FilterType::LP24; q[P::Flt2Cutoff] = 150.0f;
            const auto fixed = bands (q);
            q[P::Flt2Follow] = 1.0f;
            const auto following = bands (q);
            expect (following[1] > 10.0 * fixed[1], "filter 2 opens with filter 1's envelope when following");
        }

        beginTest ("ADSR timing");
        {
            Envelope e;
            e.prepare (48000.0);
            e.setParams (0.1f, 0.2f, 0.5f, 0.3f);
            e.noteOn();
            int attackSamples = 0;
            while (e.getStage() == Envelope::Stage::Attack && attackSamples < 48000) { e.next(); ++attackSamples; }
            expectWithinAbsoluteError ((double) attackSamples / 48000.0, 0.1, 0.01);
            for (int i = 0; i < 48000; ++i) e.next();
            expectWithinAbsoluteError (e.value(), 0.5f, 0.01f);
            e.noteOff();
            int releaseSamples = 0;
            while (e.isActive() && releaseSamples < 480000) { e.next(); ++releaseSamples; }
            expect (releaseSamples > (int) (0.3 * 48000 * 0.8) && releaseSamples < (int) (0.3 * 48000 * 2.2),
                    "release samples " + juce::String (releaseSamples));
        }

        beginTest ("filters (SQ-04): SVF morph LP -> BP -> HP; engine 3 keeps the bass and lets the ladder ring; engine 2 as before");
        {
            constexpr double sr = 48000.0;
            // Steady level of a sine through a filter (1 kHz cutoff), dB re the input.
            auto gainDb = [] (FilterType type, double hz, float res, int engine, float morph = 0.0f)
            {
                VoiceFilter f;
                f.prepare (sr);
                const int n = 24000;
                std::vector<float> l ((size_t) n), r ((size_t) n);
                for (int i = 0; i < n; ++i) l[(size_t) i] = r[(size_t) i] = (float) (0.01 * std::sin (2.0 * 3.14159265358979 * hz * i / sr));
                for (int pos = 0; pos < n; pos += 64)
                {
                    f.setup (type, 1000.0f, res, 0.0f, engine, morph);
                    f.process (l.data() + pos, r.data() + pos, 64);
                }
                double e = 0.0;
                for (int i = n / 2; i < n; ++i) e += (double) l[(size_t) i] * l[(size_t) i];
                return 20.0 * std::log10 (std::sqrt (e / (n / 2)) / (0.01 / std::sqrt (2.0)));
            };
            // Morph on LP12: 0 = the low-pass, 0.5 = a band-pass (unity at the cutoff, both sides down), 1 = a high-pass.
            expect (std::abs (gainDb (FilterType::LP12, 100.0, 0.0f, 3, 0.0f)) < 0.2 && gainDb (FilterType::LP12, 10000.0, 0.0f, 3, 0.0f) < -30.0);
            expect (std::abs (gainDb (FilterType::LP12, 1000.0, 0.0f, 3, 0.5f)) < 0.5, "BP at the cutoff");
            expect (gainDb (FilterType::LP12, 100.0, 0.0f, 3, 0.5f) < -10.0 && gainDb (FilterType::LP12, 10000.0, 0.0f, 3, 0.5f) < -10.0, "a wide (Q 0.5) band-pass at zero resonance");
            expect (gainDb (FilterType::LP12, 100.0, 0.0f, 3, 1.0f) < -30.0 && std::abs (gainDb (FilterType::LP12, 10000.0, 0.0f, 3, 1.0f)) < 0.5);
           #if ! VF_HEADLESS   // the display is UI code
            // The FILTER display draws what plays (engine 3, morph): within 1 dB of the measured level.
            for (auto [type, res, morph] : std::initializer_list<std::tuple<FilterType, float, float>> {
                     { FilterType::LP12, 0.6f, 0.0f }, { FilterType::LP12, 0.3f, 0.3f }, { FilterType::LP12, 0.3f, 0.8f },
                     { FilterType::LP24, 0.7f, 0.0f }, { FilterType::Ladder, 0.6f, 0.0f } })
                for (double hz : { 50.0, 400.0, 1000.0, 2500.0 })
                {
                    const double shown = ui::FilterDisplay::responseDb (type, 1000.0f, res, (float) hz, 3, morph);
                    const double heard = gainDb (type, hz, res, 3, morph);
                    expect (std::abs (shown - heard) < 1.0, "type " + juce::String ((int) type) + " res " + juce::String (res) + " morph "
                            + juce::String (morph) + " at " + juce::String (hz) + " Hz: shown " + juce::String (shown, 2) + ", heard " + juce::String (heard, 2));
                }
           #endif
            // Other types ignore the morph.
            expectWithinAbsoluteError (gainDb (FilterType::LP24, 100.0, 0.3f, 3, 0.8f), gainDb (FilterType::LP24, 100.0, 0.3f, 3, 0.0f), 1.0e-6);
            // Bass at resonance 0.9 re resonance 0: kept on engine 3 (Ladder, LP12, LP24); engine 2's Ladder drops ~6 dB.
            for (auto type : { FilterType::Ladder, FilterType::LP12, FilterType::LP24 })
            {
                const double kept = gainDb (type, 50.0, 0.9f, 3) - gainDb (type, 50.0, 0.0f, 3);
                expect (std::abs (kept) < 0.5, "engine 3 keeps the bass, type " + juce::String ((int) type) + ": " + juce::String (kept, 2) + " dB");
            }
            const double dropped = gainDb (FilterType::Ladder, 50.0, 0.9f, 2) - gainDb (FilterType::Ladder, 50.0, 0.0f, 2);
            expect (dropped < -4.0, "engine 2's ladder as before: " + juce::String (dropped, 2) + " dB");
            // Self-oscillation at full resonance: engine 3's ladder rings on after a burst, engine 2's dies away.
            auto ringDb = [this] (int engine)
            {
                VoiceFilter f;
                f.prepare (sr);
                const int n = 96000;
                std::vector<float> l ((size_t) n, 0.0f), r ((size_t) n, 0.0f);
                for (int i = 0; i < 4800; ++i) l[(size_t) i] = r[(size_t) i] = (float) (0.5 * (2.0 * std::fmod (110.0 * i / sr, 1.0) - 1.0));
                for (int pos = 0; pos < n; pos += 64)
                {
                    f.setup (FilterType::Ladder, 1000.0f, 1.0f, 0.0f, engine);
                    f.process (l.data() + pos, r.data() + pos, 64);
                }
                double e = 0.0, peak = 0.0;
                for (int i = n - 24000; i < n; ++i) { e += (double) l[(size_t) i] * l[(size_t) i]; peak = std::max (peak, (double) std::abs (l[(size_t) i])); }
                expect (peak < 2.0, "bounded");
                return 10.0 * std::log10 (e / 24000.0 + 1.0e-30);
            };
            expect (ringDb (3) > -40.0, "engine 3 ladder self-oscillates: " + juce::String (ringDb (3), 1) + " dB");
            expect (ringDb (2) < -100.0, "engine 2 ladder dies away: " + juce::String (ringDb (2), 1) + " dB");
        }

        beginTest ("unison phase modes and detune curves (SQ-03)");
        {
            // Start of a 7-voice saw against its 1 s mean, per phase mode (the steady level is the same for all).
            auto startDb = [] (Oscillator::PhaseMode mode)
            {
                Oscillator osc;
                osc.prepare (48000.0);
                FastRandom rng (5);
                osc.reset (mode, rng);
                constexpr int n = 480000;                     // 10 s: the stack beats for seconds (as the SQ harness)
                std::vector<float> l (n, 0.0f), r (n, 0.0f);
                for (int pos = 0; pos < n; pos += 32)
                {
                    osc.setup (0, 3.0f / 7.0f, 130.8, 7, 0.2f, 0.0f);
                    osc.render (l.data() + pos, r.data() + pos, 32, 1.0f, 1.0f, nullptr, nullptr, nullptr);
                }
                auto rmsOf = [&l] (int from, int to) { double e = 0.0; for (int i = from; i < to; ++i) e += (double) l[(size_t) i] * l[(size_t) i]; return std::sqrt (e / (to - from)); };
                return 20.0 * std::log10 (rmsOf (0, 480) / rmsOf (24000, n));
            };
            expect (std::abs (startDb (Oscillator::PhaseMode::Spread)) < 1.5, "Reset (spread): " + juce::String (startDb (Oscillator::PhaseMode::Spread), 2) + " dB");
            expect (startDb (Oscillator::PhaseMode::Zero) > 6.0, "all at 0 (the old Reset) starts 8 dB up: " + juce::String (startDb (Oscillator::PhaseMode::Zero), 2));
            // Random repeats with the same seed; Free keeps the phases.
            {
                Oscillator a, b;
                a.prepare (48000.0);
                b.prepare (48000.0);
                FastRandom ra (9), rb (9);
                a.reset (Oscillator::PhaseMode::Random, ra);
                b.reset (Oscillator::PhaseMode::Random, rb);
                std::vector<float> la (64, 0.0f), lb (64, 0.0f), rr (64, 0.0f);
                a.setup (0, 0.4f, 220.0, 3, 0.3f, 0.0f);
                b.setup (0, 0.4f, 220.0, 3, 0.3f, 0.0f);
                a.render (la.data(), rr.data(), 64, 1.0f, 1.0f, nullptr, nullptr, nullptr);
                b.render (lb.data(), rr.data(), 64, 1.0f, 1.0f, nullptr, nullptr, nullptr);
                expect (la == lb, "Random is seeded: the same seed, the same start");
                // Free: the next note continues where the last one stopped.
                FastRandom rf (1);
                std::vector<float> before (64, 0.0f), after (64, 0.0f), cont (64, 0.0f);
                Oscillator f, g;
                f.prepare (48000.0); g.prepare (48000.0);
                f.reset (Oscillator::PhaseMode::Zero, rf); g.reset (Oscillator::PhaseMode::Zero, rf);
                f.setup (0, 0.0f, 220.0, 1, 0.0f, 0.0f); g.setup (0, 0.0f, 220.0, 1, 0.0f, 0.0f);
                f.render (before.data(), rr.data(), 64, 1.0f, 1.0f, nullptr, nullptr, nullptr);
                g.render (before.data(), rr.data(), 64, 1.0f, 1.0f, nullptr, nullptr, nullptr);
                f.reset (Oscillator::PhaseMode::Free, rf);
                f.setup (0, 0.0f, 220.0, 1, 0.0f, 0.0f);
                f.render (after.data(), rr.data(), 64, 1.0f, 1.0f, nullptr, nullptr, nullptr);
                g.setup (0, 0.0f, 220.0, 1, 0.0f, 0.0f);
                g.render (cont.data(), rr.data(), 64, 1.0f, 1.0f, nullptr, nullptr, nullptr);
                expect (after == cont, "Free runs on");
            }
            // Detune curves: Linear and Exponential are symmetric around the note and reach the maximum at the outer
            // voices; Exponential packs the centre tighter than Linear; Super keeps the law it had.
            for (int n = 2; n <= Oscillator::kMaxUnison; ++n)
                for (int u = 0; u < n; ++u)
                    for (auto curve : { Oscillator::DetuneCurve::Linear, Oscillator::DetuneCurve::Exponential })
                    {
                        const double here = Oscillator::detuneShape (curve, u, n), mirror = Oscillator::detuneShape (curve, n - 1 - u, n);
                        expect (std::abs (here + mirror) < 1.0e-12, "symmetric: " + juce::String (n) + " voices, voice " + juce::String (u));
                        if (u == 0) expect (std::abs (here + 1.0) < 1.0e-12, "outer voice at the maximum");
                    }
            expect (std::abs (Oscillator::detuneShape (Oscillator::DetuneCurve::Exponential, 4, 7))
                    < std::abs (Oscillator::detuneShape (Oscillator::DetuneCurve::Linear, 4, 7)), "Exponential: a tighter centre");
            expectWithinAbsoluteError (Oscillator::detuneShape (Oscillator::DetuneCurve::Super, 6, 7), 1.0 - 0.009, 1.0e-12);
            expectWithinAbsoluteError (Oscillator::detuneShape (Oscillator::DetuneCurve::Super, 1, 7),
                                       (-2.0 / 3.0) * (0.6 + 0.4 * (2.0 / 3.0)) + 0.031, 1.0e-12);
        }

        beginTest ("envelope curves (SQ-05): every curve keeps its stage time; fades and restarts are smooth");
        {
            constexpr double sr = 48000.0;
            for (float curve : { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f })
            {
                Envelope e;
                e.prepare (sr);
                e.setParams (0.1f, 0.2f, 0.5f, 0.3f, curve, curve, curve);
                e.noteOn();
                int attack = 0;
                while (e.getStage() == Envelope::Stage::Attack && attack < 48000) { e.next(); ++attack; }
                expectWithinAbsoluteError ((double) attack / sr, 0.1, 0.002, "attack curve " + juce::String (curve));
                // Decay covers 99 % of its span (1 -> 0.5) in its time (or reaches the sustain earlier when nearly linear).
                int decay = 0;
                while (e.value() > 0.5f + 0.005f && decay < 48000) { e.next(); ++decay; }
                expect (decay <= (int) (0.2 * sr * 1.03), "decay curve " + juce::String (curve) + ": " + juce::String (decay / sr, 3) + " s");
                expect (decay >= (int) (0.2 * sr * 0.6), "decay curve " + juce::String (curve) + ": " + juce::String (decay / sr, 3) + " s");
                for (int i = 0; i < 24000; ++i) e.next();
                e.noteOff();
                int release = 0;
                while (e.value() > 0.005f && release < 480000) { e.next(); ++release; }
                expect (std::abs ((double) release / sr - 0.3) < 0.3 * 0.05 || (curve < 0.5f && release <= (int) (0.3 * sr * 1.05)),
                        "release curve " + juce::String (curve) + ": " + juce::String (release / sr, 3) + " s");
            }
            // A curve at 0.5 / 1 / 1 is the envelope before SQ-05 (target 1.3, plain exponentials).
            {
                Envelope e;
                e.prepare (sr);
                e.setParams (0.01f, 0.1f, 0.3f, 0.2f);
                e.noteOn();
                std::vector<float> curve;
                for (int i = 0; i < 9600; ++i) curve.push_back (e.next());
                float peak = 0.0f;
                for (float v : curve) peak = std::max (peak, v);
                expect (peak <= 1.0f + 1.0e-6f, "no overshoot above 1: " + juce::String (peak, 6));
            }
            // kill: 2 ms (steal) and 5 ms (transport stop), monotonic, then silent.
            for (float ms : { 2.0f, 5.0f })
            {
                Envelope e;
                e.prepare (sr);
                e.setParams (0.001f, 0.1f, 1.0f, 1.0f);
                e.noteOn();
                for (int i = 0; i < 4800; ++i) e.next();
                e.kill (ms);
                float previous = 1.0f;
                bool monotonic = true;
                int samples = 0;
                while (e.isActive() && samples < 48000)
                {
                    const float v = e.next();
                    monotonic = monotonic && v <= previous + 1.0e-6f;
                    previous = v;
                    ++samples;
                }
                expect (monotonic, juce::String (ms) + " ms fade falls steadily");
                expect (samples >= (int) (ms * 0.001 * sr) && samples <= (int) ((ms + 0.5) * 0.001 * sr),
                        juce::String (ms) + " ms fade: " + juce::String (samples) + " samples");
            }
            // A second restart, and a kill, inside the 0.5 ms blend: from the gain it was giving, no step (review I3).
            for (bool killIt : { false, true })
            {
                Envelope e;
                e.prepare (sr);
                e.setParams (0.002f, 0.1f, 1.0f, 0.5f);
                e.noteOn();
                for (int i = 0; i < 4800; ++i) e.next();
                e.noteOff();
                float previous = 0.0f;
                for (int i = 0; i < 2400; ++i) previous = e.next();
                e.noteOn();
                for (int i = 0; i < 8; ++i) previous = e.next();
                if (killIt) e.kill (2.0f); else e.noteOn();
                float worst = 0.0f;
                for (int i = 0; i < 96; ++i)
                {
                    const float v = e.next();
                    worst = std::max (worst, std::abs (v - previous));
                    previous = v;
                }
                expect (worst < 0.03f, (killIt ? "kill" : "second restart") + juce::String (" inside a blend steps by ") + juce::String (worst, 4));
            }
            // A restart while sounding (Mono retrigger): no step, and the 0.5 ms blend keeps the slope gentle.
            {
                Envelope e;
                e.prepare (sr);
                e.setParams (0.002f, 0.1f, 1.0f, 0.5f);
                e.noteOn();
                for (int i = 0; i < 4800; ++i) e.next();
                e.noteOff();
                float previous = 0.0f;
                for (int i = 0; i < 2400; ++i) previous = e.next();
                e.noteOn();
                float worst = 0.0f;
                for (int i = 0; i < 48; ++i)
                {
                    const float v = e.next();
                    worst = std::max (worst, std::abs (v - previous));
                    previous = v;
                }
                expect (worst < 0.02f, "restart steps by " + juce::String (worst, 4) + " a sample");
            }
        }

        beginTest ("synced LFO follows host ppq");
        {
            Lfo lfo;
            lfo.prepare (48000.0, 7);
            auto t = makeTransport();
            t.ppqAtStart = 0.25;                   // quarter of a 1/4-note cycle
            const float v = lfo.tick (32, t, 0, LfoShape::Saw, true, 1.0f, 7);
            expectWithinAbsoluteError (v, 1.0f - 2.0f * 0.25f, 1e-3f);
        }
    }
};

static DspTests dspTests;
