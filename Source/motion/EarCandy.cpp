#include "EarCandy.h"
#include "MotionEngine.h"
#include "../ai/PatchEdit.h"
#include "../dsp/fx/FxChain.h"
#include "../params/Macros.h"
#include "../presets/PresetManager.h"
#include "../render/OfflineRenderer.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <random>

namespace vf::earcandy
{

using namespace edit;

namespace
{
    constexpr float kPi = 3.14159265f;

    const char* const names[] { "Riser", "Downlifter", "Impact", "Reverse swell", "Stutter", "Tape stop", "Shimmer cloud", "Noise sweep" };
    const char* const descriptions[] {
        "Your sound rising in pitch and brightness with a noise wash - into a drop",
        "Falls away in pitch and brightness - out of a drop or into a breakdown",
        "Sub drop + noise burst + reverb tail - for the downbeat of a drop",
        "Your chord, drowned in reverb and reversed - sucks into the next section",
        "Your sound chopped in 1/8 -> 1/16 -> 1/32 repeats - a DJ-style roll",
        "Your sound slowing to a stop like a turntable losing power",
        "A shimmering, granular cloud of your chord - for breakdowns and intros",
        "Filtered noise sweeping up - classic transition whoosh",
    };

    double secondsFor (int bars, double bpm) { return bars * 4.0 * 60.0 / bpm; }

    // Tonic chord of the key, voiced around middle C.
    std::vector<int> chordNotes (int key, theory::Scale scale, theory::Voicing v = theory::Voicing::Triad, int base = 60)
    {
        int notes[8];
        const int n = theory::voice (theory::diatonicChord (key, scale, 0), v, base, nullptr, 0, notes, 8);
        return std::vector<int> (notes, notes + n);
    }

    RenderSpec heldChord (const std::vector<int>& notes, double seconds, double holdSeconds, double sr, double bpm,
                          const std::atomic<bool>* cancel)
    {
        RenderSpec spec;
        spec.cancel = cancel;
        spec.sampleRate = sr;
        spec.seconds = seconds;
        spec.bpm = bpm;
        for (int n : notes) spec.notes.push_back ({ 0.0, holdSeconds, n, 0.85f });
        return spec;
    }

    // Sustained version of the current sound: long release so risers don't stop dead.
    Patch sustained (Patch p)
    {
        set (p, P::AmpS, std::max (p[P::AmpS], 0.8f));
        set (p, P::AmpA, std::min (p[P::AmpA], 0.05f));
        set (p, P::AmpR, std::max (p[P::AmpR], 0.3f));
        off (p, P::PumpOn);
        return p;                                    // macros stay where the user set them (review m12)
    }

    void normalise (juce::AudioBuffer<float>& b, float peakDb = -1.0f)
    {
        const float peak = b.getMagnitude (0, b.getNumSamples());
        if (peak > 1.0e-6f)
            b.applyGain (juce::Decibels::decibelsToGain (peakDb) / peak);
    }

    void fade (juce::AudioBuffer<float>& b, int inSamples, int outSamples)
    {
        const int n = b.getNumSamples();
        inSamples = std::min (inSamples, n / 2);
        outSamples = std::min (outSamples, n / 2);
        if (inSamples > 0) b.applyGainRamp (0, inSamples, 0.0f, 1.0f);
        if (outSamples > 0) b.applyGainRamp (n - outSamples, outSamples, 1.0f, 0.0f);
    }

    // Big-reverb wash via the plugin's own FX chain.
    void reverbWash (juce::AudioBuffer<float>& b, double sr, float mix, float size, float decay, float shimmer = 0.0f)
    {
        FxChain fx;
        fx.prepare (sr, 64);
        Patch p = Patch::defaults();
        for (auto id : { P::DrvOn, P::MfxOn, P::GfxOn, P::DlyOn, P::PumpOn, P::SqOn, P::DimOn }) p[id] = 0.0f;
        reverb (p, mix, size, decay, 0.3f, 20.0f);
        if (shimmer > 0.0f)
        {
            on (p, P::GfxOn);
            set (p, P::GfxShimmer, shimmer);
            set (p, P::GfxMix, 0.4f);
        }
        Patch eff;
        applyMacros (p, eff);
        Transport t;
        t.sampleRate = sr;
        for (int pos = 0; pos < b.getNumSamples(); pos += 64)
        {
            const int n = std::min (64, b.getNumSamples() - pos);
            fx.process (b.getWritePointer (0, pos), b.getWritePointer (1, pos), n, eff, t);
        }
    }

    // State-variable band-pass for noise sweeps (TPT form, stable under fast modulation).
    struct Svf
    {
        float ic1 = 0.0f, ic2 = 0.0f;
        float bandpass (float x, float cutoff, float q, float sr)
        {
            const float g = std::tan (kPi * std::min (cutoff, sr * 0.45f) / sr), k = 1.0f / q;
            const float a1 = 1.0f / (1.0f + g * (g + k)), a2 = g * a1, a3 = g * a2;
            const float v3 = x - ic2, v1 = a1 * ic1 + a2 * v3, v2 = ic2 + a2 * ic1 + a3 * v3;
            ic1 = 2.0f * v1 - ic1;
            ic2 = 2.0f * v2 - ic2;
            return v1;
        }
    };

    juce::AudioBuffer<float> noiseSweep (double sr, double seconds, float fromHz, float toHz, uint32_t seed, float qFrom = 1.0f, float qTo = 4.0f)
    {
        const int n = (int) (seconds * sr);
        juce::AudioBuffer<float> b (2, n);
        std::mt19937 rng (seed);
        std::uniform_real_distribution<float> u (-1.0f, 1.0f);
        Svf l, r;
        for (int i = 0; i < n; ++i)
        {
            const float t = (float) i / (float) n;
            const float cutoff = fromHz * std::pow (toHz / fromHz, t);
            const float q = qFrom + (qTo - qFrom) * t;
            const float g = 0.2f + 0.8f * t * t;
            b.setSample (0, i, l.bandpass (u (rng), cutoff, q, (float) sr) * g);
            b.setSample (1, i, r.bandpass (u (rng), cutoff * 1.03f, q, (float) sr) * g);
        }
        return b;
    }
}

const char* name (Type t) { return names[juce::jlimit (0, kNumTypes - 1, (int) t)]; }
const char* description (Type t) { return descriptions[juce::jlimit (0, kNumTypes - 1, (int) t)]; }

int defaultBars (Type t)
{
    switch (t)
    {
        case Type::Riser: return 4;
        case Type::Downlifter: return 2;
        case Type::Impact: return 2;
        case Type::ReverseSwell: return 2;
        case Type::Stutter: return 1;
        case Type::TapeStop: return 1;
        case Type::ShimmerCloud: return 4;
        case Type::NoiseSweep: return 4;
        case Type::Count: break;
    }
    return 2;
}

juce::AudioBuffer<float> render (const Request& rq)
{
    const double sr = rq.sampleRate;
    const double seconds = secondsFor (std::max (1, rq.bars), rq.bpm);
    const int total = (int) (seconds * sr);
    const auto chord = chordNotes (rq.key, rq.scale);
    juce::AudioBuffer<float> out;

    switch (rq.type)
    {
        case Type::Riser:
        case Type::Downlifter:
        {
            const bool up = rq.type == Type::Riser;
            auto p = sustained (rq.patch);
            const float baseCut = p[P::FltCutoff];
            out = offline::render (p, heldChord (chord, seconds, seconds, sr, rq.bpm, rq.cancel.get()),
                                   [up, baseCut] (float t, Patch& patch, float& pitch)
                                   {
                                       const float k = up ? t * t : 1.0f - (1.0f - t) * (1.0f - t);
                                       pitch = up ? 12.0f * k : -12.0f * k;
                                       set (patch, P::FltCutoff, baseCut * std::pow (2.0f, up ? 3.0f * k - 1.0f : -3.0f * k));
                                       on (patch, P::RevOn);
                                       set (patch, P::RevMix, 0.2f + 0.4f * (up ? k : t));
                                       set (patch, P::NoiseLevel, (up ? k : 1.0f - k) * 0.35f);
                                   }, rq.sample.get());
            auto noise = noiseSweep (sr, seconds, up ? 300.0f : 9000.0f, up ? 9000.0f : 300.0f, rq.seed);
            if (! up) noise.reverse (0, noise.getNumSamples());
            for (int ch = 0; ch < 2; ++ch) out.addFrom (ch, 0, noise, ch, 0, std::min (out.getNumSamples(), noise.getNumSamples()), 0.35f);
            if (up) out.applyGainRamp (0, total, 0.15f, 1.0f);
            else    out.applyGainRamp (0, total, 1.0f, 0.0f);
            break;
        }

        case Type::Impact:
        {
            out.setSize (2, total);
            out.clear();
            std::mt19937 rng (rq.seed);
            std::uniform_real_distribution<float> u (-1.0f, 1.0f);
            double phase = 0.0;
            Svf hp;
            for (int i = 0; i < total; ++i)
            {
                const double t = i / sr;
                const double hz = 32.0 + 70.0 * std::exp (-t / 0.12);                     // sub drop
                phase += 2.0 * juce::MathConstants<double>::pi * hz / sr;
                const float sub = (float) std::sin (phase) * (float) std::exp (-t / 0.9) * std::min (1.0f, (float) (t / 0.002));
                const float burst = hp.bandpass (u (rng), 2500.0f, 0.7f, (float) sr) * (float) std::exp (-t / 0.09) * 1.5f;
                out.setSample (0, i, sub * 0.9f + burst);
                out.setSample (1, i, sub * 0.9f + burst * 0.9f);
            }
            reverbWash (out, sr, 0.35f, 0.95f, 4.5f);
            break;
        }

        case Type::ReverseSwell:
        {
            // The chord rings into a huge reverb, then the whole thing is played backwards.
            auto p = sustained (rq.patch);
            const double hold = std::min (seconds * 0.4, 60.0 / rq.bpm * 2.0);
            out = offline::render (p, heldChord (chord, seconds, hold, sr, rq.bpm, rq.cancel.get()), rq.sample.get());
            reverbWash (out, sr, 0.75f, 0.95f, 6.0f);
            out.reverse (0, out.getNumSamples());
            fade (out, (int) (0.05 * sr), (int) (0.004 * sr));
            break;
        }

        case Type::Stutter:
        {
            // One beat of the sound, re-triggered in 1/8, then 1/16, then 1/32 slices.
            auto p = sustained (rq.patch);
            const double beat = 60.0 / rq.bpm;
            const auto hit = offline::render (p, heldChord (chord, beat, beat, sr, rq.bpm, rq.cancel.get()), rq.sample.get());
            out.setSize (2, total);
            out.clear();
            const int fadeLen = (int) (0.002 * sr);
            int pos = 0;
            while (pos < total)
            {
                const float t = (float) pos / (float) total;
                const double sliceBeats = t < 0.5f ? 0.5 : (t < 0.75f ? 0.25 : 0.125);
                const int slice = std::max (fadeLen * 3, (int) (sliceBeats * beat * sr));
                const int n = std::min ({ slice, total - pos, hit.getNumSamples() });
                const float gain = 0.5f + 0.5f * t;
                for (int ch = 0; ch < 2; ++ch)
                {
                    out.addFrom (ch, pos, hit, ch, 0, n, gain);
                    out.applyGainRamp (ch, pos, std::min (fadeLen, n), 0.0f, 1.0f);
                    if (n > fadeLen) out.applyGainRamp (ch, pos + n - fadeLen, fadeLen, 1.0f, 0.0f);
                }
                pos += slice;
            }
            break;
        }

        case Type::TapeStop:
        {
            auto p = sustained (rq.patch);
            const auto src = offline::render (p, heldChord (chord, seconds * 1.1, seconds * 1.1, sr, rq.bpm, rq.cancel.get()), rq.sample.get());
            out.setSize (2, total);
            out.clear();
            double read = 0.0;
            for (int i = 0; i < total; ++i)
            {
                const double t = (double) i / total;
                const double rate = t < 0.25 ? 1.0 : std::pow (1.0 - (t - 0.25) / 0.75, 1.6);   // holds, then slows to a stop
                const int k = (int) read;
                if (k + 1 >= src.getNumSamples()) break;
                const float frac = (float) (read - k);
                for (int ch = 0; ch < 2; ++ch)
                    out.setSample (ch, i, src.getSample (ch, k) + frac * (src.getSample (ch, k + 1) - src.getSample (ch, k)));
                read += rate;
            }
            fade (out, 0, (int) (0.02 * sr));
            break;
        }

        case Type::ShimmerCloud:
        {
            auto p = sustained (rq.patch);
            set (p, P::AmpA, 0.8f);
            on (p, P::GfxOn);
            set (p, P::GfxShimmer, 0.7f);
            set (p, P::GfxMix, 0.55f);
            set (p, P::GfxDensity, 30.0f);
            reverb (p, 0.5f, 0.9f, 7.0f);
            out = offline::render (p, heldChord (chordNotes (rq.key, rq.scale, theory::Voicing::Spread, 64), seconds, seconds * 0.7, sr, rq.bpm, rq.cancel.get()), rq.sample.get());
            fade (out, (int) (0.3 * sr), (int) (0.5 * sr));
            break;
        }

        case Type::NoiseSweep:
        {
            out = noiseSweep (sr, seconds, 150.0f, 12000.0f, rq.seed, 0.8f, 6.0f);
            reverbWash (out, sr, 0.3f, 0.8f, 2.5f);
            fade (out, (int) (0.1 * sr), (int) (0.01 * sr));
            break;
        }

        case Type::Count:
            break;
    }

    if (out.getNumSamples() != total)
    {
        juce::AudioBuffer<float> fixed (2, total);
        fixed.clear();
        for (int ch = 0; ch < 2; ++ch)
            fixed.copyFrom (ch, 0, out, std::min (ch, out.getNumChannels() - 1), 0, std::min (total, out.getNumSamples()));
        out = std::move (fixed);
    }
    // Guard against NaN / silence, then level.
    for (int ch = 0; ch < 2; ++ch)
    {
        auto* d = out.getWritePointer (ch);
        for (int i = 0; i < total; ++i)
            if (! std::isfinite (d[i])) d[i] = 0.0f;
    }
    normalise (out, -1.0f);
    return out;
}

juce::File rendersDir()
{
    return presets::rootDir().getParentDirectory().getChildFile ("Renders");
}

juce::File writeWav (const juce::AudioBuffer<float>& audio, double sampleRate, const juce::String& nameIn, const juce::File& folderIn)
{
    const auto folder = folderIn == juce::File() ? rendersDir() : folderIn;
    folder.createDirectory();
    const auto stamp = juce::Time::getCurrentTime().formatted ("%Y%m%d-%H%M%S");
    const auto file = folder.getNonexistentChildFile (juce::File::createLegalFileName ("PrismaticForge_" + nameIn.replaceCharacter (' ', '-') + "_" + stamp), ".wav", false);
    std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                   .withSampleRate (sampleRate)
                                                   .withNumChannels (audio.getNumChannels())
                                                   .withBitsPerSample (24));
    if (writer == nullptr)
        return {};
    writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
    writer.reset();
    return file;
}

std::vector<Suggestion> suggest (Genre genre, Section section, int count)
{
    using S = motion::Scene;
    auto candy = [] (Type t, int bars, juce::String why) { Suggestion s; s.type = t; s.bars = bars; s.title = juce::String (name (t)) + " (" + juce::String (bars) + (bars == 1 ? " bar)" : " bars)"); s.why = std::move (why); return s; };
    auto scene = [] (S sc, juce::String why) { Suggestion s; s.isScene = true; s.scene = (int) sc; s.title = juce::String (motion::definition (sc).name) + " scene"; s.why = std::move (why); return s; };

    std::vector<Suggestion> out;
    const bool edm = genre == Genre::BigRoom || genre == Genre::FutureBass || genre == Genre::Trance || genre == Genre::ProgressiveHouse || genre == Genre::HardDance;
    const bool techno = genre == Genre::MelodicTechno || genre == Genre::HardTechno || genre == Genre::MinimalTechno || genre == Genre::AcidTechno;
    const bool house = genre == Genre::DeepHouse || genre == Genre::TechHouse || genre == Genre::AfroHouse || genre == Genre::UKGarage;
    const bool bass = genre == Genre::Dubstep || genre == Genre::NeuroDnB || genre == Genre::LiquidDnB || genre == Genre::Jungle;
    const bool urban = genre == Genre::Trap || genre == Genre::Drill || genre == Genre::Reggaeton || genre == Genre::Dembow || genre == Genre::Phonk;

    switch (section)
    {
        case Section::Build:
            out.push_back (candy (Type::Riser, edm ? 8 : 4, "Lifts the energy right into the drop"));
            out.push_back (scene (S::Build, "Opens the filter and adds pump over the build - print it to see the automation"));
            out.push_back (candy (Type::NoiseSweep, 4, "A whoosh under the riser makes the build feel bigger"));
            if (bass) out.push_back (candy (Type::Stutter, 1, "A last-bar roll is a DnB / dubstep signature"));
            out.push_back (scene (S::Drop, "One bar of tension, then the drop slams back in"));
            break;
        case Section::Drop:
            out.push_back (candy (Type::Impact, 2, "Marks the downbeat of the drop"));
            if (urban) out.push_back (candy (Type::TapeStop, 1, "A tape stop before the drop is a trap / reggaeton classic"));
            out.push_back (scene (S::Fill, "An echo-out on the last bar keeps the drop moving"));
            out.push_back (candy (Type::ReverseSwell, 1, "Sucks the ear into the drop"));
            break;
        case Section::Breakdown:
            out.push_back (scene (S::Breakdown, "Darker, wider, more space - lets the track breathe"));
            out.push_back (candy (Type::ShimmerCloud, 4, "An ethereal bed made from your own chord"));
            out.push_back (candy (Type::Downlifter, 2, "Eases out of the drop into the breakdown"));
            out.push_back (candy (Type::ReverseSwell, 2, "Pulls into the breakdown"));
            break;
        case Section::Intro:
            out.push_back (candy (Type::ShimmerCloud, 4, "Sets the mood before the beat comes in"));
            out.push_back (candy (Type::NoiseSweep, 2, "Introduces the first phrase"));
            out.push_back (candy (Type::ReverseSwell, 1, "Pulls the listener into the first beat"));
            if (techno || house) out.push_back (scene (S::Build, "A slow filter build over 16 bars (set Length to 16)"));
            break;
        case Section::Outro:
            out.push_back (scene (S::WashOut, "Drowns the last bars in reverb for a smooth DJ mix-out"));
            out.push_back (candy (Type::Downlifter, 4, "Brings the energy down"));
            out.push_back (candy (Type::TapeStop, 1, "A dramatic stop at the very end"));
            break;
        case Section::Any:
            out.push_back (candy (Type::Riser, 4, "The most-used transition in electronic music"));
            out.push_back (candy (Type::Impact, 2, "For any downbeat that needs weight"));
            out.push_back (candy (Type::ReverseSwell, 2, "Great before a vocal or a new section"));
            if (techno) out.push_back (scene (S::WashOut, "Techno transitions love a reverb wash"));
            if (house) out.push_back (scene (S::Fill, "House fills: an echo-out on bar 8 or 16"));
            if (bass) out.push_back (candy (Type::Stutter, 1, "Rolls and stutters for bass music"));
            if (urban) out.push_back (candy (Type::TapeStop, 1, "Tape stops for trap / reggaeton switch-ups"));
            out.push_back (candy (Type::ShimmerCloud, 4, "Ear candy for breakdowns"));
            break;
    }
    if ((int) out.size() > count) out.resize ((size_t) count);
    return out;
}

} // namespace vf::earcandy
