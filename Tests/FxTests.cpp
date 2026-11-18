#include <juce_core/juce_core.h>
#include "TestHelpers.h"

using namespace vf;
using namespace vftest;

class FxTests final : public juce::UnitTest
{
public:
    FxTests() : juce::UnitTest ("Effects", "M1") {}

    void runTest() override
    {
        beginTest ("silence in -> silence out (all effects on, no reverb)");
        {
            auto p = Patch::defaults();
            p[P::DrvOn] = 1; p[P::MfxOn] = 1; p[P::GfxOn] = 1; p[P::DlyOn] = 1; p[P::RevOn] = 0; p[P::PumpOn] = 1; p[P::SqOn] = 1;
            FxChain fx;
            fx.prepare (48000.0, 64);
            auto t = makeTransport();
            Stereo out (48000);
            for (int pos = 0; pos < 48000; pos += 64)
                fx.process (out.l.data() + pos, out.r.data() + pos, 64, p, t);
            expect (out.peak() < 1.0e-5f, "peak " + juce::String (out.peak()));
        }

        beginTest ("reverb tail decays to < -90 dB within 30 s at max decay");
        {
            auto p = Patch::defaults();
            p[P::RevOn] = 1; p[P::RevDecay] = 20.0f; p[P::RevMix] = 1.0f; p[P::RevSize] = 1.0f;
            Reverb rev;
            rev.prepare (48000.0, 64);
            std::vector<float> l (64), r (64);
            float tailPeak = 0.0f;
            for (int block = 0; block < 48000 * 32 / 64; ++block)
            {
                std::fill (l.begin(), l.end(), 0.0f);
                std::fill (r.begin(), r.end(), 0.0f);
                if (block == 0) { l[0] = 1.0f; r[0] = 1.0f; }
                rev.process (l.data(), r.data(), 64, p);
                if (block > 48000 * 30 / 64)
                    for (int i = 0; i < 64; ++i) tailPeak = std::max (tailPeak, std::abs (l[(size_t) i]));
            }
            expect (tailPeak < 3.2e-5f, "tail peak " + juce::String (tailPeak));
        }

        beginTest ("pump ducks on the beat and recovers");
        {
            expectGreaterThan (Pump::shape (0.02, 0.5f), 0.8f);
            expectEquals (Pump::shape (0.95, 0.5f), 0.0f);
            expectLessThan (Pump::shape (0.001, 0.5f), 0.2f);   // tiny attack, no click
        }

        beginTest ("delay time matches tempo division (1/4 at 120 BPM = 24000 samples)");
        {
            auto p = Patch::defaults();
            p[P::DlyOn] = 1; p[P::DlyDiv] = 7; p[P::DlyMix] = 1.0f; p[P::DlyFeedback] = 0.0f; p[P::DlyPingPong] = 0; p[P::DlyTone] = 1.0f;
            Delay d;
            d.prepare (48000.0, 64);
            auto t = makeTransport();
            std::vector<float> l (64), r (64);
            int peakAt = -1; float best = 0.0f;
            for (int block = 0; block < 1000; ++block)
            {
                std::fill (l.begin(), l.end(), 0.0f);
                std::fill (r.begin(), r.end(), 0.0f);
                if (block == 20) { l[0] = 1.0f; r[0] = 1.0f; }     // after the 12 ms enable ramp
                d.process (l.data(), r.data(), 64, p, t);
                for (int i = 0; i < 64; ++i)
                {
                    const int at = block * 64 + i;
                    if (at > 20 * 64 + 100 && std::abs (l[(size_t) i]) > best) { best = std::abs (l[(size_t) i]); peakAt = at; }
                }
            }
            expect (std::abs (peakAt - (20 * 64 + 24000)) <= 3, "echo at " + juce::String (peakAt));
        }

        beginTest ("drive latency is constant and reported");
        {
            Drive d;
            d.prepare (48000.0, 64);
            expect (d.latencySamples() >= 0 && d.latencySamples() < 16);
        }

        beginTest ("output limiter holds the ceiling");
        {
            auto p = Patch::defaults();
            p[P::MasterGain] = 6.0f;
            Output o;
            o.prepare (48000.0, 64);
            std::vector<float> l (64), r (64);
            float peak = 0.0f;
            for (int block = 0; block < 200; ++block)
            {
                for (int i = 0; i < 64; ++i) { l[(size_t) i] = 3.0f * std::sin ((float) (block * 64 + i) * 0.05f); r[(size_t) i] = l[(size_t) i]; }
                o.process (l.data(), r.data(), 64, p);
                for (int i = 0; i < 64; ++i) peak = std::max (peak, std::abs (l[(size_t) i]));
            }
            expect (peak <= 1.0f, "peak " + juce::String (peak));
        }

        beginTest ("mono bass removes low stereo content (engine 1: in Output)");
        {
            auto p = Patch::defaults();
            p[P::EngineVersion] = 1.0f;                     // engine 2's Mono bass is FxChain's voice-bus stage
            p[P::OutMonoBass] = 1.0f;
            p[P::MasterGain] = 0.0f;
            Output o;
            o.prepare (48000.0, 64);
            std::vector<float> l (64), r (64);
            double side = 0.0;
            for (int block = 0; block < 1500; ++block)
            {
                for (int i = 0; i < 64; ++i)
                {
                    const float s = 0.3f * std::sin (2.0f * 3.14159265f * 50.0f * (float) (block * 64 + i) / 48000.0f);
                    l[(size_t) i] = s; r[(size_t) i] = -s;      // pure side at 50 Hz
                }
                o.process (l.data(), r.data(), 64, p);
                if (block > 750)
                    for (int i = 0; i < 64; ++i) side += std::abs (l[(size_t) i] - r[(size_t) i]);
            }
            expect (side / (749.0 * 64.0) < 0.15, "residual side " + juce::String (side / (749.0 * 64.0)));
        }

        // Output gain (dB) of a sine in the side (or mid) channel, measured over the second of two seconds.
        auto outputGainDb = [] (double sr, double hz, bool side, bool monoBass, float width, int engine = 2)
        {
            auto p = Patch::defaults();
            p[P::OutMonoBass] = monoBass ? 1.0f : 0.0f;
            p[P::OutWidth] = width;
            p[P::MasterGain] = 0.0f;
            p[P::EngineVersion] = (float) engine;
            Output o;
            o.prepare (sr, 64);
            const int total = (int) sr * 2;
            std::vector<float> l (64), r (64), x (64);
            double in = 0.0, out = 0.0;
            for (int pos = 0; pos < total; pos += 64)
            {
                for (int i = 0; i < 64; ++i)
                {
                    x[(size_t) i] = 0.25f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * hz * (pos + i) / sr);
                    l[(size_t) i] = x[(size_t) i];
                    r[(size_t) i] = side ? -x[(size_t) i] : x[(size_t) i];
                }
                o.process (l.data(), r.data(), 64, p);
                if (pos >= total / 2)
                    for (int i = 0; i < 64; ++i)
                    {
                        const double y = 0.5 * (side ? l[(size_t) i] - r[(size_t) i] : l[(size_t) i] + r[(size_t) i]);
                        in += (double) x[(size_t) i] * x[(size_t) i];
                        out += y * y;
                    }
            }
            return 10.0 * std::log10 (out / in);
        };

        // Engine 2's Mono bass (the voice-bus stage): side gain (dB) of a sine, over the second of two seconds.
        auto stageSideDb = [] (double sr, double hz)
        {
            MonoBassStage stage;
            stage.prepare (sr);
            const int total = (int) sr * 2;
            std::vector<float> l (64), r (64);
            double in = 0.0, out = 0.0;
            for (int pos = 0; pos < total; pos += 64)
            {
                for (int i = 0; i < 64; ++i)
                {
                    l[(size_t) i] = 0.25f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * hz * (pos + i) / sr);
                    r[(size_t) i] = -l[(size_t) i];
                    if (pos >= total / 2) in += (double) l[(size_t) i] * l[(size_t) i];
                }
                stage.process (l.data(), r.data(), 64, true);
                if (pos >= total / 2)
                    for (int i = 0; i < 64; ++i) out += 0.25 * (double) (l[(size_t) i] - r[(size_t) i]) * (l[(size_t) i] - r[(size_t) i]);
            }
            return 10.0 * std::log10 (out / in);
        };

        beginTest ("SQ-06: mono bass (engine 2) keeps the side >= 50 dB down below 120 Hz, flat from 220 Hz; the mid is untouched");
        {
            for (double sr : { 44100.0, 48000.0, 96000.0, 192000.0 })
            {
                for (double hz : { 25.0, 50.0, 80.0, 100.0, 110.0, 118.0 })
                {
                    const double g = stageSideDb (sr, hz);
                    expect (g < -49.0, juce::String (sr) + " Hz: side at " + juce::String (hz) + " Hz " + juce::String (g, 1) + " dB");
                }
                for (double hz : { 220.0, 1000.0, 8000.0 })
                {
                    const double g = stageSideDb (sr, hz);
                    expect (std::abs (g) < 0.1, juce::String (sr) + " Hz: side at " + juce::String (hz) + " Hz " + juce::String (g, 2) + " dB");
                }
            }
            // The mid passes sample for sample (kicks and 808s keep their shape): a mono signal comes out unchanged.
            MonoBassStage stage;
            stage.prepare (48000.0);
            std::vector<float> l (64), r (64);
            float worst = 0.0f;
            for (int pos = 0; pos < 48000; pos += 64)
            {
                std::array<float, 64> x {};
                for (int i = 0; i < 64; ++i)
                    x[(size_t) i] = l[(size_t) i] = r[(size_t) i]
                        = 0.3f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 50.0 * (pos + i) / 48000.0 * (1.0 + (pos + i) / 48000.0));
                stage.process (l.data(), r.data(), 64, true);
                for (int i = 0; i < 64; ++i) worst = std::max (worst, std::abs (l[(size_t) i] - x[(size_t) i]) + std::abs (r[(size_t) i] - x[(size_t) i]));
            }
            expect (worst < 1.0e-6f, "mono signal changed by " + juce::String (worst));
        }

        beginTest ("SQ-06: engine 1 (older sets) keeps the original mono bass filter");
        {
            const double at110 = outputGainDb (48000.0, 110.0, true, true, 1.0f, 1);
            expect (at110 > -10.0 && at110 < -5.0, "engine 1 side at 110 Hz " + juce::String (at110, 1) + " dB (two Butterworth sections: -7.7)");
            const double wide = outputGainDb (48000.0, 40.0, true, false, 2.0f, 1);
            expect (std::abs (wide - 6.02) < 0.1, "engine 1 width 2 at 40 Hz " + juce::String (wide, 2) + " dB");
        }

        beginTest ("SQ-06: widening without mono bass adds side only above 120 Hz; narrowing is unchanged");
        {
            const double low = outputGainDb (48000.0, 40.0, true, false, 2.0f);
            const double high = outputGainDb (48000.0, 2000.0, true, false, 2.0f);
            const double narrow = outputGainDb (48000.0, 40.0, true, false, 0.5f);
            expect (low < 0.5, "width 2 at 40 Hz " + juce::String (low, 2) + " dB");
            expect (std::abs (high - 6.02) < 0.1, "width 2 at 2 kHz " + juce::String (high, 2) + " dB");
            expect (std::abs (narrow + 6.02) < 0.05, "width 0.5 at 40 Hz " + juce::String (narrow, 2) + " dB");
        }

        // Click energy: > 5 kHz (4th-order high-pass) re the signal's RMS, in dB, over a window.
        auto clickDb = [] (const std::vector<float>& y, size_t from, size_t to)
        {
            Svf hp[2];
            for (auto& h : hp) h.set (prewarp (5000.0f, 48000.0), 1.41421356f);
            double peak = 0.0, energy = 0.0;
            for (size_t i = 0; i < y.size(); ++i)
            {
                const float h = hp[1].tick (hp[0].tick (y[i]).hp).hp;
                if (i >= from && i < to) peak = std::max (peak, (double) std::abs (h));
                energy += (double) y[i] * y[i];
            }
            const double rms = std::sqrt (energy / (double) y.size());
            return 20.0 * std::log10 (std::max (peak, 1.0e-12) / rms);
        };

        beginTest ("SQ-06: switching mono bass on and off while the bass plays does not click");
        {
            MonoBassStage stage;
            stage.prepare (48000.0);
            std::vector<float> l (64), r (64), heard;
            for (int pos = 0; pos < 48000 * 2; pos += 64)
            {
                const bool on = pos < 48000 || pos >= 48000 + 24000;    // off at 1 s, on again at 1.5 s
                for (int i = 0; i < 64; ++i)
                {
                    const double t = (pos + i) / 48000.0;
                    l[(size_t) i] = 0.4f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 55.0 * t);
                    r[(size_t) i] = 0.4f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 55.0 * t + 1.2);   // wide bass
                }
                stage.process (l.data(), r.data(), 64, on);
                heard.insert (heard.end(), l.begin(), l.end());
            }
            const double click = clickDb (heard, 48000 - 480, 48000 * 2);
            expect (click < -60.0, "mono bass toggle: " + juce::String (click, 1) + " dB above 5 kHz");
        }

        // One effect at full mix (engine 1 or 2) on a mono 30 Hz tone that stops after 1.5 s: the side below 120 Hz while
        // it plays and the bass left in the tail (100-600 ms after it stops), both re the tone, in dB.
        struct LowEnd { double side, tail; };
        auto lowEnd = [] (const std::function<void (Patch&)>& set, int engine)
        {
            auto p = Patch::defaults();
            p[P::DrvOn] = 0; p[P::SqOn] = 0; p[P::MfxOn] = 0; p[P::GfxOn] = 0; p[P::DlyOn] = 0; p[P::RevOn] = 0; p[P::PumpOn] = 0;
            p[P::OutMonoBass] = 0;
            p[P::MasterGain] = 0.0f;
            p[P::EngineVersion] = (float) engine;
            set (p);
            FxChain fx;
            fx.prepare (48000.0, 64);
            auto t = makeTransport();
            Svf lp[2][2];
            for (auto& ch : lp) for (auto& f : ch) f.set (prewarp (120.0f, 48000.0), 1.41421356f);
            std::vector<float> l (64), r (64);
            double tone = 0.0, side = 0.0, tail = 0.0;
            int toneN = 0, sideN = 0, tailN = 0;
            const int stop = 72000;
            for (int pos = 0; pos < 48000 * 3; pos += 64)
            {
                for (int i = 0; i < 64; ++i)
                    l[(size_t) i] = r[(size_t) i] = pos + i < stop
                        ? 0.2f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 30.0 * (pos + i) / 48000.0) : 0.0f;
                fx.process (l.data(), r.data(), 64, p, t);
                for (int i = 0; i < 64; ++i)
                {
                    const int n = pos + i;
                    const float lo = lp[0][1].tick (lp[0][0].tick (l[(size_t) i]).lp).lp, ro = lp[1][1].tick (lp[1][0].tick (r[(size_t) i]).lp).lp;
                    if (n < stop) { tone += 0.04 * 0.5; ++toneN; }
                    if (n > 48000 && n < stop) { side += 0.25 * (lo - ro) * (lo - ro); ++sideN; }
                    if (n > stop + 4800 && n < stop + 28800) { tail += 0.25 * (lo + ro) * (lo + ro) + 0.25 * (lo - ro) * (lo - ro); ++tailN; }
                }
            }
            const double ref = tone / toneN;
            return LowEnd { 10.0 * std::log10 (std::max (side / sideN, 1.0e-20) / ref), 10.0 * std::log10 (std::max (tail / tailN, 1.0e-20) / ref) };
        };

        beginTest ("SQ-06: below 120 Hz the effects add no stereo and no tail (engine 2; engine 1 logged)");
        {
            struct Case { juce::String name; std::function<void (Patch&)> set; };
            const std::vector<Case> cases {
                { "hall", [] (Patch& p) { p[P::RevOn] = 1; p[P::RevMix] = 1.0f; p[P::RevDecay] = 6.0f; p[P::RevSize] = 1.0f; } },
                { "hall 30 %", [] (Patch& p) { p[P::RevOn] = 1; p[P::RevMix] = 0.3f; p[P::RevDecay] = 6.0f; } },
                { "spring", [] (Patch& p) { p[P::RevOn] = 1; p[P::RevType] = 3; p[P::RevMix] = 1.0f; } },
                { "ping-pong", [] (Patch& p) { p[P::DlyOn] = 1; p[P::DlyMix] = 1.0f; p[P::DlyFeedback] = 0.7f; p[P::DlyPingPong] = 1; } },
                { "tape delay", [] (Patch& p) { p[P::DlyOn] = 1; p[P::DlyMode] = 1; p[P::DlyMix] = 1.0f; p[P::DlyFeedback] = 0.6f; } },
                { "chorus", [] (Patch& p) { p[P::MfxOn] = 1; p[P::MfxMix] = 1.0f; p[P::MfxDepth] = 1.0f; } },
                { "flanger", [] (Patch& p) { p[P::MfxOn] = 1; p[P::MfxMode] = 2; p[P::MfxMix] = 1.0f; p[P::MfxDepth] = 1.0f; p[P::MfxFeedback] = 0.7f; } },
                { "tape wobble", [] (Patch& p) { p[P::MfxOn] = 1; p[P::MfxMode] = 4; p[P::MfxMix] = 1.0f; p[P::MfxDepth] = 1.0f; } },
                { "granular", [] (Patch& p) { p[P::GfxOn] = 1; p[P::GfxMix] = 1.0f; p[P::GfxSpray] = 1.0f; } },
            };
            juce::StringArray report;
            for (const auto& c : cases)
            {
                const auto e2 = lowEnd (c.set, 2), e1 = lowEnd (c.set, 1);
                report.add (c.name + " side " + juce::String (e1.side, 0) + " -> " + juce::String (e2.side, 0)
                            + ", tail " + juce::String (e1.tail, 0) + " -> " + juce::String (e2.tail, 0));
                expect (e2.side < -40.0, c.name + ": side below 120 Hz " + juce::String (e2.side, 1) + " dB");
                expect (e2.tail < -40.0, c.name + ": bass tail " + juce::String (e2.tail, 1) + " dB");
            }
            // Grains an octave up put new bass at 60 Hz: 24 dB down there (logged, not a target).
            const auto up = lowEnd ([] (Patch& p) { p[P::GfxOn] = 1; p[P::GfxMix] = 1.0f; p[P::GfxSpray] = 1.0f; p[P::GfxPitch] = 12; }, 2);
            report.add ("granular +12: side " + juce::String (up.side, 0) + ", tail " + juce::String (up.tail, 0));
            logMessage ("engine 1 -> 2, dB re the tone: " + report.joinIntoString ("; "));
        }

        beginTest ("SQ-06: with Mono bass on, a ping-pong echo lands on its own side (engine 2; engine 1 logged)");
        {
            // A hard-left 262 Hz burst into a ping-pong delay (dry off): the first echo is all left, the second all right.
            juce::StringArray report;
            for (int engine : { 1, 2 })
            {
                auto p = Patch::defaults();
                p[P::DrvOn] = 0; p[P::SqOn] = 0; p[P::MfxOn] = 0; p[P::GfxOn] = 0; p[P::RevOn] = 0; p[P::PumpOn] = 0;
                p[P::DlyOn] = 1; p[P::DlyMix] = 1.0f; p[P::DlyFeedback] = 0.5f; p[P::DlyPingPong] = 1; p[P::DlyDiv] = 7;   // 1/4 = 0.5 s
                p[P::DlyTone] = 1.0f;
                p[P::OutMonoBass] = 1.0f;
                p[P::MasterGain] = 0.0f;
                p[P::EngineVersion] = (float) engine;
                FxChain fx;
                fx.prepare (48000.0, 64);
                fx.settle (p);
                auto t = makeTransport();
                std::vector<float> l (64), r (64);
                double wrong[2] {}, right[2] {};
                for (int pos = 0; pos < 48000 * 2; pos += 64)
                {
                    for (int i = 0; i < 64; ++i)
                    {
                        const int n = pos + i;
                        l[(size_t) i] = n < 9600 ? 0.3f * (float) (std::sin (2.0 * juce::MathConstants<double>::pi * 262.0 * n / 48000.0)
                                                                 * std::sin (juce::MathConstants<double>::pi * n / 9600.0)) : 0.0f;
                        r[(size_t) i] = 0.0f;
                    }
                    fx.process (l.data(), r.data(), 64, p, t);
                    for (int i = 0; i < 64; ++i)
                    {
                        const int n = pos + i;
                        for (int e = 0; e < 2; ++e)                  // echo e at (e + 1) * 0.5 s: left first, then right
                            if (n >= 24000 * (e + 1) && n < 24000 * (e + 1) + 9600)
                            {
                                const float own = e == 0 ? l[(size_t) i] : r[(size_t) i], other = e == 0 ? r[(size_t) i] : l[(size_t) i];
                                right[e] += (double) own * own;
                                wrong[e] += (double) other * other;
                            }
                    }
                }
                for (int e = 0; e < 2; ++e)
                {
                    const double leak = 10.0 * std::log10 (std::max (wrong[e], 1.0e-30) / std::max (right[e], 1.0e-30));
                    report.add ("engine " + juce::String (engine) + " echo " + juce::String (e + 1) + " " + juce::String (leak, 1) + " dB");
                    if (engine == 2)
                        expect (leak < -40.0, "echo " + juce::String (e + 1) + " on the wrong side: " + juce::String (leak, 1) + " dB");
                }
            }
            logMessage ("ping-pong at 262 Hz, other side re own: " + report.joinIntoString ("; "));
        }

        beginTest ("SQ-06: switching an effect off while the bass plays does not click (no worse than engine 1)");
        {
            juce::StringArray report;
            for (const auto& [name, set] : std::vector<std::pair<juce::String, std::function<void (Patch&, bool)>>> {
                     { "delay", [] (Patch& p, bool on) { p[P::DlyOn] = on ? 1.0f : 0.0f; p[P::DlyMix] = 1.0f; p[P::DlyFeedback] = 0.5f; } },
                     { "spring", [] (Patch& p, bool on) { p[P::RevOn] = on ? 1.0f : 0.0f; p[P::RevType] = 3; p[P::RevMix] = 0.8f; } },
                     { "chorus", [] (Patch& p, bool on) { p[P::MfxOn] = on ? 1.0f : 0.0f; p[P::MfxMix] = 1.0f; p[P::MfxDepth] = 1.0f; } },
                     { "granular", [] (Patch& p, bool on) { p[P::GfxOn] = on ? 1.0f : 0.0f; p[P::GfxMix] = 1.0f; } } })
            {
                double engine1Click = 0.0;
                for (int engine : { 1, 2 })
                {
                    auto p = Patch::defaults();
                    p[P::DrvOn] = 0; p[P::SqOn] = 0; p[P::MfxOn] = 0; p[P::GfxOn] = 0; p[P::DlyOn] = 0; p[P::RevOn] = 0; p[P::PumpOn] = 0;
                    p[P::MasterGain] = 0.0f;
                    p[P::EngineVersion] = (float) engine;
                    FxChain fx;
                    fx.prepare (48000.0, 64);
                    auto t = makeTransport();
                    std::vector<float> l (64), r (64), heard;
                    for (int pos = 0; pos < 48000 * 2; pos += 64)
                    {
                        set (p, pos < 48000);                            // off at 1 s
                        for (int i = 0; i < 64; ++i)
                        {
                            const double tt = (pos + i) / 48000.0;
                            l[(size_t) i] = r[(size_t) i] = (float) (0.4 * std::sin (2.0 * juce::MathConstants<double>::pi * 55.0 * tt)
                                                                   + 0.1 * std::sin (2.0 * juce::MathConstants<double>::pi * 180.0 * tt));
                        }
                        fx.process (l.data(), r.data(), 64, p, t);
                        heard.insert (heard.end(), l.begin(), l.end());
                    }
                    // Engine 2 adds no click to what engine 1 does (the review measured -32 dB with a dry-restoring guard).
                    const double click = clickDb (heard, 48000 - 480, 48000 + 4800);
                    report.add (name + " e" + juce::String (engine) + " " + juce::String (click, 1));
                    if (engine == 1)
                        engine1Click = click;
                    else
                        expect (click < -60.0 || click < engine1Click + 1.0,
                                name + " off: " + juce::String (click, 1) + " dB above 5 kHz (engine 1: " + juce::String (engine1Click, 1) + ")");
                }
            }
            logMessage ("switch-off, dB above 5 kHz re the signal: " + report.joinIntoString ("; "));
        }

        beginTest ("reverb types: bounded, decaying tails; Room shorter than Hall (engines 1-3); Shimmer stable at max decay");
        {
            // Energy of the impulse response in [from, to) seconds and its overall peak.
            auto response = [] (ReverbType type, float decay, double from, double to, float& peak, int engine = 4)
            {
                auto p = Patch::defaults();
                p[P::RevOn] = 1; p[P::RevType] = (float) type; p[P::RevDecay] = decay; p[P::RevMix] = 1.0f; p[P::RevSize] = 0.8f;
                p[P::EngineVersion] = (float) engine;
                Reverb rev;
                rev.prepare (48000.0, 64);
                std::vector<float> l (64), r (64);
                double energy = 0.0;
                peak = 0.0f;
                for (int block = 0; block < (int) (48000 * to) / 64; ++block)
                {
                    std::fill (l.begin(), l.end(), 0.0f);
                    std::fill (r.begin(), r.end(), 0.0f);
                    if (block == 20) { l[0] = 1.0f; r[0] = 1.0f; }       // after the enable ramp
                    rev.process (l.data(), r.data(), 64, p);
                    for (int i = 0; i < 64; ++i)
                    {
                        const float v = std::abs (l[(size_t) i]) + std::abs (r[(size_t) i]);
                        peak = std::max (peak, v);
                        if (block * 64 + i >= (int) (48000 * from)) energy += (double) v * v;
                        if (! std::isfinite (v)) return -1.0;
                    }
                }
                return energy;
            };
            for (auto type : { ReverbType::Hall, ReverbType::Plate, ReverbType::Room, ReverbType::Spring, ReverbType::Shimmer })
            {
                float peak = 0.0f;
                const double early = response (type, 2.0f, 0.0, 0.5, peak);
                expect (early > 1.0e-3, "type " + juce::String ((int) type) + " makes a tail: " + juce::String (early));
                expect (peak < 2.0f, "type " + juce::String ((int) type) + " peak " + juce::String (peak));
                const double late = response (type, 2.0f, 6.0, 7.0, peak);
                expect (late >= 0.0 && late < early * 1.0e-4, "type " + juce::String ((int) type) + " decays: " + juce::String (late));
            }
            float peak = 0.0f;
            // Engines 1-3: Room plays 0.6 x the decay shown (engine 4 plays what is shown: the SQ harness measures it).
            expect (response (ReverbType::Room, 3.0f, 1.0, 2.0, peak, 3) < 0.5 * response (ReverbType::Hall, 3.0f, 1.0, 2.0, peak, 3));
            const double shimmerLate = response (ReverbType::Shimmer, 20.0f, 20.0, 21.0, peak);
            expect (shimmerLate >= 0.0 && peak < 2.0f, "shimmer at 20 s decay stays bounded: peak " + juce::String (peak));
        }

        beginTest ("engine 4 reverb line lengths: distinct primes, strictly increasing, at every size and rate (review 2026-10-13 C1)");
        {
            int checked = 0;
            bool ok = true;
            for (double sr : { 16000.0, 22050.0, 32000.0, 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 })
                for (int k = 0; k <= 20000; ++k)                  // size scale 0.1 .. 2.1 (every type's range)
                {
                    const auto lengths = Reverb::primeLengths (0.1f + 1.0e-4f * (float) k, sr);
                    for (size_t i = 1; i < lengths.size(); ++i)
                        ok = ok && lengths[i] > lengths[i - 1];
                    ++checked;
                }
            expect (ok && checked > 0, juce::String (checked) + " size / rate pairs");
            // The case that hung: Room at 22.05 kHz, Size 0.0183.
            Patch p = Patch::defaults();
            p[P::RevOn] = 1.0f; p[P::RevType] = (float) ReverbType::Room; p[P::RevSize] = 0.0183f; p[P::EngineVersion] = 4.0f;
            Reverb rev;
            rev.prepare (22050.0, 64);
            std::vector<float> l (64, 0.1f), r (64, 0.1f);
            rev.process (l.data(), r.data(), 64, p);              // returns (it used to loop forever)
            expect (std::isfinite (l[0]));
        }

        beginTest ("stability grid: every reverb type x size x decay dies away after a noise burst (review C1)");
        {
            constexpr double sr = 44100.0;
            constexpr int block = 256;
            juce::Random rng (7);
            for (auto type : { ReverbType::Hall, ReverbType::Plate, ReverbType::Room, ReverbType::Spring, ReverbType::Shimmer })
                for (float size : { 0.0f, 0.5f, 1.0f })
                    for (float decay : { 0.2f, 2.5f, 8.0f, 20.0f })
                    {
                        auto p = Patch::defaults();
                        p[P::RevOn] = 1; p[P::RevType] = (float) type; p[P::RevSize] = size; p[P::RevDecay] = decay;
                        p[P::RevMix] = 1.0f; p[P::RevDamp] = 0.0f;
                        Reverb rev;
                        rev.prepare (sr, block);
                        std::vector<float> l (block), r (block);
                        std::vector<double> windowRms;             // 2 s windows
                        double acc = 0.0;
                        int accN = 0;
                        const int total = (int) (sr * 32.0) / block;
                        bool finite = true;
                        for (int b = 0; b < total; ++b)
                        {
                            const bool burst = b * block < (int) (0.5 * sr);
                            for (int i = 0; i < block; ++i)
                            {
                                l[(size_t) i] = burst ? rng.nextFloat() - 0.5f : 0.0f;
                                r[(size_t) i] = burst ? rng.nextFloat() - 0.5f : 0.0f;
                            }
                            rev.process (l.data(), r.data(), block, p);
                            for (int i = 0; i < block; ++i)
                            {
                                finite = finite && std::isfinite (l[(size_t) i]);
                                acc += (double) l[(size_t) i] * l[(size_t) i];
                            }
                            accN += block;
                            if (accN >= (int) (2.0 * sr))
                            {
                                windowRms.push_back (std::sqrt (acc / accN));
                                acc = 0.0;
                                accN = 0;
                            }
                        }
                        const juce::String what = "type " + juce::String ((int) type) + " size " + juce::String (size) + " decay " + juce::String (decay);
                        expect (finite, what + " finite");
                        // Monotonically decaying after 10 s (windows 5..): each window below the previous, or already silent.
                        for (size_t w = 6; w < windowRms.size(); ++w)
                            expect (windowRms[w] <= windowRms[w - 1] * 1.02 + 1.0e-7, what + " decays at " + juce::String ((int) w * 2) + " s: "
                                                                                     + juce::String (windowRms[w - 1]) + " -> " + juce::String (windowRms[w]));
                        const double lastDb = 20.0 * std::log10 (std::max (1.0e-12, windowRms.back()));
                        if (decay <= 8.0f)
                            expect (lastDb < -60.0, what + " at 30 s: " + juce::String (lastDb, 1) + " dB");
                        else
                            expect (lastDb < -6.0, what + " at 30 s: " + juce::String (lastDb, 1) + " dB");
                    }
        }

        beginTest ("drive models stay bounded on hot input (review I6)");
        for (int type = 0; type <= (int) DriveType::Transformer; ++type)
            for (float freq : { 55.0f, 440.0f, 2000.0f })
                for (float level : { 1.0f, 4.0f, 8.0f, 16.0f })
                {
                    auto p = Patch::defaults();
                    p[P::DrvOn] = 1; p[P::DrvType] = (float) type; p[P::DrvAmt] = 1.0f; p[P::DrvMix] = 1.0f; p[P::DrvTone] = 1.0f;
                    Drive d;
                    d.prepare (48000.0, 64);
                    std::vector<float> l (64), r (64);
                    float peak = 0.0f;
                    for (int block = 0; block < 300; ++block)
                    {
                        for (int i = 0; i < 64; ++i)
                            l[(size_t) i] = r[(size_t) i] = level * std::sin (6.2831853f * freq * (float) (block * 64 + i) / 48000.0f);
                        d.process (l.data(), r.data(), 64, p);
                        if (block > 50)
                            for (int i = 0; i < 64; ++i) peak = std::max (peak, std::abs (l[(size_t) i]));
                    }
                    // Crush keeps the level of its input (it quantises, it does not clip); the oversampling
                    // filters ring a little above the shapers' bounds.
                    const float limit = type == (int) DriveType::Crush ? level * 1.3f : 2.2f;
                    expect (std::isfinite (peak) && peak <= limit, "drive " + juce::String (type) + " " + juce::String (freq) + " Hz x"
                                                                       + juce::String (level) + ": " + juce::String (peak));
                }

        beginTest ("delay modes: tape wobbles around the same time, reverse plays chunks backwards");
        {
            auto run = [this] (DelayMode mode, const std::vector<float>& input, std::vector<float>& out)
            {
                auto p = Patch::defaults();
                p[P::DlyOn] = 1; p[P::DlyDiv] = 7; p[P::DlyMix] = 1.0f; p[P::DlyFeedback] = 0.0f; p[P::DlyPingPong] = 0;
                p[P::DlyTone] = 1.0f; p[P::DlyMode] = (float) mode;
                Delay d;
                d.prepare (48000.0, 64);
                auto t = makeTransport();
                std::vector<float> l (64), r (64);
                out.assign (input.size(), 0.0f);
                for (size_t block = 0; block + 64 <= input.size(); block += 64)
                {
                    for (size_t i = 0; i < 64; ++i) l[i] = r[i] = input[block + i];
                    d.process (l.data(), r.data(), 64, p, t);
                    for (size_t i = 0; i < 64; ++i)
                    {
                        out[block + i] = l[i] - input[block + i];       // wet only (mix 1 keeps the dry)
                        expect (std::isfinite (out[block + i]));
                    }
                }
            };

            // Tape: a 1 kHz burst echoes about one beat later (24000 samples at 120 BPM), within the wow.
            std::vector<float> burst (48000 * 2, 0.0f), out;
            for (int i = 0; i < 2400; ++i) burst[(size_t) (1280 + i)] = 0.5f * std::sin (6.2831853f * 1000.0f * (float) i / 48000.0f);
            run (DelayMode::Tape, burst, out);
            double energyNear = 0.0, energyAll = 0.0;
            for (size_t i = 0; i < out.size(); ++i)
            {
                energyAll += (double) out[i] * out[i];
                if (i >= 1280 + 24000 - 400 && i < 1280 + 24000 + 2400 + 400) energyNear += (double) out[i] * out[i];
            }
            expect (energyAll > 1.0 && energyNear > 0.9 * energyAll, "tape echo lands on the beat: " + juce::String (energyNear / energyAll));

            // Reverse: a rising ramp comes back falling.
            std::vector<float> ramp (48000 * 3, 0.0f);
            for (int i = 0; i < 12000; ++i) ramp[(size_t) (1280 + i)] = 0.5f * (float) i / 12000.0f * std::sin (6.2831853f * 440.0f * (float) i / 48000.0f);
            run (DelayMode::Reverse, ramp, out);
            // Envelope of the wet signal in 1000-sample windows: find where it peaks relative to its onset.
            std::vector<double> env;
            for (size_t w = 0; w + 1000 <= out.size(); w += 1000)
            {
                double e = 0.0;
                for (size_t i = w; i < w + 1000; ++i) e += (double) out[i] * out[i];
                env.push_back (e);
            }
            const auto peakIt = std::max_element (env.begin(), env.end());
            const size_t peakW = (size_t) std::distance (env.begin(), peakIt);
            expect (*peakIt > 1.0, "reverse delay is audible");
            // The loud end of the ramp is heard first (backwards): the loudest echo starts sharply and fades.
            size_t onset = peakW;
            while (onset > 0 && env[onset - 1] > 0.01 * *peakIt) --onset;
            size_t end = peakW;
            while (end + 1 < env.size() && env[end + 1] > 0.01 * *peakIt) ++end;
            expect (peakW - onset < end - peakW, "reversed: onset " + juce::String ((int) onset) + ", peak " + juce::String ((int) peakW)
                                                     + ", end " + juce::String ((int) end));
        }

        beginTest ("drive models: tape and transformer saturate, stay finite and near unity at low drive");
        for (auto type : { DriveType::Tape, DriveType::Transformer })
        {
            auto rmsOut = [type] (float amount, float level)
            {
                auto p = Patch::defaults();
                p[P::DrvOn] = 1; p[P::DrvType] = (float) type; p[P::DrvAmt] = amount; p[P::DrvMix] = 1.0f; p[P::DrvTone] = 1.0f;
                Drive d;
                d.prepare (48000.0, 64);
                std::vector<float> l (64), r (64);
                double sum = 0.0;
                int count = 0;
                for (int block = 0; block < 750; ++block)
                {
                    for (int i = 0; i < 64; ++i)
                        l[(size_t) i] = r[(size_t) i] = level * std::sin (6.2831853f * 110.0f * (float) (block * 64 + i) / 48000.0f);
                    d.process (l.data(), r.data(), 64, p);
                    if (block > 100)
                        for (int i = 0; i < 64; ++i) { sum += (double) l[(size_t) i] * l[(size_t) i]; ++count; }
                }
                return std::sqrt (sum / count) / (level / std::sqrt (2.0));
            };
            const double gentle = rmsOut (0.0f, 0.1f);
            expect (std::isfinite (gentle) && gentle > 0.7 && gentle < 1.3, juce::String ((int) type) + " unity at 0: " + juce::String (gentle));
            const double quiet = rmsOut (1.0f, 0.05f), loud = rmsOut (1.0f, 0.8f);
            expect (std::isfinite (loud) && loud < quiet, juce::String ((int) type) + " compresses loud signals: quiet gain "
                                                              + juce::String (quiet) + ", loud gain " + juce::String (loud));
        }
    }
};

static FxTests fxTests;
