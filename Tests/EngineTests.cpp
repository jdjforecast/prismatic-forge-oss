#include <juce_core/juce_core.h>
#include "TestHelpers.h"

using namespace vf;
using namespace vftest;

class EngineTests final : public juce::UnitTest
{
public:
    EngineTests() : juce::UnitTest ("SynthEngine", "M1") {}

    void runTest() override
    {
        beginTest ("note sounds, then silence after release (no stuck notes)");
        {
            auto p = Patch::defaults();
            p[P::AmpR] = 0.1f;
            const auto out = renderNote (p, 60, 0.3, 1.2);
            expect (out.finite());
            expect (out.rms (0, 14400) > 0.01f, "note should sound");
            expect (out.rms (48000, 57600) < 1.0e-4f, "should be silent after release");
        }

        beginTest ("16+ notes: voice stealing without crash, bounded output");
        {
            auto p = Patch::defaults();
            SynthEngine engine;
            engine.prepare (48000.0, 256);
            auto t = makeTransport();
            Stereo out (48000);
            for (int n = 0; n < 32; ++n)
                engine.noteOn (40 + n, 1.0f, p);
            for (int pos = 0; pos < 48000; pos += 256)
                engine.render (out.l.data() + pos, out.r.data() + pos, std::min (256, 48000 - pos), p, t);
            expect (engine.activeVoiceCount() <= SynthEngine::kVoicePool);
            expect (out.finite());
            engine.allNotesOff();
            Stereo tail (96000);
            for (int pos = 0; pos < 96000; pos += 256)
                engine.render (tail.l.data() + pos, tail.r.data() + pos, 256, p, t);
            expectEquals (engine.activeVoiceCount(), 0);
        }

        beginTest ("mono legato glide reaches the target pitch");
        {
            auto p = Patch::defaults();
            p[P::VoiceMode] = (float) VoiceMode::Legato;
            p[P::Glide] = 0.05f;
            p[P::ATable] = 0.0f;
            p[P::APos] = 0.0f;       // sine
            p[P::FltCutoff] = 20000.0f;
            p[P::RevOn] = 0.0f;
            SynthEngine engine;
            engine.prepare (48000.0, 256);
            auto t = makeTransport();
            Stereo out (48000);
            engine.noteOn (57, 1.0f, p);    // A3
            engine.render (out.l.data(), out.r.data(), 4800, p, t);
            engine.noteOn (69, 1.0f, p);    // A4 (legato)
            for (int pos = 4800; pos < 48000; pos += 256)
                engine.render (out.l.data() + pos, out.r.data() + pos, std::min (256, 48000 - pos), p, t);
            expectEquals (engine.activeVoiceCount(), 1);
            int crossings = 0;
            for (int i = 24000 + 1; i < 48000; ++i)
                if (out.l[(size_t) i - 1] < 0.0f && out.l[(size_t) i] >= 0.0f) ++crossings;
            expect (std::abs (crossings - 220) <= 2, "expected ~440 Hz, crossings in 0.5 s: " + juce::String (crossings));
        }

        beginTest ("fuzz: 150 random patches stay finite and bounded (engine + FX)");
        {
            juce::Random rng (1234);
            for (int trial = 0; trial < 150; ++trial)
            {
                auto p = randomPatch (rng);
                SynthEngine engine;
                FxChain fx;
                engine.prepare (48000.0, 64);
                fx.prepare (48000.0, 64);
                auto t = makeTransport();
                Stereo out (24000);
                engine.noteOn (36 + rng.nextInt (48), 1.0f, p);
                engine.noteOn (48 + rng.nextInt (24), 0.7f, p);
                for (int pos = 0; pos < 24000; pos += 64)
                {
                    if (pos == 12000) engine.allNotesOff();
                    t.ppqAtStart = pos / t.samplesPerBeat();
                    engine.render (out.l.data() + pos, out.r.data() + pos, 64, p, t);
                    fx.process (out.l.data() + pos, out.r.data() + pos, 64, p, t);
                }
                expect (out.finite(), "non-finite output for trial " + juce::String (trial));
                expect (out.peak() <= 1.0f, "output exceeds 0 dBFS, trial " + juce::String (trial));
            }
        }

        beginTest ("block-size independence");
        {
            auto p = Patch::defaults();
            p[P::OscPhase] = 0.0f;           // reset phase for determinism
            p[P::AUnison] = 5.0f;
            auto render = [&] (int block)
            {
                SynthEngine engine;
                engine.prepare (48000.0, 4096);
                auto t = makeTransport();
                Stereo out (24000);
                engine.noteOn (60, 0.8f, p);
                for (int pos = 0; pos < 24000; pos += block)
                {
                    const int n = std::min (block, 24000 - pos);
                    t.ppqAtStart = pos / t.samplesPerBeat();
                    engine.render (out.l.data() + pos, out.r.data() + pos, n, p, t);
                }
                return out;
            };
            const auto a = render (1), b = render (64), c = render (4096);
            auto corr = [] (const Stereo& x, const Stereo& y)
            {
                double xy = 0, xx = 0, yy = 0;
                for (int i = 0; i < x.size(); ++i) { xy += x.l[(size_t) i] * y.l[(size_t) i]; xx += x.l[(size_t) i] * x.l[(size_t) i]; yy += y.l[(size_t) i] * y.l[(size_t) i]; }
                return xy / std::sqrt (xx * yy + 1e-20);
            };
            expect (corr (a, b) > 0.99, "1 vs 64: " + juce::String (corr (a, b)));
            expect (corr (b, c) > 0.99, "64 vs 4096: " + juce::String (corr (b, c)));
        }

        beginTest ("audio path does not allocate (engine + FX, 4 s, notes + CC)");
        {
            auto p = Patch::defaults();
            p[P::DrvOn] = 1.0f; p[P::MfxOn] = 1.0f; p[P::GfxOn] = 1.0f; p[P::DlyOn] = 1.0f;
            p[P::PumpOn] = 1.0f; p[P::SqOn] = 1.0f; p[P::AUnison] = 7.0f; p[P::BOn] = 1.0f; p[P::FmAmount] = 0.4f;
            SynthEngine engine;
            FxChain fx;
            engine.prepare (48000.0, 64);
            fx.prepare (48000.0, 64);
            auto t = makeTransport();
            Stereo out (64);
            for (int i = 0; i < 64; ++i) engine.noteOn (40 + i, 0.8f, p); // warm up voice pool
            engine.allNotesOff();

            long allocations = 0;
            {
                ScopedAllocCount counter;
                for (int block = 0; block < 3000; ++block)
                {
                    if (block % 50 == 0) engine.noteOn (48 + (block / 50) % 24, 0.9f, p);
                    if (block % 50 == 25) engine.handleMidi (juce::MidiMessage::controllerEvent (1, 1, block % 128), p);
                    std::fill (out.l.begin(), out.l.end(), 0.0f);
                    std::fill (out.r.begin(), out.r.end(), 0.0f);
                    engine.render (out.l.data(), out.r.data(), 64, p, t);
                    fx.process (out.l.data(), out.r.data(), 64, p, t);
                }
                allocations = counter.count();
            }
            expectEquals ((int) allocations, 0);
        }
    }
};

static EngineTests engineTests;
