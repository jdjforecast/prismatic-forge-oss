#include "OfflineRenderer.h"
#include "../dsp/SynthEngine.h"
#include "../dsp/fx/FxChain.h"
#include "../params/Macros.h"

namespace vf::offline
{

juce::AudioBuffer<float> render (const Patch& patch, const RenderSpec& spec, const SampleData* sample)
{
    return render (patch, spec, Automation {}, sample);
}

juce::AudioBuffer<float> render (const Patch& patch, const RenderSpec& spec, const Automation& automation, const SampleData* sample)
{
    constexpr int kBlock = 64;
    const int total = std::max (kBlock, (int) (spec.seconds * spec.sampleRate));
    juce::AudioBuffer<float> out (2, total);
    out.clear();

    SynthEngine engine;
    FxChain fx;
    engine.prepare (spec.sampleRate, kBlock);
    fx.prepare (spec.sampleRate, kBlock);
    engine.setSample (sample);
    if (spec.seed != 0)
        engine.setSeed (spec.seed);

    Patch effective;
    applyMacros (patch, effective);
    fx.settle (effective);        // the sound as it plays once loaded: no 12 ms effect fade-in on the first note

    // Events sorted by sample position.
    struct Ev { int sample; int note; float vel; bool on; };
    std::vector<Ev> events;
    for (const auto& n : spec.notes)
    {
        events.push_back ({ (int) (n.start * spec.sampleRate), n.note, n.velocity, true });
        events.push_back ({ (int) ((n.start + n.length) * spec.sampleRate), n.note, 0.0f, false });
    }
    std::stable_sort (events.begin(), events.end(), [] (const Ev& a, const Ev& b) { return a.sample < b.sample; });

    Transport t;
    t.sampleRate = spec.sampleRate;
    t.bpm = spec.bpm;
    t.playing = true;

    size_t ev = 0;
    for (int pos = 0; pos < total; pos += kBlock)
    {
        if (spec.cancel != nullptr && spec.cancel->load (std::memory_order_relaxed))
            break;
        const int n = std::min (kBlock, total - pos);
        float* l = out.getWritePointer (0, pos);
        float* r = out.getWritePointer (1, pos);
        t.ppqAtStart = pos / t.samplesPerBeat();
        if (automation)
        {
            Patch automated = patch;
            float pitch = 0.0f;
            automation ((float) pos / (float) total, automated, pitch);
            automated.clampAll();
            applyMacros (automated, effective);
            engine.setMotionPitch (pitch);
        }

        int cursor = 0;
        while (ev < events.size() && events[ev].sample < pos + n)
        {
            const int at = juce::jlimit (cursor, n, events[ev].sample - pos);
            if (at > cursor)
                engine.render (l + cursor, r + cursor, at - cursor, effective, t, cursor);
            if (events[ev].on) engine.noteOn (events[ev].note, events[ev].vel, effective);
            else               engine.noteOff (events[ev].note, effective);
            cursor = at;
            ++ev;
        }
        if (cursor < n)
            engine.render (l + cursor, r + cursor, n - cursor, effective, t, cursor);
        if (spec.fx)
            fx.process (l, r, n, effective, t);
    }
    return out;
}

RenderSpec phraseFor (Role role, double sampleRate)
{
    RenderSpec s;
    s.sampleRate = sampleRate;
    auto chord = [&] (std::initializer_list<int> notes, double len)
    {
        for (int n : notes) s.notes.push_back ({ 0.02, len, n, 0.85f });
    };

    switch (role)
    {
        case Role::Bass: case Role::Sub808: case Role::Reese: case Role::AcidBass: case Role::Growl:
        case Role::Rumble: case Role::OrganBass:
            s.seconds = 1.0; s.notes = { { 0.02, 0.35, 36, 0.9f }, { 0.5, 0.35, 36, 0.9f } };
            break;
        case Role::LogDrum:
            s.seconds = 0.8; s.notes = { { 0.02, 0.2, 45, 0.9f }, { 0.4, 0.2, 45, 0.9f } };
            break;
        case Role::Kick:  s.seconds = 0.6; s.notes = { { 0.02, 0.2, 36, 1.0f } }; break;
        case Role::Snare: case Role::Clap: case Role::Perc:
                          s.seconds = 0.5; s.notes = { { 0.02, 0.15, 48, 1.0f } }; break;
        case Role::HiHat: s.seconds = 0.4; s.notes = { { 0.02, 0.05, 72, 1.0f }, { 0.2, 0.05, 72, 1.0f } }; break;
        case Role::Pad: case Role::Atmos: case Role::Drone:
            s.seconds = 3.0; chord ({ 48, 52, 55 }, 2.5);
            break;
        case Role::Keys: case Role::Stab: case Role::SupersawLead:
            s.seconds = 1.2; chord ({ 48, 52, 55, 59 }, 0.7);
            break;
        case Role::Hoover: case Role::VocalChop:
            s.seconds = 1.2; s.notes = { { 0.02, 0.8, 60, 0.9f } };
            break;
        case Role::Lead: case Role::Pluck: case Role::Bell: case Role::Arp: default:
            s.seconds = 1.2; s.notes = { { 0.02, 0.3, 60, 0.9f }, { 0.4, 0.3, 64, 0.9f }, { 0.8, 0.3, 67, 0.9f } };
            break;
    }
    return s;
}

namespace
{
    // RBJ biquad (direct form I), enough for loudness weighting.
    struct Biquad
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        float process (float xf) noexcept
        {
            const double x = xf, y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            x2 = x1; x1 = x; y2 = y1; y1 = y;
            return (float) y;
        }
        static Biquad highShelf (double sr, double f0, double gainDb, double q)
        {
            const double A = std::pow (10.0, gainDb / 40.0), w = 2.0 * juce::MathConstants<double>::pi * f0 / sr;
            const double alpha = std::sin (w) / (2.0 * q), c = std::cos (w), sq = 2.0 * std::sqrt (A) * alpha;
            const double a0 = (A + 1) - (A - 1) * c + sq;
            Biquad b;
            b.b0 = A * ((A + 1) + (A - 1) * c + sq) / a0;
            b.b1 = -2 * A * ((A - 1) + (A + 1) * c) / a0;
            b.b2 = A * ((A + 1) + (A - 1) * c - sq) / a0;
            b.a1 = 2 * ((A - 1) - (A + 1) * c) / a0;
            b.a2 = ((A + 1) - (A - 1) * c - sq) / a0;
            return b;
        }
        static Biquad highPass (double sr, double f0, double q)
        {
            const double w = 2.0 * juce::MathConstants<double>::pi * f0 / sr, alpha = std::sin (w) / (2.0 * q), c = std::cos (w);
            const double a0 = 1 + alpha;
            Biquad b;
            b.b0 = (1 + c) / 2 / a0; b.b1 = -(1 + c) / a0; b.b2 = (1 + c) / 2 / a0;
            b.a1 = -2 * c / a0; b.a2 = (1 - alpha) / a0;
            return b;
        }
    };
}

float loudnessDb (const juce::AudioBuffer<float>& buffer, double sampleRate)
{
    // Momentary loudness (ITU-R BS.1770 K-weighting, 400 ms windows every 100 ms), maximum window:
    // what a loudness meter shows on the hit. Short, decaying sounds are no longer under-read.
    const int n = buffer.getNumSamples();
    if (n == 0) return -100.0f;
    const int channels = std::min (2, buffer.getNumChannels());
    std::vector<double> power ((size_t) n, 0.0);
    for (int ch = 0; ch < channels; ++ch)
    {
        auto shelf = Biquad::highShelf (sampleRate, 1681.97, 3.999, 0.7071);
        auto hp = Biquad::highPass (sampleRate, 38.13, 0.5003);
        const float* x = buffer.getReadPointer (ch);
        for (int i = 0; i < n; ++i)
        {
            const double y = hp.process (shelf.process (x[i]));
            power[(size_t) i] += y * y * (channels == 1 ? 2.0 : 1.0);   // mono counts as both speakers
        }
    }
    const int win = std::max (1, (int) (0.4 * sampleRate)), hop = std::max (1, (int) (0.1 * sampleRate));
    double best = 0.0;
    if (n <= win)
    {
        double sum = 0.0;
        for (auto v : power) sum += v;
        best = sum / win;
    }
    else
    {
        double sum = 0.0;
        for (int i = 0; i < win; ++i) sum += power[(size_t) i];
        best = sum;
        for (int start = hop; start + win <= n; start += hop)
        {
            for (int i = start - hop; i < start; ++i) sum -= power[(size_t) i];
            for (int i = start + win - hop; i < start + win; ++i) sum += power[(size_t) i];
            best = std::max (best, sum);
        }
        best /= win;
    }
    if (best <= 1.0e-12) return -100.0f;
    return (float) (-0.691 + 10.0 * std::log10 (best));
}

float peakDb (const juce::AudioBuffer<float>& buffer)
{
    const float peak = buffer.getMagnitude (0, buffer.getNumSamples());
    return peak > 1.0e-9f ? juce::Decibels::gainToDecibels (peak) : -180.0f;
}

float matchLoudness (Patch& patch, Role role, float targetDb, float* peakAtUnity)
{
    patch[P::PatchLevel] = 0.0f;
    const auto phrase = phraseFor (role);
    const auto audio = render (patch, phrase);
    const float measured = loudnessDb (audio, phrase.sampleRate);
    const float peak = peakDb (audio);
    if (peakAtUnity != nullptr)
        *peakAtUnity = peak;
    if (measured < -90.0f)
        return measured;
    // Never push transients into the output limiter: keep the peak at or below -3 dBFS.
    const float gain = std::min (targetDb - measured, kPeakCeilingDb - peak);
    patch[P::PatchLevel] = vf::spec (P::PatchLevel).clamp (gain);
    return measured;
}

} // namespace vf::offline
