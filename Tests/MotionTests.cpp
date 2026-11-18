#include <juce_core/juce_core.h>
#include "TestHelpers.h"
#include "motion/MotionEngine.h"
#include "motion/EarCandy.h"
#include "ai/Archetypes.h"
#include "analysis/SampleIO.h"
#include <juce_audio_formats/juce_audio_formats.h>

using namespace vf;
using namespace vf::motion;
using namespace vftest;

namespace
{
    Transport at (double ppq, double bpm = 120.0, double sr = 48000.0)
    {
        Transport t;
        t.sampleRate = sr;
        t.bpm = bpm;
        t.ppqAtStart = ppq;
        t.playing = true;
        return t;
    }
}

class MotionTests final : public juce::UnitTest
{
public:
    MotionTests() : juce::UnitTest ("Motion scenes", "M6") {}

    void runTest() override
    {
        beginTest ("curves at t = 0 / 0.5 / 1");
        expectWithinAbsoluteError (curveValue (Curve::Ramp, 0.5f, 0.0), 0.5f, 1.0e-6f);
        expectWithinAbsoluteError (curveValue (Curve::Exp, 0.5f, 0.0), 0.25f, 1.0e-6f);
        expectWithinAbsoluteError (curveValue (Curve::SCurve, 0.5f, 0.0), 0.5f, 1.0e-6f);
        expectWithinAbsoluteError (curveValue (Curve::SCurve, 1.0f, 0.0), 1.0f, 1.0e-6f);
        expectWithinAbsoluteError (curveValue (Curve::LateRamp, 0.5f, 0.0), 0.0f, 1.0e-6f);
        expectWithinAbsoluteError (curveValue (Curve::LateRamp, 1.0f, 0.0), 1.0f, 1.0e-6f);
        expectWithinAbsoluteError (curveValue (Curve::Decay, 0.0f, 0.0), 1.0f, 1.0e-6f);
        for (auto c : { Curve::Ramp, Curve::Exp, Curve::SCurve, Curve::LateRamp })
            expectWithinAbsoluteError (curveValue (c, 0.0f, 0.0), 0.0f, 1.0e-6f);

        beginTest ("a scene starts on the next bar and hands the sound back at the end");
        {
            MotionEngine m;
            Patch target = Patch::defaults();
            target[P::SceneLength] = 0.0f;                   // 1 bar
            target[P::MotionAmount] = 1.0f;
            const double spb = 48000.0 * 60.0 / 120.0;
            m.beginBlock (target, at (1.4), 512);            // first block: takes the pad values in
            target[P::SceneBuild] = 1.0f;                    // pad hit at beat 1.5
            m.beginBlock (target, at (1.5), 512);
            expectEquals (m.status[0].state.load(), (int) MotionEngine::State::Armed);
            expectWithinAbsoluteError (m.status[0].startPpq.load(), 4.0, 1.0e-9);

            // Before the bar line: untouched.
            Patch eff = target;
            m.apply (eff, target, 3.9, false);
            expectEquals (eff[P::FltCutoff], target[P::FltCutoff]);

            // Halfway through the bar: the build is open (cutoff higher, reverb on).
            m.beginBlock (target, at (6.0), 512);
            expectEquals (m.status[0].state.load(), (int) MotionEngine::State::Running);
            eff = target;
            m.apply (eff, target, 6.0, false);
            expect (eff[P::FltCutoff] > target[P::FltCutoff] * 1.2f, juce::String (eff[P::FltCutoff]));
            expect (eff.on (P::RevOn));
            Patch pre = target;
            m.apply (pre, target, 6.0, true);
            expect (pre[P::MacroEnergy] > target[P::MacroEnergy]);

            // After the bar: finished and restored.
            m.beginBlock (target, at (8.0 + 1.0 / spb), 512);
            expectEquals (m.status[0].state.load(), (int) MotionEngine::State::Idle);
            eff = target;
            m.apply (eff, target, 8.1, false);
            expectEquals (eff[P::FltCutoff], target[P::FltCutoff]);
            expect (! eff.on (P::RevOn) || target.on (P::RevOn));

            // A pad left on does not retrigger by itself.
            m.beginBlock (target, at (9.0), 512);
            expectEquals (m.status[0].state.load(), (int) MotionEngine::State::Idle);
        }

        beginTest ("motion amount scales every lane; zero amount leaves the sound alone");
        {
            MotionEngine m;
            Patch target = Patch::defaults();
            target[P::MotionAmount] = 0.0f;
            m.fire (Scene::Breakdown);
            m.beginBlock (target, at (0.0), 512);
            Patch eff = target;
            m.apply (eff, target, 2.0, false);
            expectEquals (eff[P::OutLp], target[P::OutLp]);
        }

        beginTest ("tape stop bends the pitch down and fades out");
        {
            MotionEngine m;
            Patch target = Patch::defaults();
            target[P::MotionAmount] = 1.0f;
            m.fire (Scene::TapeStop);
            m.beginBlock (target, at (0.0), 512);
            Patch eff = target;
            m.apply (eff, target, 1.9, false);                // near the end of its 2 beats
            expect (m.pitchSemis() < -15.0f, juce::String (m.pitchSemis()));
            expect (m.gainLinear() < 0.1f, juce::String (m.gainLinear()));
            m.beginBlock (target, at (2.05), 512);
            eff = target;
            m.apply (eff, target, 2.05, false);
            expectEquals (m.pitchSemis(), 0.0f);
            expectEquals (m.gainLinear(), 1.0f);
        }

        beginTest ("pads: a rising edge fires, a pulse is one hit, late grace, fire() and restores");
        {
            MotionEngine m;
            Patch target = Patch::defaults();
            target[P::SceneLength] = 0.0f;                   // 1 bar
            target[P::SceneFill] = 1.0f;                     // a set saved with the pad on...
            double ppq = 0.0;
            auto run = [&] (double seconds)                  // 120 BPM at 48 kHz: 24000 samples per beat
            {
                const int n = (int) (seconds * 48000.0);
                m.beginBlock (target, at (ppq), n);
                ppq += n / 24000.0;
            };
            auto fill = [&] { return m.status[(size_t) Scene::Fill].state.load(); };
            run (0.1);
            expectEquals (fill(), (int) MotionEngine::State::Idle, "...does not fire on load");

            target[P::SceneFill] = 0.0f;                     // falling edge: not a hit
            run (0.3);
            expectEquals (fill(), (int) MotionEngine::State::Idle, "an off value is not a hit");

            run (0.5);                                       // beat ~1.8: mid-bar
            target[P::SceneFill] = 1.0f;                     // a pulse: on...
            run (0.06);
            target[P::SceneFill] = 0.0f;                     // ...and off 60 ms later = one hit
            run (0.06);
            expectEquals (fill(), (int) MotionEngine::State::Armed);
            expectWithinAbsoluteError (m.status[(size_t) Scene::Fill].startPpq.load(), 4.0, 1.0e-9);
            expectEquals ((int) m.status[(size_t) Scene::Fill].fires.load(), 1);

            // Late grace: a hit just after a downbeat starts in that bar.
            while (ppq < 8.05) run (0.01);
            target[P::SceneBuild] = 1.0f;
            run (0.02);
            target[P::SceneBuild] = 0.0f;
            run (0.02);
            expectWithinAbsoluteError (m.status[(size_t) Scene::Build].startPpq.load(), 8.0, 1.0e-9);
            expectEquals (m.status[(size_t) Scene::Build].state.load(), (int) MotionEngine::State::Running);

            m.fire (Scene::Drop);                            // on-screen pad with Print off
            run (0.05);
            expect (m.status[(size_t) Scene::Drop].state.load() != (int) MotionEngine::State::Idle);
            expect (target[P::SceneDrop] < 0.5f, "fire() leaves the parameter alone");

            m.resync();                                      // a restored set / preset
            target[P::SceneBreakdown] = 1.0f;
            run (0.05);
            expectEquals (m.status[(size_t) Scene::Breakdown].state.load(), (int) MotionEngine::State::Idle);
        }

        beginTest ("printed hits replay once per pass: loop wraps and playback start add nothing (review I2)");
        {
            // Host automation with one printed pulse at bar 4 (beats 12.0 .. 12.24) in an 8-bar loop.
            auto laneAt = [] (double beat) { return beat >= 12.0 && beat < 12.24 ? 1.0f : 0.0f; };
            MotionEngine m;
            Patch target = Patch::defaults();
            target[P::SceneLength] = 0.0f;
            const int block = 512;                           // 120 BPM at 48 kHz: 24000 samples per beat
            double ppq = 0.0;
            for (int pass = 0; pass < 3; ++pass)
                for (ppq = 0.0; ppq < 32.0; ppq += block / 24000.0)
                {
                    target[P::SceneDrop] = laneAt (ppq);     // the host plays the lane back (wraps to 0)
                    m.beginBlock (target, at (ppq), block);
                }
            expectEquals ((int) m.status[(size_t) Scene::Drop].fires.load(), 3, "one start per pass");

            // Playback starting inside a region where the lane is 0 fires nothing.
            MotionEngine fresh;
            for (double beat = 20.0; beat < 24.0; beat += block / 24000.0)
            {
                target[P::SceneDrop] = laneAt (beat);
                fresh.beginBlock (target, at (beat), block);
            }
            expectEquals ((int) fresh.status[(size_t) Scene::Drop].fires.load(), 0);
        }

        beginTest ("wash out fades back over a bar instead of snapping (review m7)");
        {
            MotionEngine m;
            Patch target = Patch::defaults();
            target[P::SceneLength] = 0.0f;                   // 1 bar
            target[P::MotionAmount] = 1.0f;
            m.fire (Scene::WashOut);
            std::vector<float> mix;
            for (double ppq = 0.0; ppq <= 9.0; ppq += 0.5)
            {
                m.beginBlock (target, at (ppq), 12000);
                Patch eff = target;
                m.apply (eff, target, ppq, false);
                mix.push_back (eff[P::RevMix]);
            }
            // bar 1: the wash grows; bar 2: it fades back; after that: untouched.
            expect (mix[7] > target[P::RevMix] + 0.1f, "peak near the end of the scene");
            expect (mix[10] < mix[8] && mix[10] > target[P::RevMix], "fading during the release bar");
            expectEquals (mix[17], target[P::RevMix]);
            expectEquals (m.status[(size_t) Scene::WashOut].state.load(), (int) MotionEngine::State::Idle);
        }

        beginTest ("scenes never change the stored patch (print on or off), and their switches only hold while running");
        {
            for (float print : { 0.0f, 1.0f })
            {
                MotionEngine m;
                Patch target = Patch::defaults();
                target[P::MotionPrint] = print;
                target[P::SceneLength] = 0.0f;
                target[P::MotionAmount] = 1.0f;
                target[P::RevOn] = 0.0f;
                const Patch before = target;
                m.fire (Scene::WashOut);
                for (double ppq = 0.0; ppq < 10.0; ppq += 0.25)
                {
                    m.beginBlock (target, at (ppq), 6000);
                    Patch eff = target;
                    m.apply (eff, target, ppq, true);
                    m.apply (eff, target, ppq, false);
                    if (ppq > 0.5 && ppq < 3.5)
                        expect (eff.on (P::RevOn) && eff[P::RevMix] > target[P::RevMix], "the scene plays with print " + juce::String (print));
                    if (ppq > 8.5)
                        expect (! eff.on (P::RevOn), "reverb switch back off after the scene and its release");
                }
                for (int i = 0; i < kNumParams; ++i)
                    expectEquals (target.v[(size_t) i], before.v[(size_t) i]);
            }
        }

        beginTest ("ear candy: every type renders non-silent, bounded, finite and the right length");
        {
            earcandy::Request rq;
            rq.patch = archetypes::forRole (Role::Pluck);
            rq.bpm = 128.0;
            rq.sampleRate = 44100.0;
            for (int t = 0; t < earcandy::kNumTypes; ++t)
            {
                rq.type = (earcandy::Type) t;
                rq.bars = earcandy::defaultBars (rq.type);
                const auto audio = earcandy::render (rq);
                const int expected = (int) (rq.bars * 4.0 * 60.0 / rq.bpm * rq.sampleRate);
                const float peak = audio.getMagnitude (0, audio.getNumSamples());
                bool finite = true;
                for (int ch = 0; ch < audio.getNumChannels(); ++ch)
                    for (int i = 0; i < audio.getNumSamples(); ++i)
                        finite = finite && std::isfinite (audio.getSample (ch, i));
                const juce::String nm (earcandy::name (rq.type));
                expectEquals (audio.getNumChannels(), 2, nm);
                expectEquals (audio.getNumSamples(), expected, nm);
                expect (finite, nm + " finite");
                expect (peak > 0.5f && peak <= juce::Decibels::decibelsToGain (-0.9f), nm + " peak " + juce::String (peak));
                // Not just a click: a real share of the render carries sound.
                const float rms = audio.getRMSLevel (0, 0, audio.getNumSamples());
                expect (rms > 0.01f, nm + " rms " + juce::String (rms));
            }
        }

        beginTest ("ear candy: riser rises, downlifter falls, reverse swell swells");
        {
            earcandy::Request rq;
            rq.patch = archetypes::forRole (Role::Pad);
            rq.sampleRate = 44100.0;
            auto energy = [] (const juce::AudioBuffer<float>& b, float from, float to)
            {
                const int a = (int) (from * (float) b.getNumSamples()), n = (int) ((to - from) * (float) b.getNumSamples());
                return b.getRMSLevel (0, a, n);
            };
            rq.type = earcandy::Type::Riser; rq.bars = 2;
            auto riser = earcandy::render (rq);
            expect (energy (riser, 0.8f, 1.0f) > energy (riser, 0.0f, 0.2f) * 2.0f);
            rq.type = earcandy::Type::Downlifter;
            auto down = earcandy::render (rq);
            expect (energy (down, 0.0f, 0.2f) > energy (down, 0.8f, 1.0f) * 2.0f);
            rq.type = earcandy::Type::ReverseSwell;
            auto swell = earcandy::render (rq);
            expect (energy (swell, 0.75f, 1.0f) > energy (swell, 0.0f, 0.25f) * 2.0f);
        }

        beginTest ("ear candy sounds like what you hear: macros and the sample layer are kept (review m12)");
        {
            auto brightness = [] (const juce::AudioBuffer<float>& b)
            {
                double hi = 0.0, all = 0.0;
                float prev = 0.0f;
                for (int i = 0; i < b.getNumSamples(); ++i)
                {
                    const float x = b.getSample (0, i);
                    hi += (double) (x - prev) * (x - prev);
                    all += (double) x * x;
                    prev = x;
                }
                return all > 0.0 ? hi / all : 0.0;
            };
            earcandy::Request rq;
            rq.type = earcandy::Type::ReverseSwell;
            rq.bars = 1;
            rq.patch = archetypes::forRole (Role::Pad);
            rq.patch[P::MacroTone] = 0.0f;
            const double dark = brightness (earcandy::render (rq));
            rq.patch[P::MacroTone] = 1.0f;
            const double bright = brightness (earcandy::render (rq));
            expect (bright > dark * 1.2, "Tone macro: " + juce::String (dark, 4) + " -> " + juce::String (bright, 4));
        }

        beginTest ("ear candy plays the sample layer in every type made from the sound, on both routes (PF-017)");
        {
            // A bright square layer, far from the pad's own sound.
            juce::AudioBuffer<float> square (1, 48000);
            for (int i = 0; i < square.getNumSamples(); ++i)
                square.setSample (0, i, (i / 40) % 2 == 0 ? 0.5f : -0.5f);
            const auto layer = sampleio::fromBuffer (std::move (square), 48000.0, "square");
            auto share = [] (const juce::AudioBuffer<float>& with, const juce::AudioBuffer<float>& without)
            {
                double diff = 0.0, all = 0.0;
                for (int i = 0; i < std::min (with.getNumSamples(), without.getNumSamples()); ++i)
                {
                    const double d = (double) with.getSample (0, i) - without.getSample (0, i);
                    diff += d * d;
                    all += (double) with.getSample (0, i) * with.getSample (0, i);
                }
                return all > 0.0 ? diff / all : 0.0;
            };
            juce::StringArray report;
            for (int t = 0; t < earcandy::kNumTypes; ++t)
                for (float route : { 0.0f, 1.0f })    // Filter + Amp (the default) and Direct
                {
                    const auto type = (earcandy::Type) t;
                    earcandy::Request rq;
                    rq.type = type;
                    rq.bars = 1;
                    rq.bpm = 140.0;
                    rq.seed = 7;
                    rq.patch = archetypes::forRole (Role::Pad);
                    rq.patch[P::SmpLevel] = 0.8f;
                    rq.patch[P::SmpRoute] = route;
                    rq.patch[P::SmpRoot] = 60.0f;
                    const auto without = earcandy::render (rq);
                    rq.sample = layer;
                    const double s = share (earcandy::render (rq), without);
                    const auto what = juce::String (earcandy::name (type)) + (route > 0.5f ? " direct" : " filtered");
                    report.add (what + " " + juce::String (s * 100.0, 1) + " %");
                    // Impact and Noise Sweep are synthesised from scratch: the sound (and its layer) is not in them.
                    if (type == earcandy::Type::Impact || type == earcandy::Type::NoiseSweep)
                        expectEquals (s, 0.0, what + " should not use the layer");
                    else
                        expect (s > 0.05, what + ": the layer is " + juce::String (s * 100.0, 1) + " % of the render");
                }
            logMessage ("layer share: " + report.joinIntoString (", "));
        }

        beginTest ("ear candy: a cancelled render stops early (plugin closing)");
        {
            earcandy::Request rq;
            rq.type = earcandy::Type::ShimmerCloud;
            rq.bars = 8;
            rq.bpm = 90.0;
            rq.cancel = std::make_shared<std::atomic<bool>> (true);
            const auto start = juce::Time::getMillisecondCounterHiRes();
            (void) earcandy::render (rq);
            const auto cancelledMs = juce::Time::getMillisecondCounterHiRes() - start;
            rq.cancel->store (false);
            const auto start2 = juce::Time::getMillisecondCounterHiRes();
            (void) earcandy::render (rq);
            const auto fullMs = juce::Time::getMillisecondCounterHiRes() - start2;
            expect (cancelledMs < fullMs * 0.5, juce::String (cancelledMs, 1) + " ms vs " + juce::String (fullMs, 1) + " ms");
        }

        beginTest ("ear candy: 24-bit WAV, never overwritten; suggestions for every section");
        {
            earcandy::Request rq;
            rq.type = earcandy::Type::Impact;
            rq.sampleRate = 48000.0;
            const auto audio = earcandy::render (rq);
            const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("vf-earcandy-test");
            dir.deleteRecursively();
            const auto a = earcandy::writeWav (audio, 48000.0, "Impact", dir);
            const auto b = earcandy::writeWav (audio, 48000.0, "Impact", dir);
            expect (a.existsAsFile() && b.existsAsFile() && a != b);
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (new juce::FileInputStream (a), true));
            expect (reader != nullptr && reader->bitsPerSample == 24 && (int) reader->sampleRate == 48000 && reader->numChannels == 2);
            reader.reset();
            dir.deleteRecursively();

            for (auto section : { earcandy::Section::Intro, earcandy::Section::Build, earcandy::Section::Drop,
                                  earcandy::Section::Breakdown, earcandy::Section::Outro, earcandy::Section::Any })
            {
                const auto ideas = earcandy::suggest (Genre::Trap, section, 5);
                expect (ideas.size() >= 3, "section " + juce::String ((int) section));
                for (const auto& i : ideas) expect (i.title.isNotEmpty() && i.why.isNotEmpty());
            }
        }

        beginTest ("no allocation while running scenes");
        {
            MotionEngine m;
            Patch target = Patch::defaults();
            for (int s = 0; s < kNumScenes; ++s) m.fire ((Scene) s);
            m.beginBlock (target, at (0.0), 512);
            Patch eff = target;
            ScopedAllocCount count;
            for (int b = 0; b < 100; ++b)
            {
                m.beginBlock (target, at (b * 0.01), 512);
                m.apply (eff, target, b * 0.01, true);
                m.apply (eff, target, b * 0.01, false);
            }
            expectEquals ((int) count.count(), 0);
        }
    }
};

static MotionTests motionTests;
