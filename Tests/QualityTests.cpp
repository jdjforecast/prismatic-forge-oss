// SQ-11: quality modes. Draft 1x, Standard 2x, HQ 4x for the voices' filter and drive (and an FM / sync pair); a note
// keeps the mode it started with; offline renders can use HQ; the host is told the latency.
#include "TestHelpers.h"
#include "PluginProcessor.h"
#include "ai/PatchEdit.h"
#include "dsp/BusDelay.h"
#include "dsp/SynthEngine.h"
#include "theory/LaneSounds.h"
#include "render/OfflineRenderer.h"

using namespace vf;
using namespace vf::edit;

namespace
{
    // One note through a resonant, driven LP24 at each quality: the mode changes aliasing, not level.
    Patch driven (int quality)
    {
        Patch p = Patch::defaults();
        for (auto id : { P::DrvOn, P::SqOn, P::MfxOn, P::GfxOn, P::DlyOn, P::RevOn, P::PumpOn }) off (p, id);
        set (p, P::FltType, (float) FilterType::LP24);
        set (p, P::FltCutoff, 2500.0f);
        set (p, P::FltRes, 0.5f);
        set (p, P::FltDrive, 0.6f);
        set (p, P::AmpS, 1.0f);
        set (p, P::Quality, (float) quality);
        return p;
    }

    double rmsDb (const juce::AudioBuffer<float>& b, int from, int to)
    {
        double e = 0.0;
        for (int i = from; i < to; ++i) e += (double) b.getSample (0, i) * b.getSample (0, i);
        return 10.0 * std::log10 (e / (to - from) + 1.0e-30);
    }

    // FIX-02: an A4 sine (the effects off; the drive's oversampler always runs) and the phase of its 440 Hz once settled.
    Patch sineA4 (int quality)
    {
        Patch p = Patch::defaults();
        for (auto id : { P::DrvOn, P::SqOn, P::MfxOn, P::GfxOn, P::DlyOn, P::RevOn, P::PumpOn }) off (p, id);
        set (p, P::FltType, (float) FilterType::LP12);
        set (p, P::FltCutoff, 5000.0f);
        set (p, P::FltRes, 0.0f);
        set (p, P::FltEnvAmt, 0.0f);
        set (p, P::APos, 0.0f);
        set (p, P::OscPhase, 0.0f);
        set (p, P::AmpS, 1.0f);
        set (p, P::Quality, (float) quality);
        return p;
    }

    // Over 48 whole cycles from 60 ms (a part cycle would tilt the phase by a few hundredths of a sample).
    double phaseA4 (const juce::AudioBuffer<float>& b, double rate)
    {
        const double w = 2.0 * juce::MathConstants<double>::pi * 440.0 / rate;
        const int from = (int) (0.06 * rate), to = from + (int) std::lround (48.0 * rate / 440.0);
        double re = 0.0, im = 0.0;
        for (int i = from; i < to; ++i) { re += b.getSample (0, i) * std::cos (w * i); im -= b.getSample (0, i) * std::sin (w * i); }
        return std::atan2 (im, re);
    }

    // The latency the processor reports and the delay of its audio, in host samples: the A4 note through processBlock
    // against a Draft engine-only render (no oversampling, no effects: no delay), from the phase difference.
    struct Latency { int reported = 0; double measured = 0.0; };

    Latency latencyThroughProcessor (double rate, int quality, bool offlineRender, bool hqOffline)
    {
        Patch zero = sineA4 (0);
        off (zero, P::QualityOfflineHq);
        RenderSpec engineOnly;
        engineOnly.sampleRate = rate;
        engineOnly.seconds = 0.2;
        engineOnly.fx = false;
        engineOnly.notes = { { 0.0, 0.19, 69, 0.8f } };
        const double reference = phaseA4 (offline::render (zero, engineOnly), rate);

        auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
        proc.setNonRealtime (offlineRender);           // as the VST3 / AU wrappers do, before prepareToPlay
        proc.setPlayConfigDetails (0, 2, rate, 512);
        Patch p = sineA4 (quality);
        set (p, P::QualityOfflineHq, hqOffline ? 1.0f : 0.0f);
        for (int i = 0; i < kNumParams; ++i)
            proc.getParam ((P) i)->setValueNotifyingHost (spec ((P) i).normalise (p.v[(size_t) i]));
        proc.prepareToPlay (rate, 512);
        proc.tickForTests();
        const int total = (int) (engineOnly.seconds * rate);
        juce::AudioBuffer<float> out (2, total), block (2, 512);
        juce::MidiBuffer midi;
        for (int pos = 0; pos < total; pos += 512)
        {
            const int n = std::min (512, total - pos);
            block.setSize (2, n, false, false, true);
            block.clear();
            midi.clear();
            if (pos == 0)
                midi.addEvent (juce::MidiMessage::noteOn (1, 69, (juce::uint8) 100), 0);
            proc.processBlock (block, midi);
            out.copyFrom (0, pos, block, 0, 0, n);
        }
        Latency l;
        l.reported = proc.getLatencySamples();
        proc.releaseResources();
        const double d = std::remainder (reference - phaseA4 (out, rate), 2.0 * juce::MathConstants<double>::pi);
        l.measured = d / (2.0 * juce::MathConstants<double>::pi * 440.0 / rate);
        return l;
    }

    // FIX-04: Vibe on with no pattern, so the keys play directly - the main sound, or the kit with Drums selected (SEQ-2).
    // One key pressed on the first sample of the recorded output, after 2048 settling samples; the drum lane on kit 0.
    // `between` runs before each recorded host block (at its first sample's position).
    struct KeysRender { juce::AudioBuffer<float> out; int reported = 0; };

    KeysRender pressThroughProcessor (double rate, int quality, bool offlineRender, int keysLane, int note, float fxSend,
                                      int blockSize = 512, const std::function<void (int, VibeForgeProcessor&)>& between = {})
    {
        auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
        proc.setNonRealtime (offlineRender);
        proc.setPlayConfigDetails (0, 2, rate, blockSize);
        Patch p = sineA4 (quality);
        set (p, P::QualityOfflineHq, 1.0f);
        set (p, P::VibeOn, 1.0f);
        set (p, P::VibeChords, 0.0f);
        for (int i = 0; i < kNumParams; ++i)
            proc.getParam ((P) i)->setValueNotifyingHost (spec ((P) i).normalise (p.v[(size_t) i]));
        auto s = proc.getSequencer();
        s.drums.kit = 0;
        s.drums.level = 0.2f;                          // under the sum ceiling (engine 6): the kit's own waveform, only quieter
        s.drums.fxSend = fxSend;
        proc.setSequencer (s, true);
        proc.setKeysLane (keysLane);
        proc.prepareToPlay (rate, blockSize);
        proc.tickForTests();
        const int total = (int) (0.2 * rate);
        KeysRender r;
        r.out.setSize (2, total);
        r.out.clear();
        juce::AudioBuffer<float> block (2, blockSize);
        juce::MidiBuffer midi;
        for (int pos = -2048; pos < total;)
        {
            const int n = pos < 0 ? std::min (blockSize, -pos) : std::min (blockSize, total - pos);
            block.setSize (2, n, false, false, true);
            block.clear();
            midi.clear();
            if (pos == 0)
                midi.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 110), 0);
            if (pos >= 0 && between)
                between (pos, proc);
            proc.processBlock (block, midi);
            if (pos >= 0)
            {
                r.out.copyFrom (0, pos, block, 0, 0, n);
                r.out.copyFrom (1, pos, block, 1, 0, n);
            }
            pos += n;
        }
        r.reported = proc.getLatencySamples();
        proc.releaseResources();
        return r;
    }

    // The delay of `out` against `ref` (the same hit), in samples: the cross-correlation peak of their left + right sums
    // over the first 100 ms, refined by a parabola through its neighbours.
    double delayByCorrelation (const juce::AudioBuffer<float>& ref, const juce::AudioBuffer<float>& out, double rate)
    {
        constexpr int minLag = -8, maxLag = 40;
        const int n = std::min ((int) (0.1 * rate), std::min (ref.getNumSamples(), out.getNumSamples()) - maxLag);
        auto mono = [] (const juce::AudioBuffer<float>& b, int i) { return (double) b.getSample (0, i) + b.getSample (1, i); };
        std::array<double, maxLag - minLag + 1> c {};
        for (int lag = minLag; lag <= maxLag; ++lag)
            for (int i = std::max (0, -lag); i < n; ++i)
                c[(size_t) (lag - minLag)] += mono (ref, i) * mono (out, i + lag);
        int best = 1;
        for (int k = 1; k + 1 < (int) c.size(); ++k)
            if (c[(size_t) k] > c[(size_t) best]) best = k;
        const double a = c[(size_t) best - 1], b = c[(size_t) best], d = c[(size_t) best + 1];
        const double den = a - 2.0 * b + d;
        return (double) (best + minLag) + (std::abs (den) > 1.0e-30 ? 0.5 * (a - d) / den : 0.0);
    }

    // FIX-04: the synth note's delay (A4, as FIX-02 measures it) and the drum hit's, dry and through the effects (send 1),
    // each pressed on the same sample.
    struct DrumAlignment { double synth = 0.0, dry = 0.0, sent = 0.0; int reported = 0; };

    DrumAlignment drumAlignment (double rate, int quality, bool offlineRender)
    {
        Patch zero = sineA4 (0);
        off (zero, P::QualityOfflineHq);
        RenderSpec engineOnly;
        engineOnly.sampleRate = rate;
        engineOnly.seconds = 0.2;
        engineOnly.fx = false;
        engineOnly.notes = { { 0.0, 0.19, 69, 0.8f } };
        const double synthRef = phaseA4 (offline::render (zero, engineOnly), rate);

        constexpr int kick = 36;                       // C1: the kick
        DrumAlignment a;
        const auto synth = pressThroughProcessor (rate, quality, offlineRender, vibe::kMainKeys, 69, 0.0f);
        const double d = std::remainder (synthRef - phaseA4 (synth.out, rate), 2.0 * juce::MathConstants<double>::pi);
        a.synth = d / (2.0 * juce::MathConstants<double>::pi * 440.0 / rate);
        a.reported = synth.reported;
        // Dry, the path is whole samples only: the hit's first sample (the kick starts at a non-zero value; before it the
        // output is silent). Sent, the drive's oversampler smears the onset: the dry render's onset plus the sent render's
        // delay against it (same hit, same kit and velocity: only the path differs).
        const auto dry = pressThroughProcessor (rate, quality, offlineRender, vibe::kDrumsLane, kick, 0.0f).out;
        const auto sent = pressThroughProcessor (rate, quality, offlineRender, vibe::kDrumsLane, kick, 1.0f).out;
        a.dry = -1.0;
        for (int i = 0; i < dry.getNumSamples() && a.dry < 0.0; ++i)
            if (std::abs (dry.getSample (0, i)) + std::abs (dry.getSample (1, i)) > 1.0e-6f)
                a.dry = (double) i;
        a.sent = a.dry + delayByCorrelation (dry, sent, rate);
        return a;
    }
}

class QualityTests final : public juce::UnitTest
{
public:
    QualityTests() : juce::UnitTest ("Quality modes (SQ-11)", "Prismatic") {}

    void runTest() override
    {
        juce::ScopedJuceInitialiser_GUI gui;

        beginTest ("Draft, Standard and HQ play a driven filter at the same level");
        {
            RenderSpec spec;
            spec.sampleRate = 48000.0;
            spec.seconds = 0.6;
            spec.fx = false;
            spec.notes = { { 0.0, 0.5, 45, 0.8f } };
            const double standard = rmsDb (offline::render (driven (1), spec), 4800, 24000);
            for (int q : { 0, 2 })
            {
                const double other = rmsDb (offline::render (driven (q), spec), 4800, 24000);
                expect (std::abs (other - standard) < 0.3, "quality " + juce::String (q) + ": " + juce::String (other - standard, 2) + " dB");
            }
        }

        beginTest ("the amp envelope waits for the oversampled audio: Standard's onset matches Draft's, a few samples later");
        // A 2x note (LP12, wide open) and a 4x one (SQ-11b: LP24 at Standard; its cutoff kept at 5 kHz, where 1x and 4x
        // have the same group delay - near Nyquist the warped 1x filter has almost none and the comparison would measure
        // the filters, not the envelope).
        for (auto [type, cutoff] : std::initializer_list<std::pair<FilterType, float>> { { FilterType::LP12, 20000.0f }, { FilterType::LP24, 5000.0f } })
        {
            Patch p = driven (0);
            set (p, P::FltType, (float) type);
            set (p, P::FltDrive, 0.0f);
            set (p, P::FltCutoff, cutoff);
            set (p, P::FltRes, 0.0f);
            set (p, P::APos, 0.0f);                             // a sine
            set (p, P::AmpA, 0.005f);
            set (p, P::OscPhase, 0.0f);
            RenderSpec spec;
            spec.sampleRate = 48000.0;
            spec.seconds = 0.05;
            spec.fx = false;
            spec.notes = { { 0.0, 0.04, 69, 0.8f } };
            const auto draft = offline::render (p, spec);
            set (p, P::Quality, 1.0f);
            const auto standard = offline::render (p, spec);
            // The audio's delay, from the phase of the note's fundamental once it has settled (half-band delay: 3 samples
            // at 2x plus 1 to line up with the 4x notes, about 4.4 at 4x): Standard's onset, shifted back by it, follows
            // Draft's within 8 % - the amp envelope waits as long as the audio. (An integer correlation lag can land a
            // sample off the real delay, and 16-sample windows of a sine read that as 12 %.)
            auto phaseOf = [] (const juce::AudioBuffer<float>& b)
            {
                double re = 0.0, im = 0.0;
                const double w = 2.0 * juce::MathConstants<double>::pi * 440.0 / 48000.0;
                for (int i = 1200; i < 2400; ++i) { re += b.getSample (0, i) * std::cos (w * i); im -= b.getSample (0, i) * std::sin (w * i); }
                return std::atan2 (im, re);
            };
            const double delay = (phaseOf (draft) - phaseOf (standard)) / (2.0 * juce::MathConstants<double>::pi * 440.0 / 48000.0);
            const int lag = (int) std::lround (delay);
            // The attack's level in 16-sample windows (a 3-sample head start reads ~19 % high in the first ones).
            auto windowRms = [] (const juce::AudioBuffer<float>& b, int from)
            {
                double e = 0.0;
                for (int i = from; i < from + 16; ++i) e += (double) b.getSample (0, i) * b.getSample (0, i);
                return std::sqrt (e / 16.0);
            };
            double worst = 0.0;
            for (int w = 16; w < 240; w += 16)
                worst = std::max (worst, std::abs (windowRms (standard, w + lag) / std::max (1.0e-9, windowRms (draft, w)) - 1.0));
            expect (lag >= 3 && lag <= 6 && worst < 0.08, "filter " + juce::String ((int) type) + ": lag " + juce::String (lag)
                                                              + ", onset level off by " + juce::String (worst * 100.0, 1) + " %");
        }

        beginTest ("a set saved before Quality existed loads at Draft without HQ offline (it sounds as it was made)");
        {
            auto freshOwner = std::make_unique<VibeForgeProcessor>(); auto& fresh = *freshOwner;
            juce::MemoryBlock state;
            fresh.getStateInformation (state);
            auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
            expect (xml != nullptr);
            if (xml != nullptr)
            {
                juce::Array<juce::XmlElement*> drop;
                for (auto* e : xml->getChildWithTagNameIterator ("PARAM"))
                    if (e->getStringAttribute ("id") == "quality" || e->getStringAttribute ("id") == "quality_offline_hq") drop.add (e);
                for (auto* e : drop) xml->removeChildElement (e, true);
                juce::MemoryBlock older;
                juce::AudioProcessor::copyXmlToBinary (*xml, older);
                auto reopenedOwner = std::make_unique<VibeForgeProcessor>(); auto& reopened = *reopenedOwner;
                reopened.setStateInformation (older.getData(), (int) older.getSize());
                expectEquals (juce::roundToInt (reopened.getApvts().getRawParameterValue ("quality")->load()), 0);
                expect (reopened.getApvts().getRawParameterValue ("quality_offline_hq")->load() < 0.5f);
            }
            expectEquals (juce::roundToInt (fresh.getApvts().getRawParameterValue ("quality")->load()), 1, "new instances: Standard");
        }

        beginTest ("switching Engine under a sounding resonant note does not click (the voices switch at the fade's silence)");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.setPlayConfigDetails (0, 2, 48000.0, 256);
            proc.prepareToPlay (48000.0, 256);
            for (auto [id, v] : std::initializer_list<std::pair<P, float>> {
                     { P::EngineVersion, 2.0f }, { P::FltType, (float) FilterType::Ladder }, { P::FltRes, 0.9f }, { P::FltCutoff, 600.0f },
                     { P::AmpS, 1.0f }, { P::DlyOn, 0.0f }, { P::RevOn, 0.0f } })
                proc.getParam (id)->setValueNotifyingHost (spec (id).normalise (v));
            juce::AudioBuffer<float> buffer (2, 256);
            juce::MidiBuffer midi;
            std::vector<float> out;
            for (int block = 0; block < 60; ++block)
            {
                midi.clear();
                if (block == 0) midi.addEvent (juce::MidiMessage::noteOn (1, 40, (juce::uint8) 100), 0);
                if (block == 30) proc.getParam (P::EngineVersion)->setValueNotifyingHost (spec (P::EngineVersion).normalise (3.0f));
                proc.processBlock (buffer, midi);
                for (int i = 0; i < 256; ++i) out.push_back (buffer.getSample (0, i));
            }
            // The largest sample-to-sample step around the switch, re the steady note's.
            auto worstStep = [&out] (size_t from, size_t to)
            {
                float w = 0.0f;
                for (size_t i = from + 1; i < to; ++i) w = std::max (w, std::abs (out[i] - out[i - 1]));
                return w;
            };
            const float steady = worstStep (20 * 256, 30 * 256), around = worstStep (30 * 256, 36 * 256);
            expect (around <= 1.2f * steady + 1.0e-4f, "step at the switch " + juce::String (around, 4) + " vs steady " + juce::String (steady, 4));
        }

        beginTest ("the engine picks the mode per note; offline renders use HQ when HQ Offline is on");
        {
            SynthEngine engine;
            engine.prepare (48000.0, 512);
            Patch p = Patch::defaults();
            set (p, P::FltType, (float) FilterType::LP12);
            constexpr int factors[3] { 1, 2, 4 };
            for (int q = 0; q < 3; ++q)
            {
                set (p, P::Quality, (float) q);
                expectEquals (engine.oversampleFor (p), factors[q]);
            }
            // SQ-11b: Standard runs the analog-prototype filters at 4x below 88.2 kHz (also as filter 2), 2x above.
            set (p, P::Quality, 1.0f);
            for (auto type : { FilterType::LP24, FilterType::HP, FilterType::Notch, FilterType::Ladder, FilterType::Diode, FilterType::Scream })
            {
                set (p, P::FltType, (float) type);
                expectEquals (engine.oversampleFor (p), 4, "type " + juce::String ((int) type));
            }
            set (p, P::FltType, (float) FilterType::BP);
            set (p, P::Flt2On, 1.0f);
            set (p, P::Flt2Type, (float) FilterType::Ladder);
            expectEquals (engine.oversampleFor (p), 4, "a Ladder as filter 2");
            set (p, P::Flt2On, 0.0f);
            expectEquals (engine.oversampleFor (p), 2);
            {
                SynthEngine fast;
                fast.prepare (96000.0, 512);
                set (p, P::FltType, (float) FilterType::LP24);
                expectEquals (fast.oversampleFor (p), 2, "96 kHz: Standard stays 2x");
            }
            set (p, P::Quality, 0.0f);
            engine.setOffline (true);
            expectEquals (engine.oversampleFor (p), 4);
            off (p, P::QualityOfflineHq);
            expectEquals (engine.oversampleFor (p), 1);
        }

        beginTest ("a sounding note keeps its mode when Quality changes (no jump)");
        {
            SynthEngine engine;
            engine.prepare (48000.0, 512);
            Patch p = driven (1);
            Transport t;
            t.sampleRate = 48000.0;
            juce::AudioBuffer<float> out (2, 48000);
            out.clear();
            engine.noteOn (45, 0.8f, p);
            for (int pos = 0; pos < 48000; pos += 64)
            {
                if (pos == 24000) set (p, P::Quality, 2.0f);      // halfway: HQ for new notes only
                engine.render (out.getWritePointer (0, pos), out.getWritePointer (1, pos), 64, p, t);
            }
            float jump = 0.0f, typical = 0.0f;
            for (int i = 23900; i < 24100; ++i)
            {
                const float d = std::abs (out.getSample (0, i) - out.getSample (0, i - 1));
                if (i >= 24000) jump = std::max (jump, d);
                else typical = std::max (typical, d);
            }
            expect (jump < 1.5f * typical + 1.0e-4f, "step after the change " + juce::String (jump, 4) + " vs " + juce::String (typical, 4));
        }

        beginTest ("the host is told the voices' latency at the current Quality");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.setPlayConfigDetails (0, 2, 48000.0, 512);
            proc.prepareToPlay (48000.0, 512);
            const int standard = proc.getLatencySamples();
            auto setQuality = [&proc] (float q)
            {
                proc.getParam (P::Quality)->setValueNotifyingHost (spec (P::Quality).normalise (q));
                proc.tickForTests();
            };
            setQuality (0.0f);
            const int draft = proc.getLatencySamples();
            setQuality (2.0f);
            const int hq = proc.getLatencySamples();
            // SQ-11b: at 48 kHz Standard's notes all arrive with the 4x delay (the 2x ones wait for it); at 96 kHz, 2x.
            expect (draft < standard && standard == hq, juce::String (draft) + " / " + juce::String (standard) + " / " + juce::String (hq));
            expect (standard - draft >= 4 && standard - draft <= 7, "the 4x half-band delay: " + juce::String (standard - draft));
            auto fastOwner = std::make_unique<VibeForgeProcessor>(); auto& fast = *fastOwner;
            fast.setPlayConfigDetails (0, 2, 96000.0, 512);
            fast.prepareToPlay (96000.0, 512);
            const int standard96 = fast.getLatencySamples();
            fast.getParam (P::Quality)->setValueNotifyingHost (spec (P::Quality).normalise (2.0f));
            fast.tickForTests();
            expect (standard96 < fast.getLatencySamples(), "96 kHz: Standard (2x) reports less than HQ");
        }

        beginTest ("the latency the host is told against the delay measured through the plug-in (FIX-02)");
        {
            // The whole sample nearest the measured delay: Draft 4.43 -> 4, Standard 8.67 -> 9 (96 kHz 7.62 -> 8), HQ and
            // every offline render with HQ Offline on (4x) 8.93-9.00 -> 9. Before FIX-02 the drive and the voices were rounded
            // apart (HQ 8) and an offline render reported the realtime Quality's delay (96 kHz Standard 7, Draft 4).
            static const char* const names[3] { "Draft", "Standard", "HQ" };
            for (double rate : { 44100.0, 48000.0, 96000.0 })
                for (int quality = 0; quality < 3; ++quality)
                    for (auto [offlineRender, hqOffline] : { std::pair { false, true }, std::pair { true, true }, std::pair { true, false } })
                    {
                        const auto l = latencyThroughProcessor (rate, quality, offlineRender, hqOffline);
                        const auto name = juce::String (rate / 1000.0, 1) + " kHz " + names[quality]
                                        + (! offlineRender ? " realtime" : hqOffline ? " offline" : " offline without HQ Offline");
                        expect (std::abs (l.measured - l.reported) <= 0.5,
                                name + ": reported " + juce::String (l.reported) + ", measured " + juce::String (l.measured, 3));
                    }
        }

        beginTest ("a drum hit and a synth note pressed on the same sample come out together at every Quality (FIX-04)");
        {
            // The dry drums wait the reported latency exactly (Draft 4, Standard 9 (96 kHz 8), HQ / offline HQ 9) against the
            // synth's 4.43 / 8.67 (7.62) / 8.93-9.00; sent to the effects they wait the voices' delay (0 / 4 (3) / 4) and the
            // drive adds ~4.52. Before FIX-04 the dry drums came out at 0 and the sent ones at 4.52 at every Quality.
            // The sent drums pass with little to spare at HQ (8.52 against 9.00): whole-sample taps cannot do better without
            // a fractional delay, which would dull the drums; a kit with a different spectrum may move the 4.52 a little.
            static const char* const names[3] { "Draft", "Standard", "HQ" };
            for (double rate : { 44100.0, 48000.0, 96000.0 })
                for (int quality = 0; quality < 3; ++quality)
                    for (bool offlineRender : { false, true })
                    {
                        const auto a = drumAlignment (rate, quality, offlineRender);
                        const auto name = juce::String (rate / 1000.0, 1) + " kHz " + names[quality] + (offlineRender ? " offline HQ" : "");
                        const auto numbers = name + ": synth " + juce::String (a.synth, 3) + ", dry drums " + juce::String (a.dry, 3)
                                           + ", sent drums " + juce::String (a.sent, 3) + ", reported " + juce::String (a.reported);
                        logMessage (numbers);
                        expect (std::abs (a.dry - a.synth) <= 0.5, numbers);
                        expect (std::abs (a.sent - a.synth) <= 0.5, "sent: " + numbers);
                        expect (std::abs (a.dry - (double) a.reported) < 1.0e-9, "dry drums on the reported latency: " + numbers);
                    }
        }

        beginTest ("the drum bus's delay line: any sub-block size reads the same, a tap change fades over 64 samples (FIX-04)");
        {
            // Noise through taps 9 -> 4 -> 9 (Standard -> Draft -> HQ's dry waits) in sub-blocks of 1, 37 and 64 (the ring wraps
            // many times), against a plain array delay with the same fade, the change seen at the first sub-block from 600 /
            // 1400. Steady, the output is the input exactly 9 (then 4) samples late.
            constexpr int length = 3000, kFade = 64;
            juce::Random random (4);
            std::vector<float> in ((size_t) length);
            for (auto& x : in) x = random.nextFloat() * 2.0f - 1.0f;
            for (int blockSize : { 1, 37, 64 })
            {
                BusDelay line;
                line.clear();
                BusDelay::Tap tap;
                std::vector<float> outL ((size_t) length), outR ((size_t) length), wanted ((size_t) length);
                std::vector<int> target ((size_t) length);
                for (int pos = 0; pos < length; pos += blockSize)
                {
                    const int n = std::min (blockSize, length - pos), delay = pos < 600 ? 9 : pos < 1400 ? 4 : 9;
                    std::vector<float> l (in.begin() + pos, in.begin() + pos + n), r (l);
                    for (auto& x : r) x = -x;
                    line.push (l.data(), r.data(), n);
                    line.read (tap, delay, l.data(), r.data(), n);
                    std::copy (l.begin(), l.end(), outL.begin() + pos);
                    std::copy (r.begin(), r.end(), outR.begin() + pos);
                    std::fill (target.begin() + pos, target.begin() + pos + n, delay);
                }
                auto at = [&] (int i) { return i >= 0 ? in[(size_t) i] : 0.0f; };
                for (int i = 0, cur = target[0], from = cur, left = 0; i < length; ++i)
                {
                    if (target[(size_t) i] != cur) { from = cur; cur = target[(size_t) i]; left = kFade; }
                    const float b = at (i - cur);
                    if (left > 0)
                    {
                        const float t = 1.0f - (float) --left / (float) kFade, a = at (i - from);
                        wanted[(size_t) i] = a + t * (b - a);
                    }
                    else
                        wanted[(size_t) i] = b;
                }
                float worst = 0.0f;
                for (int i = 0; i < length; ++i)
                    worst = std::max ({ worst, std::abs (outL[(size_t) i] - wanted[(size_t) i]), std::abs (outR[(size_t) i] + wanted[(size_t) i]) });
                expect (juce::exactlyEqual (worst, 0.0f), "sub-blocks of " + juce::String (blockSize) + ": off the plain delay by " + juce::String (worst));
                expect (juce::exactlyEqual (outL[500], in[491]) && juce::exactlyEqual (outL[1300], in[1296]) && juce::exactlyEqual (outL[2900], in[2891]),
                        "steady: exactly 9 / 4 / 9 late");
            }
        }

        beginTest ("a Quality change while a drum hit rings fades its delay over - no click, with small host blocks too (FIX-04)");
        {
            // A kick at 48 kHz in 16-sample host blocks, HQ (9 samples late) switched to Draft (4) 20 ms in. From the switch
            // the output is the steady HQ render faded into itself 5 samples earlier over 64 samples (4 host blocks), then
            // that earlier copy: the drums move by a fade, never a jump.
            const auto steady = pressThroughProcessor (48000.0, 2, false, vibe::kDrumsLane, 36, 0.0f, 16).out;
            const auto switched = pressThroughProcessor (48000.0, 2, false, vibe::kDrumsLane, 36, 0.0f, 16, [] (int pos, VibeForgeProcessor& p)
            {
                if (pos == 960)
                    p.getParam (P::Quality)->setValueNotifyingHost (spec (P::Quality).normalise (0.0f));
            }).out;
            int change = -1;
            for (int i = 0; i < steady.getNumSamples() && change < 0; ++i)
                if (! juce::exactlyEqual (steady.getSample (0, i), switched.getSample (0, i)))
                    change = i;
            expect (change >= 960 && change < 960 + 64, "the switch reaches the drums within a sub-block: " + juce::String (change));
            float worst = 0.0f;
            for (int i = std::max (0, change); change >= 0 && i < change + 400; ++i)
            {
                const float t = std::min (1.0f, (float) (i - change + 1) / 64.0f);
                const float a = steady.getSample (0, i), b = steady.getSample (0, i + 5);
                worst = std::max (worst, std::abs (switched.getSample (0, i) - (a + t * (b - a))));
            }
            expect (change >= 0 && worst < 1.0e-6f, "off the 64-sample fade by " + juce::String (worst));
        }

        beginTest ("Standard at 48 kHz: a 2x note waits for the 4x ones - its audio lines up with HQ's (SQ-11b)");
        {
            // The audio's delay against Draft, from the phase of an A4 sine once it has settled: Standard LP12 (2x plus the
            // wait) against HQ LP12 (4x). Without the wait they differ by about 1.4 samples (review 2026-10-13 test gap).
            auto delayAt = [] (int quality)
            {
                Patch p = Patch::defaults();
                for (auto id : { P::DrvOn, P::SqOn, P::MfxOn, P::GfxOn, P::DlyOn, P::RevOn, P::PumpOn }) p[id] = 0.0f;
                set (p, P::FltType, (float) FilterType::LP12);
                set (p, P::FltCutoff, 5000.0f);
                set (p, P::FltRes, 0.0f);
                set (p, P::FltEnvAmt, 0.0f);
                set (p, P::APos, 0.0f);
                set (p, P::OscPhase, 0.0f);
                RenderSpec spec;
                spec.sampleRate = 48000.0;
                spec.seconds = 0.15;
                spec.fx = false;
                spec.notes = { { 0.0, 0.14, 69, 0.8f } };
                auto phaseOf = [&spec] (const Patch& patch)
                {
                    const auto b = offline::render (patch, spec);
                    double re = 0.0, im = 0.0;
                    const double w = 2.0 * juce::MathConstants<double>::pi * 440.0 / 48000.0;
                    for (int i = 2400; i < 6000; ++i) { re += b.getSample (0, i) * std::cos (w * i); im -= b.getSample (0, i) * std::sin (w * i); }
                    return std::atan2 (im, re);
                };
                const double draft = phaseOf (p);
                set (p, P::Quality, (float) quality);
                return (draft - phaseOf (p)) / (2.0 * juce::MathConstants<double>::pi * 440.0 / 48000.0);
            };
            const double standard = delayAt (1), hq = delayAt (2);
            expect (std::abs (standard - hq) < 0.7, "Standard " + juce::String (standard, 2) + " vs HQ " + juce::String (hq, 2) + " samples");
        }

        beginTest ("HQ with FM, sync and a driven filter: processBlock does not allocate");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.setPlayConfigDetails (0, 2, 48000.0, 512);
            proc.prepareToPlay (48000.0, 512);
            for (auto [id, v] : std::initializer_list<std::pair<P, float>> {
                     { P::Quality, 2.0f }, { P::FmAmount, 0.5f }, { P::BOn, 1.0f }, { P::BSync, 1.0f }, { P::FltDrive, 0.7f },
                     { P::Flt2On, 1.0f }, { P::FltRouting, (float) FilterRouting::Parallel }, { P::AUnison, 7.0f } })
                proc.getParam (id)->setValueNotifyingHost (spec (id).normalise (v));
            proc.tickForTests();
            juce::AudioBuffer<float> buffer (2, 512);
            juce::MidiBuffer midi;
            midi.ensureSize (256);
            long allocations = 0;
            {
                vftest::ScopedAllocCount counter;
                for (int block = 0; block < 40; ++block)
                {
                    midi.clear();
                    if (block == 0)
                        for (int n = 0; n < 8; ++n)
                            midi.addEvent (juce::MidiMessage::noteOn (1, 48 + 3 * n, (juce::uint8) 100), 0);
                    proc.processBlock (buffer, midi);
                }
                allocations = counter.count();
            }
            expectEquals ((int) allocations, 0);
            bool finite = true;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < 512; ++i) finite = finite && std::isfinite (buffer.getSample (ch, i));
            expect (finite);
        }
    }
};

static QualityTests qualityTests;
