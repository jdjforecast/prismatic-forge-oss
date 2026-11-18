#include "SoundMatcher.h"
#include "SoundToPatch.h"
#include "../ai/Archetypes.h"
#include "../ai/PatchEdit.h"
#include <random>

namespace vf::matcher
{

using namespace edit;

namespace
{
    // One searchable dimension: normalised 0..1 <-> real parameter value.
    struct SearchDim { P param; float lo, hi; bool log; };

    const std::vector<SearchDim>& searchSpace()
    {
        static const std::vector<SearchDim> dims {
            { P::APos, 0.0f, 1.0f, false },       { P::ADetune, 0.0f, 1.0f, false },    { P::AUnison, 1.0f, 7.0f, false },
            { P::BLevel, 0.0f, 1.0f, false },     { P::BPos, 0.0f, 1.0f, false },       { P::BFine, -20.0f, 20.0f, false },
            { P::FmAmount, 0.0f, 1.0f, false },   { P::SubLevel, 0.0f, 1.0f, false },   { P::NoiseLevel, 0.0f, 0.6f, false },
            { P::FltCutoff, 40.0f, 18000.0f, true }, { P::FltRes, 0.0f, 0.9f, false },  { P::FltEnvAmt, -0.5f, 1.0f, false },
            { P::FltD, 0.01f, 3.0f, true },       { P::FltS, 0.0f, 1.0f, false },       { P::AmpA, 0.0005f, 2.0f, true },
            { P::AmpD, 0.01f, 6.0f, true },       { P::AmpS, 0.0f, 1.0f, false },       { P::PenvAmt, -24.0f, 36.0f, false },
            { P::PenvDecay, 0.005f, 1.0f, true }, { P::DrvAmt, 0.0f, 1.0f, false },     { P::OutTilt, -1.0f, 1.0f, false },
            { P::OutWidth, 0.0f, 2.0f, false },
        };
        return dims;
    }

    float toReal (const SearchDim& d, float x)
    {
        x = juce::jlimit (0.0f, 1.0f, x);
        return d.log ? d.lo * std::pow (d.hi / d.lo, x) : d.lo + (d.hi - d.lo) * x;
    }

    float toNorm (const SearchDim& d, float v)
    {
        v = juce::jlimit (std::min (d.lo, d.hi), std::max (d.lo, d.hi), v);
        return d.log ? std::log (v / d.lo) / std::log (d.hi / d.lo) : (v - d.lo) / (d.hi - d.lo);
    }

    Patch applyVector (const Patch& base, const std::vector<float>& x)
    {
        Patch p = base;
        const auto& dims = searchSpace();
        for (size_t i = 0; i < dims.size(); ++i)
            p[dims[i].param] = toReal (dims[i], x[i]);
        p[P::BOn] = p[P::BLevel] > 0.04f || p[P::FmAmount] > 0.02f ? 1.0f : 0.0f;
        p[P::DrvOn] = p[P::DrvAmt] > 0.04f ? 1.0f : 0.0f;
        p.clampAll();
        return p;
    }

    std::vector<float> fromPatch (const Patch& p)
    {
        const auto& dims = searchSpace();
        std::vector<float> x (dims.size());
        for (size_t i = 0; i < dims.size(); ++i)
            x[i] = toNorm (dims[i], p[dims[i].param]);
        return x;
    }

    // Matching renders exclude time-based / rhythmic FX: faster and deterministic.
    void stripFx (Patch& p)
    {
        for (auto id : { P::RevOn, P::DlyOn, P::GfxOn, P::PumpOn, P::SqOn, P::MfxOn, P::DimOn })
            p[id] = 0.0f;
        p[P::M8Amt] = 0.0f;
        p[P::OscPhase] = 0.0f;
        for (int m = 0; m < kNumMacros; ++m)
            p[P::MacroEnergy + m] = 0.5f;
    }

    // Separable CMA-ES (diagonal covariance, boosted learning rates).
    struct SepCma
    {
        int n, lambda, mu;
        std::vector<double> weights;
        double mueff, cs, ds, cc, c1, cmu, chiN, sigma;
        std::vector<double> mean, diagC, ps, pc;
        int generation = 0;
        std::mt19937 rng;

        SepCma (std::vector<float> start, double sigma0, int lambdaIn, uint32_t seed)
            : n ((int) start.size()), lambda (lambdaIn), mu (lambdaIn / 2), sigma (sigma0), rng (seed)
        {
            mean.assign (start.begin(), start.end());
            diagC.assign ((size_t) n, 1.0);
            ps.assign ((size_t) n, 0.0);
            pc.assign ((size_t) n, 0.0);
            for (int i = 0; i < mu; ++i) weights.push_back (std::log (mu + 0.5) - std::log (i + 1.0));
            double sum = 0.0, sumSq = 0.0;
            for (auto w : weights) sum += w;
            for (auto& w : weights) { w /= sum; sumSq += w * w; }
            mueff = 1.0 / sumSq;
            cs = (mueff + 2.0) / (n + mueff + 5.0);
            ds = 1.0 + 2.0 * std::max (0.0, std::sqrt ((mueff - 1.0) / (n + 1.0)) - 1.0) + cs;
            cc = (4.0 + mueff / n) / (n + 4.0 + 2.0 * mueff / n);
            const double boost = (n + 2.0) / 3.0;
            c1 = std::min (1.0, boost * 2.0 / ((n + 1.3) * (n + 1.3) + mueff));
            cmu = std::min (1.0 - c1, boost * 2.0 * (mueff - 2.0 + 1.0 / mueff) / ((n + 2.0) * (n + 2.0) + mueff));
            chiN = std::sqrt ((double) n) * (1.0 - 1.0 / (4.0 * n) + 1.0 / (21.0 * n * n));
        }

        std::vector<std::vector<float>> ask()
        {
            std::normal_distribution<double> N (0.0, 1.0);
            std::vector<std::vector<float>> xs ((size_t) lambda, std::vector<float> ((size_t) n));
            for (auto& x : xs)
                for (int i = 0; i < n; ++i)
                {
                    double v = mean[(size_t) i] + sigma * std::sqrt (diagC[(size_t) i]) * N (rng);
                    if (v < 0.0) v = -v * 0.5;                 // reflect into the box
                    if (v > 1.0) v = 1.0 - (v - 1.0) * 0.5;
                    x[(size_t) i] = (float) juce::jlimit (0.0, 1.0, v);
                }
            return xs;
        }

        void tell (const std::vector<std::vector<float>>& xs, const std::vector<float>& fitness)
        {
            std::vector<int> order ((size_t) lambda);
            for (int i = 0; i < lambda; ++i) order[(size_t) i] = i;
            std::sort (order.begin(), order.end(), [&] (int a, int b) { return fitness[(size_t) a] < fitness[(size_t) b]; });

            std::vector<double> oldMean = mean;
            for (int i = 0; i < n; ++i)
            {
                double m = 0.0;
                for (int k = 0; k < mu; ++k) m += weights[(size_t) k] * xs[(size_t) order[(size_t) k]][(size_t) i];
                mean[(size_t) i] = m;
            }
            double psNorm = 0.0;
            std::vector<double> yw ((size_t) n);
            for (int i = 0; i < n; ++i)
            {
                yw[(size_t) i] = (mean[(size_t) i] - oldMean[(size_t) i]) / sigma;
                ps[(size_t) i] = (1.0 - cs) * ps[(size_t) i] + std::sqrt (cs * (2.0 - cs) * mueff) * yw[(size_t) i] / std::sqrt (diagC[(size_t) i]);
                psNorm += ps[(size_t) i] * ps[(size_t) i];
            }
            psNorm = std::sqrt (psNorm);
            ++generation;
            const bool hsig = psNorm / std::sqrt (1.0 - std::pow (1.0 - cs, 2.0 * generation)) < (1.4 + 2.0 / (n + 1.0)) * chiN;
            for (int i = 0; i < n; ++i)
            {
                pc[(size_t) i] = (1.0 - cc) * pc[(size_t) i] + (hsig ? std::sqrt (cc * (2.0 - cc) * mueff) : 0.0) * yw[(size_t) i];
                double rankMu = 0.0;
                for (int k = 0; k < mu; ++k)
                {
                    const double y = (xs[(size_t) order[(size_t) k]][(size_t) i] - oldMean[(size_t) i]) / sigma;
                    rankMu += weights[(size_t) k] * y * y;
                }
                diagC[(size_t) i] = (1.0 - c1 - cmu) * diagC[(size_t) i]
                                  + c1 * (pc[(size_t) i] * pc[(size_t) i] + (hsig ? 0.0 : cc * (2.0 - cc) * diagC[(size_t) i]))
                                  + cmu * rankMu;
                diagC[(size_t) i] = juce::jlimit (1.0e-8, 4.0, diagC[(size_t) i]);
            }
            sigma = juce::jlimit (1.0e-4, 0.6, sigma * std::exp ((cs / ds) * (psNorm / chiN - 1.0)));
        }
    };

    int nearestNote (float midi) { return juce::jlimit (12, 108, (int) std::lround (midi)); }
}

//==============================================================================
float distanceToPercent (float d, bool timbreMode) noexcept
{
    return juce::jlimit (0.0f, 100.0f, 100.0f * std::exp (-d * (timbreMode ? 0.5f : 0.9f)));
}

namespace
{
    float distanceOf (const AudioFeatures& a, const AudioFeatures& b, bool timbreMode)
    {
        return timbreMode ? features::timbreDistance (a, b) : features::pitchedDistance (a, b);
    }

    // Distance between two renders of the same patch with different voice seeds.
    float noiseFloor (const AudioFeatures& target, const Patch& patch, RenderSpec spec, bool timbreMode)
    {
        spec.seed = 11;
        const auto a = features::analyse (offline::render (patch, spec), spec.sampleRate, target.duration + 0.05);
        spec.seed = 90001;
        const auto b = features::analyse (offline::render (patch, spec), spec.sampleRate, target.duration + 0.05);
        if (a.envelope.empty() || b.envelope.empty())
            return 0.0f;
        return 0.5f * (distanceOf (a, b, timbreMode) + distanceOf (b, a, timbreMode));
    }
}

float similarityPercent (const AudioFeatures& target, const Patch& patch, RenderSpec spec, bool timbreMode,
                         double renderRate, float* distanceOut)
{
    spec.sampleRate = renderRate;
    spec.seed = 11;
    const auto c = features::analyse (offline::render (patch, spec), renderRate, target.duration + 0.05);
    if (c.envelope.empty())
        return 0.0f;
    const float d = distanceOf (target, c, timbreMode);
    if (distanceOut != nullptr)
        *distanceOut = d;
    const float floor = noiseFloor (target, patch, spec, timbreMode);
    return distanceToPercent (std::max (0.0f, d - floor), timbreMode);
}

const char* similarityBand (float percent) noexcept
{
    return percent >= 80.0f ? "close" : (percent >= 55.0f ? "similar" : "loose");
}

Role guessRole (const AudioFeatures& f)
{
    const bool pitched = f.f0 > 0.0f && f.pitchConfidence > 0.55f && ! f.polyphonic;
    // The envelope's shape decides "dies away" (plucks, bells, drums) vs "holds" (leads, pads), not a
    // fixed decay length: a bell rings for over a second without sustaining (review m9).
    const bool decaying = f.sustain < 0.2f;
    const bool shortSound = decaying && f.decay < 1.0f;
    const bool oneShot = shortSound && f.duration < 1.2f && f.onsets.size() <= 2;
    // Sustain is read over the middle of the sound: in a short low hit that is still the body, which drive and
    // squash hold up in a hard techno kick. Only the pitch drop tells it from a short bass note (drive masks
    // most of it: 1.6 - 4.3 st measured), so a low, short single hit that drops is a kick.
    const bool lowHit = f.duration < 0.8f && f.onsets.size() <= 1 && f.sustain < 0.5f && f.centroidMean < 500.0f;
    if (lowHit && f.f0SlopeStart > 1.0f) return Role::Kick;

    if (oneShot)
    {
        // Low thump with a pitch drop (or too low / too short to hold a pitch): kick.
        if (f.centroidMean < 500.0f && (f.f0SlopeStart > 4.0f || ! pitched || f.f0 < 90.0f)) return Role::Kick;
        // Noise in a quick hit: a drum, even when its body has a pitch (snares, claps, hats).
        if (f.flatness > 0.25f || (f.flatness > 0.1f && f.decay < 0.35f))
        {
            if (f.centroidMean > 5000.0f) return Role::HiHat;
            return f.decay < 0.12f ? Role::Clap : Role::Snare;
        }
        if (! pitched && ! f.polyphonic) return Role::Perc;
    }
    if (f.polyphonic)
        return f.attack > 0.15f ? Role::Pad : (shortSound ? Role::Stab : Role::Keys);
    if (! pitched)
        return f.flatness > 0.3f ? Role::Atmos : Role::Pad;

    if (f.f0 < 130.0f)
    {
        float upper = 0.0f;
        for (int h = 1; h < kHarmonics; ++h) upper += f.harmonics[(size_t) h];
        if (upper < 1.2f && f.decay > 0.4f) return Role::Sub808;
        if (f.beating > 0.3f) return Role::Reese;
        return Role::Bass;
    }
    if (f.attack > 0.2f) return Role::Pad;
    if (decaying)
        return f.inharmonicity > 0.35f || (f.decay > 0.7f && f.f0 > 300.0f) ? Role::Bell : Role::Pluck;
    return Role::Lead;
}

Patch initialGuess (const AudioFeatures& f, Role role)
{
    Patch p = archetypes::forRole (role);
    stripFx (p);

    // Waveform from the harmonic profile.
    float upper = 0.0f;
    for (int h = 1; h < kHarmonics; ++h) upper += f.harmonics[(size_t) h];
    const float richness = upper / (kHarmonics - 1);
    const bool formantLike = f.harmonics[0] < 0.5f && *std::max_element (f.harmonics.begin() + 3, f.harmonics.end()) > 0.8f;

    if (f.inharmonicity > 0.35f && ! isDrumRole (role))
        oscA (p, archetypes::Metallic, 0.4f, 1);
    else if (formantLike)
        oscA (p, archetypes::Formant, 0.5f, 1);
    else if (! isDrumRole (role))
    {
        const float pos = f.oddEvenRatio > 4.0f ? archetypes::pos::square
                        : richness < 0.05f ? archetypes::pos::sine
                        : richness < 0.15f ? archetypes::pos::triangle
                        : archetypes::pos::saw;
        oscA (p, archetypes::Analog, pos, f.beating > 0.25f ? 5 : 1, f.beating > 0.25f ? 0.3f : 0.1f);
    }

    set (p, P::FltCutoff, juce::jlimit (60.0f, 18000.0f, (f.polyphonic ? f.centroidMean * 3.0f : f.rolloff * 1.3f)));
    set (p, P::FltRes, 0.15f);
    set (p, P::NoiseLevel, f.flatness > 0.2f ? juce::jlimit (0.0f, 0.6f, f.flatness * 0.6f) : 0.0f);
    amp (p, f.attack, f.decay, f.sustain, f.release);

    // Brightness falling over time -> filter envelope.
    if (f.centroid.size() > 8)
    {
        const float early = f.centroid[2], late = f.centroid[f.centroid.size() * 2 / 3];
        if (early > late * 1.5f)
        {
            set (p, P::FltEnvAmt, 0.35f);
            set (p, P::FltD, f.decay * 0.6f);
            set (p, P::FltS, 0.1f);
            set (p, P::FltCutoff, p[P::FltCutoff] * 0.5f);
        }
    }

    if (std::abs (f.f0SlopeStart) > 1.0f)
    {
        set (p, P::PenvAmt, f.f0SlopeStart);
        set (p, P::PenvDecay, 0.06f);
    }
    set (p, P::OutWidth, 0.6f + f.width * 1.4f);
    set (p, P::ASpread, f.width);

    // Fine tune so the rendered note lands on the detected pitch.
    if (f.f0 > 0.0f)
        set (p, P::AFine, (f.midiNote - (float) nearestNote (f.midiNote)) * 100.0f);
    p.clampAll();
    return p;
}

RenderSpec renderSpecFor (const AudioFeatures& f, bool timbreMode)
{
    RenderSpec spec;
    spec.sampleRate = features::kAnalysisRate;
    spec.seconds = std::max (0.2, (double) f.duration + 0.02);
    spec.fx = true;

    if (! timbreMode)
    {
        const int note = f.f0 > 0.0f ? nearestNote (f.midiNote) : 48;
        spec.notes.push_back ({ 0.0, std::max (0.05, (double) f.duration * 0.92), note, 0.9f });
        return spec;
    }

    // Phrase / chord: the notes detected in every segment, in their own register.
    if (! f.segments.empty())
    {
        for (const auto& seg : f.segments)
            for (int i = 0; i < seg.count; ++i)
                spec.notes.push_back ({ seg.start, std::max (0.05, (double) (seg.end - seg.start) * 0.9), seg.notes[(size_t) i], 0.85f });
        return spec;
    }

    // No segment notes found: the strongest pitch classes around middle C at every onset.
    std::array<int, 12> order {};
    for (int i = 0; i < 12; ++i) order[(size_t) i] = i;
    std::sort (order.begin(), order.end(), [&] (int a, int b) { return f.chroma[(size_t) a] > f.chroma[(size_t) b]; });
    std::vector<int> notes;
    for (int i = 0; i < 3; ++i)
        if (f.chroma[(size_t) order[(size_t) i]] > 0.35f)
            notes.push_back (60 + order[(size_t) i] - (order[(size_t) i] > 6 ? 12 : 0));
    if (notes.empty()) notes.push_back (60);

    const auto& onsets = f.onsets.empty() ? std::vector<float> { 0.0f } : f.onsets;
    for (size_t i = 0; i < onsets.size() && i < 16; ++i)
    {
        const double start = onsets[i];
        const double end = i + 1 < onsets.size() ? onsets[i + 1] : f.duration;
        for (int nn : notes)
            spec.notes.push_back ({ start, std::max (0.05, (end - start) * 0.9), nn, 0.85f });
    }
    return spec;
}

RenderSpec fitOctaves (const juce::AudioBuffer<float>& audio, double sampleRate, const AudioFeatures& target,
                       RenderSpec spec, const Patch& guess, bool timbreMode)
{
    auto slice = [&] (double from, double to)
    {
        const int a = juce::jlimit (0, audio.getNumSamples(), (int) ((target.trimStart + from) * sampleRate));
        const int b = juce::jlimit (a, audio.getNumSamples(), (int) ((target.trimStart + to) * sampleRate));
        juce::AudioBuffer<float> out (audio.getNumChannels(), std::max (1, b - a));
        for (int ch = 0; ch < audio.getNumChannels(); ++ch)
            out.copyFrom (ch, 0, audio, ch, a, std::max (1, b - a));
        return out;
    };
    auto closeness = [&] (const AudioFeatures& part, int note, double length)
    {
        RenderSpec one;
        one.sampleRate = spec.sampleRate;
        one.seconds = length + 0.02;
        one.notes.push_back ({ 0.0, std::max (0.05, length * 0.9), note, 0.85f });
        const auto c = features::analyse (offline::render (guess, one), one.sampleRate, length + 0.05);
        return c.envelope.empty() ? 1.0e9f : (timbreMode ? features::timbreDistance (part, c) : features::pitchedDistance (part, c));
    };

    // Only in the sub range (below B1, ~60 Hz) is the played note possibly an octave above what was
    // detected: a sub-oscillator's period dominates there. Higher up the detected octave stands.
    constexpr int kSubRange = 35;
    if (! timbreMode && spec.notes.size() == 1)
    {
        auto& n = spec.notes[0];
        if (n.note < kSubRange && closeness (target, n.note + 12, target.duration) < closeness (target, n.note, target.duration))
            n.note += 12;
        return spec;
    }

    // Phrases: decide per segment, on that segment's audio.
    for (const auto& seg : target.segments)
    {
        if (seg.count != 1 || seg.end - seg.start < 0.08f || seg.notes[0] >= kSubRange)
            continue;
        const auto part = features::analyse (slice (seg.start, seg.end), sampleRate, seg.end - seg.start);
        if (part.envelope.empty())
            continue;
        const int note = seg.notes[0];
        const float here = closeness (part, note, seg.end - seg.start);
        const float up = note + 12 <= 108 ? closeness (part, note + 12, seg.end - seg.start) : 1.0e9f;
        if (up < here)
            for (auto& n : spec.notes)
                if (std::abs (n.start - seg.start) < 1.0e-4 && n.note == note)
                    n.note += 12;
    }
    return spec;
}

float score (const AudioFeatures& target, const Patch& candidate, const RenderSpec& spec, bool timbreMode)
{
    const auto audio = offline::render (candidate, spec);
    const auto c = features::analyse (audio, spec.sampleRate, target.duration + 0.05);
    if (c.envelope.empty())
        return 50.0f;   // silent candidate
    return timbreMode ? features::timbreDistance (target, c) : features::pitchedDistance (target, c);
}

juce::String describe (const AudioFeatures& f, Role role)
{
    juce::StringArray parts;
    if (f.f0 > 0.0f && f.pitchConfidence > 0.55f && ! f.polyphonic)
    {
        const int note = nearestNote (f.midiNote);
        parts.add (juce::MidiMessage::getMidiNoteName (note, true, true, 3) + " (" + juce::String (juce::roundToInt (f.f0)) + " Hz)");
    }
    else
        parts.add (f.polyphonic ? "chord / phrase" : "unpitched");
    parts.add (juce::String (roleInfo()[(size_t) role].display).toLowerCase() + "-like");
    parts.add (f.centroidMean > 3000.0f ? "bright" : (f.centroidMean < 700.0f ? "dark" : "mid"));
    if (f.flatness > 0.3f) parts.add ("noisy");
    if (f.width > 0.3f) parts.add ("wide");
    if (f.beating > 0.3f) parts.add ("detuned");
    return parts.joinIntoString (juce::String::fromUTF8 (" \xc2\xb7 "));
}

//==============================================================================
MatchResult match (const juce::AudioBuffer<float>& audio, double sampleRate, const MatchOptions& options,
                   std::function<void (const MatchProgress&)> progress, const std::atomic<bool>* cancel)
{
    MatchResult result;
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    auto elapsed = [&] { return (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0; };
    auto cancelled = [&] { return cancel != nullptr && cancel->load(); };

    result.target = features::analyse (audio, sampleRate, 2.0, true);
    const auto& target = result.target;
    if (target.envelope.empty())
        return result;

    const bool timbre = options.forceTimbreMode || target.polyphonic || target.f0 <= 0.0f || target.pitchConfidence < 0.55f;
    result.timbreMode = timbre;
    result.role = options.roleHint >= 0 ? (Role) options.roleHint : guessRole (target);
    result.description = describe (target, result.role);

    auto spec = renderSpecFor (target, timbre);
    spec = fitOctaves (audio, sampleRate, target, spec, initialGuess (target, result.role), timbre);
    if (! timbre && spec.notes.size() == 1 && target.f0 > 0.0f)
    {
        // Show the octave the synth plays it at (e.g. a bass with a sub-oscillator).
        const float shift = (float) (spec.notes[0].note - nearestNote (target.midiNote));
        result.target.midiNote += shift;
        result.target.f0 *= std::pow (2.0f, shift / 12.0f);
        result.description = describe (result.target, result.role);
    }

    // Multi-start: the heuristic guess plus two alternative oscillator / filter families.
    std::vector<Patch> starts;
    starts.push_back (initialGuess (target, result.role));
    {
        Patch alt = starts.front();
        alt[P::ATable] = (float) (alt.choice (P::ATable) == archetypes::Analog ? archetypes::Digital : archetypes::Analog);
        alt[P::FltType] = (float) FilterType::Ladder;
        starts.push_back (alt);
        Patch alt2 = starts.front();
        alt2[P::ATable] = (float) (target.inharmonicity > 0.2f ? archetypes::Metallic : (target.harmonics[0] < 0.6f ? archetypes::Formant : archetypes::Keys));
        alt2[P::BTable] = (float) archetypes::Metallic;
        alt2[P::FltType] = (float) FilterType::LP12;
        starts.push_back (alt2);
    }

    // C2: the sound -> patch network's guess (given, or from the AI pack's model) is searched as one more start.
    std::optional<Patch> seeded = options.seedPatch;
    if (! seeded.has_value() && options.useNetwork)
        if (const auto model = soundtopatch::model(); model.isDirectory())
            seeded = soundtopatch::guess (audio, sampleRate, model);
    if (seeded.has_value())
    {
        Patch s = *seeded;
        stripFx (s);
        starts.push_back (s);
    }

    const int threads = options.threads > 0 ? options.threads
                                            : std::max (1, juce::SystemStats::getNumCpus() - 2);
    juce::ThreadPool pool (juce::ThreadPoolOptions{}.withThreadName ("Prismatic Forge Match").withNumberOfThreads (threads)
                                                    .withDesiredThreadPriority (juce::Thread::Priority::low));

    constexpr int lambda = 16;
    std::vector<SepCma> runs;
    for (size_t i = 0; i < starts.size(); ++i)
        runs.emplace_back (fromPatch (starts[i]), 0.18, lambda, options.seed * 31u + (uint32_t) i);

    std::vector<float> bestPerRun (runs.size(), 1.0e9f);
    std::vector<Patch> bestPatchPerRun = starts;
    std::vector<bool> alive (runs.size(), true);

    // Score the starting points themselves.
    for (size_t i = 0; i < starts.size(); ++i)
    {
        bestPerRun[i] = score (target, starts[i], spec, timbre);
        ++result.evaluations;
    }
    // Progress shows distance above the search's own render-to-render noise (see similarityPercent).
    const float searchFloor = noiseFloor (target, starts.front(), spec, timbre);

    int generation = 0;
    while (! cancelled() && elapsed() < options.timeBudgetSeconds && result.evaluations < options.maxEvaluations)
    {
        for (size_t r = 0; r < runs.size(); ++r)
        {
            if (! alive[r]) continue;
            auto xs = runs[r].ask();
            std::vector<float> fitness (xs.size(), 1.0e9f);
            std::vector<Patch> patches;
            for (auto& x : xs) patches.push_back (applyVector (starts[r], x));

            std::atomic<int> remaining ((int) xs.size());
            juce::WaitableEvent done;
            for (size_t i = 0; i < xs.size(); ++i)
                pool.addJob ([&, i]
                {
                    fitness[i] = score (target, patches[i], spec, timbre);
                    if (--remaining == 0) done.signal();
                });
            done.wait (-1);
            result.evaluations += (int) xs.size();

            runs[r].tell (xs, fitness);
            const auto bestIt = std::min_element (fitness.begin(), fitness.end());
            if (*bestIt < bestPerRun[r])
            {
                bestPerRun[r] = *bestIt;
                bestPatchPerRun[r] = patches[(size_t) (bestIt - fitness.begin())];
            }
        }
        ++generation;

        // After 40 % of the budget keep only the most promising start.
        if (elapsed() > options.timeBudgetSeconds * 0.4 && std::count (alive.begin(), alive.end(), true) > 1)
        {
            const auto best = std::min_element (bestPerRun.begin(), bestPerRun.end()) - bestPerRun.begin();
            for (size_t r = 0; r < alive.size(); ++r) alive[r] = (long) r == best;
        }

        if (progress)
        {
            MatchProgress mp;
            mp.generation = generation;
            mp.evaluations = result.evaluations;
            mp.matchPercent = distanceToPercent (std::max (0.0f, *std::min_element (bestPerRun.begin(), bestPerRun.end()) - searchFloor), timbre);
            mp.elapsedSeconds = (float) elapsed();
            progress (mp);
        }
    }

    const auto best = (size_t) (std::min_element (bestPerRun.begin(), bestPerRun.end()) - bestPerRun.begin());
    result.distance = bestPerRun[best];
    result.patch = bestPatchPerRun[best];
    result.cancelled = cancelled();

    // Stage 1b: note length (a single note was assumed held for 92 % of the sound).
    if (! cancelled() && ! timbre && spec.notes.size() == 1)
    {
        std::vector<RenderSpec> specs;
        for (double frac : { 0.35, 0.55, 0.75, 1.0 })
        {
            auto sp = spec;
            sp.notes[0].length = std::max (0.05, (double) target.duration * frac);
            specs.push_back (sp);
        }
        std::vector<float> fitness (specs.size(), 1.0e9f);
        std::atomic<int> remaining ((int) specs.size());
        juce::WaitableEvent done;
        for (size_t i = 0; i < specs.size(); ++i)
            pool.addJob ([&, i]
            {
                fitness[i] = score (target, result.patch, specs[i], timbre);
                if (--remaining == 0) done.signal();
            });
        done.wait (-1);
        result.evaluations += (int) specs.size();
        const auto it = std::min_element (fitness.begin(), fitness.end());
        if (*it < result.distance)
        {
            result.distance = *it;
            spec = specs[(size_t) (it - fitness.begin())];
        }
    }

    // Stage 2: space and modulation. Recordings and library previews are rarely dry, so try a
    // small grid of reverb / chorus settings on the best dry patch and keep what gets closer.
    if (! cancelled())
    {
        struct FxTry { float revMix, revSize, revDecay; int mod; };
        std::vector<Patch> tries;
        for (const auto& t : { FxTry { 0.0f, 0.0f, 0.0f, 1 }, FxTry { 0.0f, 0.0f, 0.0f, 2 },
                               FxTry { 0.14f, 0.45f, 1.2f, 0 }, FxTry { 0.14f, 0.45f, 1.2f, 1 },
                               FxTry { 0.28f, 0.7f, 2.8f, 0 }, FxTry { 0.28f, 0.7f, 2.8f, 1 }, FxTry { 0.28f, 0.7f, 2.8f, 2 },
                               FxTry { 0.42f, 0.9f, 6.0f, 0 }, FxTry { 0.42f, 0.9f, 6.0f, 1 } })
        {
            Patch p = result.patch;
            if (t.revMix > 0.0f) reverb (p, t.revMix, t.revSize, t.revDecay);
            if (t.mod == 1) modFx (p, ModFxMode::Chorus, 0.35f, 0.5f, 0.6f);
            if (t.mod == 2) modFx (p, ModFxMode::Ensemble, 0.45f, 0.6f, 0.4f);
            tries.push_back (p);
        }
        std::vector<float> fitness (tries.size(), 1.0e9f);
        std::atomic<int> remaining ((int) tries.size());
        juce::WaitableEvent done;
        for (size_t i = 0; i < tries.size(); ++i)
            pool.addJob ([&, i]
            {
                fitness[i] = score (target, tries[i], spec, timbre);
                if (--remaining == 0) done.signal();
            });
        done.wait (-1);
        result.evaluations += (int) tries.size();
        const auto it = std::min_element (fitness.begin(), fitness.end());
        if (*it < result.distance)
        {
            result.distance = *it;
            result.patch = tries[(size_t) (it - fitness.begin())];
        }
    }

    // The similarity the user sees: calibrated, at the sample's own rate.
    result.matchPercent = cancelled() ? distanceToPercent (result.distance, timbre)
                                      : similarityPercent (target, result.patch, spec, timbre, sampleRate);
    offline::matchLoudness (result.patch, result.role);
    return result;
}

int searchDimensions() { return (int) searchSpace().size(); }
std::vector<float> toSearchVector (const Patch& p) { return fromPatch (p); }
Patch fromSearchVector (const Patch& base, const std::vector<float>& x) { return applyVector (base, x); }
void stripTimeFx (Patch& p) { stripFx (p); }

} // namespace vf::matcher
