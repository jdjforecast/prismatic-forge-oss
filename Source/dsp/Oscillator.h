#pragma once

#include "Wavetables.h"
#include <array>
#include <cmath>
#include <cstdint>
#include <juce_core/juce_core.h>

namespace vf
{

// Tiny deterministic RNG usable on the audio thread.
struct FastRandom
{
    uint32_t state = 0x12345678u;
    explicit FastRandom (uint32_t seed = 0x12345678u) : state (seed ? seed : 0x9e3779b9u) {}
    uint32_t next() noexcept { state ^= state << 13; state ^= state >> 17; state ^= state << 5; return state; }
    float uniform() noexcept { return (float) (next() >> 8) * (1.0f / 16777216.0f); }       // [0,1)
    float bipolar() noexcept { return uniform() * 2.0f - 1.0f; }                             // [-1,1)
};

// Unison wavetable oscillator. Renders stereo into caller buffers (adds), supports hard-sync
// reset events and phase-modulation input.
class Oscillator
{
public:
    static constexpr int kMaxUnison = 7;                 // the Unison knob's range
    static constexpr int kMaxVoices = 14;                // Unison Stack x2 (A2, engine 5): up to 2 x 7

    // The rate it runs at: the host's, or 2x / 4x of it when its voice oversamples FM and sync (SQ-02).
    void prepare (double sr) noexcept { sampleRate = sr; }

    // Where a note starts its unison voices (SQ-03). Zero: all at 0 (Global + Osc Phase Reset, the behaviour before
    // SQ-03: seven voices summed in phase start 8 dB above their steady level). Spread: fixed offsets per voice (voice
    // 0 at 0, so a single voice still starts at 0), found by search so that any 2..7 of them start within 0.5 dB of
    // their steady level for a saw, a square and a sine (golden-ratio spacing, the spec's example, starts 2..6 dB low:
    // near-even phases cancel the fundamental). Random: drawn from the voice's seeded generator. Free: run on.
    enum class PhaseMode { Zero, Spread, Random, Free };
    // Voices 8-14 (Unison Stack x2) continue with golden-ratio steps from the seventh.
    static constexpr double kSpreadPhases[kMaxVoices] { 0.0, 0.2426, 0.8857, 0.2981, 0.8602, 0.7901, 0.7231,
                                                        0.3411, 0.9591, 0.5772, 0.1952, 0.8133, 0.4313, 0.0494 };
    // Detune law (SQ-03): Super (dense centre, wide outer voices, with a small fixed asymmetry: the law before
    // SQ-03), Linear (even steps), Exponential (a tight centre, the outer voices far out).
    enum class DetuneCurve { Super, Linear, Exponential };

    void reset (PhaseMode mode, FastRandom& rng) noexcept
    {
        if (mode != PhaseMode::Free)
        {
            // The first 7 draw from the voice's generator exactly as before A2 (older engines keep every random value
            // after them); stacked voices 8-14 follow from them without drawing.
            for (size_t u = 0; u < (size_t) kMaxUnison; ++u)
                phases[u] = mode == PhaseMode::Random ? (double) rng.uniform()
                          : mode == PhaseMode::Spread ? kSpreadPhases[u] : 0.0;
            for (size_t u = (size_t) kMaxUnison; u < phases.size(); ++u)
            {
                const double golden = phases[u - (size_t) kMaxUnison] + 0.6180339887;
                phases[u] = mode == PhaseMode::Random ? golden - std::floor (golden)
                          : mode == PhaseMode::Spread ? kSpreadPhases[u] : 0.0;
            }
            masterPhase = 0.0;
        }
        fresh = true;
    }

    // Configure for the next sub-block.
    // legacyTables: engines 1 and 2 read the tables as they were before SQ-02 (saved sets keep their sound).
    // unisonVoices: 1..kMaxUnison, or up to kMaxVoices with Unison Stack x2. offsetCents (optional, A2): a pitch offset
    // per voice (drift and voice variance); null = none, the same arithmetic as before.
    void setup (int tableIndex, float position, double baseFreq, int unisonVoices, float detune, float spread,
                DetuneCurve curve = DetuneCurve::Super, bool legacyTables = false, const float* offsetCents = nullptr) noexcept
    {
        table = tableIndex;
        pos = position;
        numVoices = unisonVoices < 1 ? 1 : (unisonVoices > kMaxVoices ? kMaxVoices : unisonVoices);

        // Up to ~±100 cents at full detune (trance / big-room supersaws), gentle at low settings.
        const double maxCents = 80.0 * (double) detune * (double) detune + 20.0 * (double) detune;
        double highest = baseFreq;

        for (int u = 0; u < numVoices; ++u)
        {
            const double t = numVoices > 1 ? (2.0 * u / (numVoices - 1) - 1.0) : 0.0;  // -1..1
            double cents = maxCents * detuneShape (curve, u, numVoices);
            if (offsetCents != nullptr)
                cents += (double) offsetCents[u];
            const double f = baseFreq * std::exp2 (cents / 1200.0);
            prevIncrements[(size_t) u] = fresh ? f / sampleRate : increments[(size_t) u];
            increments[(size_t) u] = f / sampleRate;
            highest = std::max (highest, f);

            const float pan = (float) t * spread;              // -1..1
            const float angle = (pan + 1.0f) * 0.25f * 3.14159265f;
            gainL[(size_t) u] = std::cos (angle);
            gainR[(size_t) u] = std::sin (angle);
        }

        legacy = legacyTables;
        if (legacy)
            legacyReader = Wavetables::get().legacyReader (table, pos, Wavetables::legacyMipFor (highest * brightnessHeadroom, sampleRate));
        else
        {
            Wavetables::mipBlend (highest * brightnessHeadroom, sampleRate, mip, mipFade);
            tableReader = Wavetables::get().reader (table, pos, mip, mipFade);
        }
        voiceGain = 1.0f / std::sqrt ((float) numVoices);
        masterIncrement = baseFreq / sampleRate;
        fresh = false;
    }

    // Voice u's detune, -1..1 of the maximum (u = 0 the lowest). Super keeps a small fixed asymmetry per voice
    // (JP-8000 style: no periodic, "phasey" beating); Linear and Exponential are symmetric around the note.
    static double detuneShape (DetuneCurve curve, int u, int numVoices) noexcept
    {
        static constexpr double asym[kMaxVoices] { 0.0, 0.031, -0.022, 0.017, -0.035, 0.012, -0.009,
                                                   0.024, -0.016, 0.028, -0.011, 0.019, -0.027, 0.008 };
        if (numVoices <= 1)
            return 0.0;
        const double t = 2.0 * u / (numVoices - 1) - 1.0;
        switch (curve)
        {
            case DetuneCurve::Linear:      return t;
            case DetuneCurve::Exponential: return (t < 0.0 ? -1.0 : 1.0) * (std::exp (2.0 * std::abs (t)) - 1.0) / (std::exp (2.0) - 1.0);
            case DetuneCurve::Super:       break;
        }
        return t * (0.6 + 0.4 * std::abs (t)) + asym[u];
    }

    // Harmonic headroom for phase modulation / sync: selects a darker mip so FM sidebands and sync
    // edges alias less (1 = plain oscillator).
    void setBrightnessHeadroom (double factor) noexcept { brightnessHeadroom = factor < 1.0 ? 1.0 : factor; }

    // Tracks only the un-detuned master phase to produce sync events. syncOut[i] > 0 marks a wrap
    // at sample i and holds the fraction of that sample elapsed after the wrap (0..1], so the slave
    // restarts at the exact sub-sample position instead of on the sample grid.
    void advanceMaster (float* syncOut, int n) noexcept
    {
        for (int i = 0; i < n; ++i)
        {
            masterPhase += masterIncrement;
            syncOut[i] = 0.0f;
            if (masterPhase >= 1.0)
            {
                masterPhase -= std::floor (masterPhase);
                syncOut[i] = (float) juce::jlimit (1.0e-6, 1.0, masterPhase / masterIncrement);
            }
        }
    }

    // Adds stereo output * gain. pm (optional): phase offset in cycles per sample. sync (optional): reset flags.
    // mono (optional): receives the mono sum (pre-gain) for use as a PM source.
    void render (float* left, float* right, int n, float gainStart, float gainEnd,
                 const float* pm, const float* sync, float* mono) noexcept
    {
        // The table read's mode is fixed for the chunk: one loop per mode, no branch per sample and unison voice (SQ-12).
        using M = Wavetables::Reader::Mode;
        const auto& rd = tableReader;
        if (legacy)
            renderWith (left, right, n, gainStart, gainEnd, pm, sync, mono, [this] (double ph) { return legacyReader.read (ph); });
        else switch (rd.mode())
        {
            case M::Plain:  renderWith (left, right, n, gainStart, gainEnd, pm, sync, mono, [&rd] (double ph) { return rd.readAs<M::Plain> (ph); }); break;
            case M::Frames: renderWith (left, right, n, gainStart, gainEnd, pm, sync, mono, [&rd] (double ph) { return rd.readAs<M::Frames> (ph); }); break;
            case M::Levels: renderWith (left, right, n, gainStart, gainEnd, pm, sync, mono, [&rd] (double ph) { return rd.readAs<M::Levels> (ph); }); break;
            case M::Both:   renderWith (left, right, n, gainStart, gainEnd, pm, sync, mono, [&rd] (double ph) { return rd.readAs<M::Both> (ph); }); break;
            case M::Split:  renderWith (left, right, n, gainStart, gainEnd, pm, sync, mono, [&rd] (double ph) { return rd.readAs<M::Split> (ph); }); break;
        }
    }

private:
    template <typename Read>
    inline void renderWith (float* left, float* right, int n, float gainStart, float gainEnd,
                            const float* pm, const float* sync, float* mono, Read&& readTable) noexcept
    {
        const float gStep = (gainEnd - gainStart) / (float) (n > 0 ? n : 1);
        const double invN = 1.0 / (double) (n > 0 ? n : 1);

        for (int i = 0; i < n; ++i)
        {
            if (sync != nullptr && sync[i] > 0.0f)
                for (int u = 0; u < numVoices; ++u)
                    phases[(size_t) u] = (double) sync[i] * increments[(size_t) u];   // sub-sample restart

            float l = 0.0f, r = 0.0f, m = 0.0f;
            const double frac = (double) (i + 1) * invN;
            for (int u = 0; u < numVoices; ++u)
            {
                // Without phase modulation the phase is already in [0, 1): no wrap needed (SQ-12; the same value).
                double ph = phases[(size_t) u];
                if (pm != nullptr)
                {
                    ph += (double) pm[i];
                    ph -= std::floor (ph);
                }
                const float s = readTable (ph);
                l += s * gainL[(size_t) u];
                r += s * gainR[(size_t) u];
                m += s;

                // Pitch glides per sample from the previous chunk's increment (smooth pitch envelopes).
                const double inc = prevIncrements[(size_t) u] + (increments[(size_t) u] - prevIncrements[(size_t) u]) * frac;
                double& p = phases[(size_t) u];
                p += inc;
                if (p >= 1.0)
                    p -= std::floor (p);
            }

            const float g = (gainStart + gStep * (float) i) * voiceGain;
            left[i] += l * g;
            right[i] += r * g;
            if (mono != nullptr)
                mono[i] = m * voiceGain;
        }
    }

    double sampleRate = 44100.0;
    int table = 0;
    float pos = 0.0f;
    int mip = 0;
    float mipFade = 0.0f;                                // towards mip + 1 (SQ-02 mip crossfade)
    Wavetables::Reader tableReader;                      // this sub-block's frames and levels
    Wavetables::LegacyReader legacyReader;               // engines 1 and 2
    bool legacy = false;
    int numVoices = 1;
    float voiceGain = 1.0f;
    double masterPhase = 0.0, masterIncrement = 0.0;
    double brightnessHeadroom = 1.0;
    std::array<double, kMaxVoices> phases {};
    std::array<double, kMaxVoices> increments {};
    std::array<double, kMaxVoices> prevIncrements {};
    bool fresh = true;
    std::array<float, kMaxVoices> gainL {}, gainR {};
};

} // namespace vf
