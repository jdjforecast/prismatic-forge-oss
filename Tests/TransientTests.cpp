// SQ-10: the transient layer starts with the note, sample-accurately, at every Quality, and ends on time.
#include "TestHelpers.h"
#include "dsp/SampleData.h"
#include "render/OfflineRenderer.h"
#include <limits>

using namespace vf;

namespace
{
    constexpr double kRate = 48000.0;

    // The note's first non-zero output sample (note-on at sample 100 of the first block), or -1.
    int firstSound (Patch p, int quality, const SampleData* sample = nullptr, std::vector<float>* out = nullptr)
    {
        p[P::Quality] = (float) quality;
        p[P::QualityOfflineHq] = 0.0f;
        SynthEngine engine;
        engine.prepare (kRate, 256);
        engine.setSample (sample);
        auto t = vftest::makeTransport (kRate);
        juce::AudioBuffer<float> b (2, 256);
        int first = -1;
        for (int block = 0; block < 40; ++block)
        {
            juce::MidiBuffer midi;
            if (block == 0) midi.addEvent (juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100), 100);
            if (block == 20) midi.addEvent (juce::MidiMessage::noteOff (1, 60), 0);
            engine.process (b, midi, p, t);
            for (int i = 0; i < 256; ++i)
            {
                const float v = b.getSample (0, i);
                if (out != nullptr) out->push_back (v);
                if (first < 0 && v != 0.0f) first = block * 256 + i;
            }
        }
        return first;
    }

    Patch silentBody()
    {
        auto p = Patch::defaults();
        p[P::AOn] = 0.0f; p[P::BOn] = 0.0f; p[P::SubLevel] = 0.0f; p[P::NoiseLevel] = 0.0f; p[P::SmpLevel] = 0.0f;
        return p;
    }
}

class TransientTests final : public juce::UnitTest
{
public:
    TransientTests() : juce::UnitTest ("Transient layer (SQ-10)", "Prismatic") {}

    void runTest() override
    {
        beginTest ("off by default: nothing is added");
        expect (firstSound (silentBody(), 0) < 0);

        beginTest ("sample-accurate: the layer starts on the same sample as the body, at Draft, Standard and HQ");
        for (int quality : { 0, 1, 2 })
        {
            auto layer = silentBody();
            layer[P::TrOn] = 1.0f;
            layer[P::TrType] = (float) (int) TransientLayer::Type::NoiseBurst;
            auto body = Patch::defaults();                    // white noise only: sounds from its first sample
            body[P::AOn] = 0.0f; body[P::BOn] = 0.0f; body[P::SubLevel] = 0.0f; body[P::NoiseLevel] = 1.0f;
            body[P::AmpA] = 0.0f;
            const int layerStart = firstSound (layer, quality), bodyStart = firstSound (body, quality);
            expectEquals (layerStart, bodyStart, "quality " + juce::String (quality));
            if (quality == 0) expectEquals (layerStart, 100, "Draft: the note-on's own sample");
        }

        beginTest ("every type sounds, and is silent once its length (and the body's delay) has passed");
        {
            SampleData smp;
            smp.sampleRate = 44100.0;
            smp.buffer.setSize (1, 4410);
            for (int i = 0; i < 4410; ++i) smp.buffer.setSample (0, i, 0.8f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * i / 44100.0));
            for (int type = 0; type <= (int) TransientLayer::Type::Sample; ++type)
                for (float lengthMs : { 10.0f, 40.0f })
                {
                    auto p = silentBody();
                    p[P::TrOn] = 1.0f;
                    p[P::TrType] = (float) type;
                    p[P::TrLength] = lengthMs;
                    p[P::TrStart] = 0.2f;
                    std::vector<float> out;
                    const int start = firstSound (p, 0, &smp, &out);
                    double early = 0.0, late = 0.0;
                    const int len = (int) std::lround (lengthMs * 0.001 * kRate);
                    for (size_t i = 0; i < out.size(); ++i)
                    {
                        if ((int) i >= start && (int) i < start + len) early += (double) out[i] * out[i];
                        if ((int) i >= start + len) late += (double) out[i] * out[i];
                    }
                    const juce::String what = "type " + juce::String (type) + ", " + juce::String (lengthMs) + " ms";
                    expect (start >= 100 && early > 1.0e-4, what + ": sounds (" + juce::String (early) + ")");
                    expect (late == 0.0, what + ": silent after its length (" + juce::String (late) + ")");
                }
        }

        beginTest ("the layer starts with the body's audio, not just its envelope (Standard: 2x LP12 and 4x LP24)");
        for (auto type : { FilterType::LP12, FilterType::LP24 })
        {
            // The body's audio delay at Standard against Draft (the phase of a settled A4 sine), and the layer's first sample
            // at Standard against Draft's: they agree within a sample (review 2026-10-13: the old test compared the
            // envelope's delay with itself).
            auto sine = Patch::defaults();
            for (auto id : { P::DrvOn, P::SqOn, P::MfxOn, P::GfxOn, P::DlyOn, P::RevOn, P::PumpOn }) sine[id] = 0.0f;
            sine[P::FltType] = (float) type; sine[P::FltCutoff] = 5000.0f; sine[P::FltRes] = 0.0f; sine[P::FltEnvAmt] = 0.0f;
            sine[P::APos] = 0.0f; sine[P::OscPhase] = 0.0f;
            RenderSpec spec;
            spec.sampleRate = kRate;
            spec.seconds = 0.2;
            spec.fx = false;
            spec.notes = { { 0.0, 0.18, 69, 0.8f } };
            auto phaseAt = [&spec, &sine] (float quality)
            {
                auto p = sine;
                p[P::Quality] = quality;
                const auto b = offline::render (p, spec);
                double re = 0.0, im = 0.0;
                const double w = 2.0 * juce::MathConstants<double>::pi * 440.0 / kRate;
                for (int i = 3000; i < 6000; ++i) { re += b.getSample (0, i) * std::cos (w * i); im -= b.getSample (0, i) * std::sin (w * i); }
                return std::atan2 (im, re);
            };
            const double audioDelay = (phaseAt (0.0f) - phaseAt (1.0f)) / (2.0 * juce::MathConstants<double>::pi * 440.0 / kRate);
            auto layer = silentBody();
            layer[P::TrOn] = 1.0f;
            layer[P::TrType] = (float) TransientLayer::Type::NoiseBurst;
            layer[P::FltType] = (float) type;
            const int draftStart = firstSound (layer, 0), standardStart = firstSound (layer, 1);
            expect (std::abs ((double) (standardStart - draftStart) - audioDelay) <= 1.0,
                    "filter " + juce::String ((int) type) + ": layer " + juce::String (standardStart - draftStart) + " samples later, body "
                        + juce::String (audioDelay, 2));
        }

        beginTest ("a Sample attack stops when the sample is swapped mid-burst; it never reads the old one (review C2)");
        {
            SampleData oldSample, newSample;
            for (auto* s : { &oldSample, &newSample })
            {
                s->sampleRate = kRate;
                s->buffer.setSize (1, 9600);
                for (int i = 0; i < 9600; ++i) s->buffer.setSample (0, i, 0.5f * (float) std::sin (0.05 * i));
            }
            auto p = silentBody();
            p[P::TrOn] = 1.0f;
            p[P::TrType] = (float) TransientLayer::Type::Sample;
            p[P::TrLength] = 50.0f;
            SynthEngine engine;
            engine.prepare (kRate, 256);
            engine.setSample (&oldSample);
            auto t = vftest::makeTransport (kRate);
            std::vector<float> l (256), r (256);
            engine.noteOn (60, 0.8f, p);
            engine.render (l.data(), r.data(), 256, p, t);
            engine.setSample (&newSample);                       // swapped; the old buffer turns to garbage
            for (int i = 0; i < 9600; ++i) oldSample.buffer.setSample (0, i, std::numeric_limits<float>::quiet_NaN());
            bool finite = true;
            for (int block = 0; block < 20; ++block)
            {
                std::fill (l.begin(), l.end(), 0.0f);
                std::fill (r.begin(), r.end(), 0.0f);
                engine.render (l.data(), r.data(), 256, p, t);
                for (int i = 0; i < 256; ++i) finite = finite && std::isfinite (l[(size_t) i]) && std::isfinite (r[(size_t) i]);
            }
            expect (finite);
        }

        beginTest ("a chord's click is as loud as one note's (Click), not six times (review I2)");
        {
            auto peakOf = [] (std::initializer_list<int> notes, TransientLayer::Type type)
            {
                auto p = silentBody();
                p[P::TrOn] = 1.0f;
                p[P::TrType] = (float) type;
                p[P::Quality] = 0.0f;
                SynthEngine engine;
                engine.prepare (kRate, 256);
                auto t = vftest::makeTransport (kRate);
                for (int n : notes) engine.noteOn (n, 0.8f, p);
                std::vector<float> l (256), r (256);
                float peak = 0.0f;
                for (int block = 0; block < 8; ++block)
                {
                    std::fill (l.begin(), l.end(), 0.0f);
                    std::fill (r.begin(), r.end(), 0.0f);
                    engine.render (l.data(), r.data(), 256, p, t);
                    for (float v : l) peak = std::max (peak, std::abs (v));
                }
                return 20.0f * std::log10 (std::max (1.0e-9f, peak));
            };
            const float one = peakOf ({ 60 }, TransientLayer::Type::Click), six = peakOf ({ 48, 55, 60, 63, 67, 72 }, TransientLayer::Type::Click);
            expect (six - one < 1.0f, juce::String (six - one, 2) + " dB louder");
            const float metalOne = peakOf ({ 60 }, TransientLayer::Type::MetalTick), metalSix = peakOf ({ 48, 55, 60, 63, 67, 72 }, TransientLayer::Type::MetalTick);
            expect (metalSix - metalOne < 4.0f, "metal: " + juce::String (metalSix - metalOne, 2) + " dB louder");
        }
    }
};

static TransientTests transientTests;
