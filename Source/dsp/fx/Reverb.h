#pragma once

#include "FxUtil.h"
#include "../Filter.h"
#include "../../params/Patch.h"
#include <array>

namespace vf
{

// 8-line feedback delay network with input diffusion, per-line damping, RT60-derived gains,
// light delay modulation and pre-delay. Types reshape the same network (Hall = the original,
// Plate = denser and brighter, Room = small and short, Shimmer = an octave-up copy fed back in);
// Spring is its own dispersive loop (the "drip" of a spring tank).
class Reverb
{
public:
    void prepare (double sr, int)
    {
        sampleRate = sr;
        const float scale = (float) (sr / 44100.0);
        predelay.prepare ((int) (0.25 * sr));
        static constexpr int apLens[kDiffusers] { 142, 107, 379, 277 };
        for (int i = 0; i < kDiffusers; ++i)
        {
            diffusers[(size_t) i].prepare ((int) ((float) apLens[i] * scale) + 8);
            diffLen[(size_t) i] = (float) apLens[i] * scale;
        }
        for (auto& l : lines)
            l.prepare ((int) (0.2 * sr));   // max line length incl. size scaling + modulation
        for (auto& l : springLines)
            l.prepare ((int) (0.12 * sr));
        shimmerLine.prepare ((int) (0.2 * sr));
        ramp.prepare (sr);
        wetHp.prepare (sr);
        reset();
    }

    void reset()
    {
        wetHp.reset();
        predelay.clear();
        for (auto& d : diffusers) d.clear();
        for (auto& l : lines) l.clear();
        for (auto& d : damp) d.reset();
        lastOut.fill (0.0f);
        modPhase = 0.0;
        for (auto& l : springLines) l.clear();
        for (auto& c : springAp) for (auto& a : c) a = {};
        for (auto& f : springLp) f.reset();
        for (auto& f : springHp) f.reset();
        shimmerLine.clear();
        shimmerLp.reset();
        shimmerHp.reset();
        shimmerPhase = 0.0f;
        primedScale = -1.0f;
        lengthsValid = false;                // a cleared tank starts at its lengths (no glide)
    }

    void settle (const Patch& p) noexcept { ramp.settle (p.on (P::RevOn)); }

    void process (float* left, float* right, int n, const Patch& p) noexcept
    {
        float g0, g1;
        const bool on = p.on (P::RevOn);
        if (ramp.justEnabled (on)) reset();
        if (! ramp.update (on, n, g0, g1))
            return;

        cleanLowEnd = engineVersion (p) >= 2;
        const auto type = (ReverbType) p.choice (P::RevType);
        if (type != lastType)
        {
            reset();                          // a different tank starts clean (no clicks from stale lines)
            lastType = type;
        }
        const float pre = std::fmax (1.0f, p[P::RevPredelay] * 0.001f * (float) sampleRate);
        const float mix = p[P::RevMix];
        const float dryGain = std::fmin (1.0f, 2.0f * (1.0f - mix));
        const float wetGain = std::fmin (1.0f, 2.0f * mix);

        if (type == ReverbType::Spring)
        {
            processSpring (left, right, n, p, g0, g1, pre, dryGain, wetGain);
            return;
        }
        if (engineVersion (p) >= 4)
        {
            processNetwork (left, right, n, p, g0, g1, pre, dryGain, wetGain, type);
            return;
        }

        // Per-type shape of the network: line length scale, diffusion, brightness, decay.
        float lenScale = 1.0f, diffusion = 0.62f, dampMul = 1.0f, rtScale = 1.0f, rtCap = 100.0f, modMul = 1.0f;
        switch (type)
        {
            case ReverbType::Plate:   lenScale = 0.55f; diffusion = 0.72f; dampMul = 1.8f; modMul = 1.5f; break;
            case ReverbType::Room:    lenScale = 0.32f; diffusion = 0.5f;  dampMul = 0.7f; rtScale = 0.6f; rtCap = 2.5f; break;
            case ReverbType::Shimmer: lenScale = 1.15f; modMul = 1.3f; break;
            case ReverbType::Hall:
            case ReverbType::Spring:  break;
        }
        const bool shimmer = type == ReverbType::Shimmer;

        static constexpr float baseMs[kLines] { 31.7f, 37.3f, 41.9f, 45.1f, 53.3f, 59.9f, 67.1f, 73.7f };
        const float sizeScale = (0.35f + 1.3f * p[P::RevSize]) * lenScale;
        const float rt60 = std::fmin (rtCap, std::fmax (0.1f, p[P::RevDecay] * rtScale));
        const float dampHz = std::fmin (20000.0f, 20000.0f * std::exp2 (-p[P::RevDamp] * 5.5f) * dampMul);
        shimmerLp.setCutoff (std::fmin (9000.0f, dampHz), sampleRate);
        shimmerHp.setCutoff (250.0f, sampleRate);                // low-cut the shifted path

        std::array<float, kLines> len {}, gain {};
        for (int i = 0; i < kLines; ++i)
        {
            len[(size_t) i] = baseMs[i] * 0.001f * (float) sampleRate * sizeScale;
            gain[(size_t) i] = std::pow (10.0f, -3.0f * len[(size_t) i] / ((float) sampleRate * rt60));
            damp[(size_t) i].setCutoff (dampHz, sampleRate);
        }

        const double modInc = 0.6 / sampleRate;
        const float modDepth = 0.0004f * (float) sampleRate * modMul;
        const float shimmerWindow = 0.08f * (float) sampleRate;
        const float shimmerStep = 1.0f / shimmerWindow;         // +12 semitones: the read head gains 1 sample per sample
        const float gStep = (g1 - g0) / (float) n;

        for (int s = 0; s < n; ++s)
        {
            const float g = g0 + gStep * (float) s;
            const float in = 0.5f * (left[s] + right[s]) * g;

            predelay.push (in);
            float x = predelay.read (pre);

            for (int d = 0; d < kDiffusers; ++d)
            {
                auto& ap = diffusers[(size_t) d];
                const float delayed = ap.read (diffLen[(size_t) d]);
                const float v = x + diffusion * delayed;
                ap.push (v);
                x = delayed - diffusion * v;
            }

            // Read lines (two are modulated to break up metallic ringing).
            std::array<float, kLines> o {};
            const float m1 = std::sin (6.2831853f * (float) modPhase) * modDepth;
            const float m2 = std::sin (6.2831853f * (float) (modPhase + 0.37)) * modDepth;
            for (int i = 0; i < kLines; ++i)
            {
                float d = len[(size_t) i];
                if (i == 1) d += m1;
                if (i == 5) d += m2;
                o[(size_t) i] = damp[(size_t) i].lp (lines[(size_t) i].read (d)) * gain[(size_t) i];
            }

            if (shimmer)
            {
                // Octave-up shifter inside the loop: a fraction of the (already decayed) feedback is
                // replaced by its pitch-shifted copy - never added on top - so the loop gain stays at
                // or below the line gains and the tail always dies away (review C1).
                float m = 0.0f;
                for (int i = 0; i < kLines; ++i)
                    m += (i & 1) ? -o[(size_t) i] : o[(size_t) i];
                shimmerLine.push (m * 0.125f);
                shimmerPhase += shimmerStep;
                if (shimmerPhase >= 1.0f) shimmerPhase -= 1.0f;
                const float ph2 = shimmerPhase < 0.5f ? shimmerPhase + 0.5f : shimmerPhase - 0.5f;
                const float a = std::sin (3.14159265f * shimmerPhase), b = std::sin (3.14159265f * ph2);
                const float up = shimmerLine.read (1.0f + shimmerWindow * (1.0f - shimmerPhase)) * a * a
                               + shimmerLine.read (1.0f + shimmerWindow * (1.0f - ph2)) * b * b;
                const float shifted = shimmerHp.hp (shimmerLp.lp (up)) * 2.8284271f;     // * sqrt (8): same scale as the lines
                for (int i = 0; i < kLines; ++i)
                    o[(size_t) i] = (1.0f - kShimmerShare) * o[(size_t) i] + kShimmerShare * ((i & 1) ? -shifted : shifted);
            }

            // Hadamard mix (orthonormal).
            hadamard8 (o);

            for (int i = 0; i < kLines; ++i)
                lines[(size_t) i].push (o[(size_t) i] + x * ((i & 1) ? -0.35f : 0.35f));

            float wl = (o[0] + o[2] + o[4] + o[6]) * 0.6f;
            float wr = (o[1] + o[3] + o[5] + o[7]) * 0.6f;
            if (cleanLowEnd) { wl = wetHp.apply (0, wl); wr = wetHp.apply (1, wr); }

            const float wetMix = wetGain * g;
            const float dryMix = 1.0f + (dryGain - 1.0f) * g;
            left[s] = left[s] * dryMix + wl * wetMix;
            right[s] = right[s] * dryMix + wr * wetMix;

            modPhase += modInc;
            if (modPhase >= 1.0) modPhase -= 1.0;
        }
    }

    // Engine 4 (SQ-08): the eight line lengths in samples for a size - distinct primes, strictly increasing. A line whose
    // nearest prime is not above the previous line's takes the next prime above it, found by a bounded upward search
    // (review 2026-10-13 C1: the old search could stall forever on a prime whose next two odd numbers are composite).
    static constexpr int kLines = 8;
    static std::array<int, kLines> primeLengths (float sizeScale, double sampleRate) noexcept
    {
        static constexpr float baseMs[kLines] { 31.7f, 37.3f, 41.9f, 45.1f, 53.3f, 59.9f, 67.1f, 73.7f };
        std::array<int, kLines> out {};
        int previous = 1;
        for (int i = 0; i < kLines; ++i)
        {
            int target = nearestPrime ((int) std::lround (baseMs[i] * 0.001f * (float) sampleRate * sizeScale));
            if (target <= previous)
            {
                target = previous + 1;
                for (int k = 0; k < 2048 && ! isPrime (target); ++k)   // prime gaps below 10^9 are under 300
                    ++target;
            }
            out[(size_t) i] = target;
            previous = target;
        }
        return out;
    }

private:
    static constexpr int kDiffusers = 4;
    static constexpr int kSpringStages = 40;

    struct Allpass1 { float x1 = 0.0f, y1 = 0.0f; };

    // Two spring tanks (L / R, slightly different lengths). Each loop runs through a chain of
    // first-order allpasses that delay low frequencies more than highs: every pass smears into a
    // falling chirp, the spring "drip".
    void processSpring (float* left, float* right, int n, const Patch& p, float g0, float g1,
                        float pre, float dryGain, float wetGain) noexcept
    {
        const float baseLen = (0.024f + 0.03f * p[P::RevSize]) * (float) sampleRate;
        const float lens[2] { baseLen, baseLen * 1.13f };
        constexpr float a = -0.68f;
        const bool exact = engineVersion (p) >= 4;
        const float rt60 = exact ? std::fmax (0.1f, p[P::RevDecay]) : std::fmax (0.1f, std::fmin (p[P::RevDecay], 8.0f));
        // Engine 4 (SQ-08): the loop's real length at 1 kHz (the allpass chain's group delay there) and its filters'
        // loss at 1 kHz are paid back in the feedback, so the tail at 1 kHz lasts what Decay shows.
        const float w = 6.2831853f * 1000.0f / (float) sampleRate;
        const float chainDelay = exact ? (float) kSpringStages * (1.0f - a * a) / (1.0f + 2.0f * a * std::cos (w) + a * a)
                                       : 40.0f * 5.0f;          // engine 1-3: an approximate low-frequency delay
        float fbGain[2];
        for (size_t c = 0; c < 2; ++c)
        {
            const float lpHz = 2500.0f + 3500.0f * (1.0f - p[P::RevDamp]);
            springLp[c].setCutoff (lpHz, sampleRate);
            springHp[c].setCutoff (110.0f, sampleRate);
            fbGain[c] = std::pow (10.0f, -3.0f * (lens[c] + chainDelay) / ((float) sampleRate * rt60));
            if (exact)
            {
                // The loss at 1 kHz is paid back; the loop's gain at its own peak (the LP / HP band's middle) stays under
                // 1 (review 2026-10-13 I1: capping the gain before the loss held long decays to a third of what showed).
                const float peakHz = std::sqrt (110.0f * lpHz);
                const float peakLoss = onePoleLpGain (lpHz, peakHz) * onePoleHpGain (110.0f, peakHz);
                // The 1 kHz octave's least-lossy point decays slowest, so it sets the tail: pay back that loss.
                float bandLoss = 0.0f;
                for (float f : { 707.0f, 1000.0f, 1414.0f, std::clamp (peakHz, 707.0f, 1414.0f) })
                    bandLoss = std::fmax (bandLoss, onePoleLpGain (lpHz, f) * onePoleHpGain (110.0f, f));
                fbGain[c] = std::fmin (fbGain[c] / bandLoss, 0.9995f / peakLoss);
            }
        }
        const float gStep = (g1 - g0) / (float) n;

        for (int s = 0; s < n; ++s)
        {
            const float g = g0 + gStep * (float) s;
            predelay.push (0.5f * (left[s] + right[s]) * g);
            const float in = predelay.read (pre);
            float out[2];
            for (size_t c = 0; c < 2; ++c)
            {
                float z = springLines[c].read (lens[c]);
                for (auto& st : springAp[c])
                {
                    const float y = a * z + st.x1 - a * st.y1;
                    st.x1 = z;
                    st.y1 = y;
                    z = y;
                }
                z = springHp[c].hp (springLp[c].lp (z));
                out[c] = z;
                springLines[c].push (in + fastTanh (z * fbGain[c]));
            }
            if (cleanLowEnd) { out[0] = wetHp.apply (0, out[0]); out[1] = wetHp.apply (1, out[1]); }
            const float wetMix = wetGain * g;
            const float dryMix = 1.0f + (dryGain - 1.0f) * g;
            left[s] = left[s] * dryMix + 0.9f * out[0] * wetMix;
            right[s] = right[s] * dryMix + 0.9f * out[1] * wetMix;
        }
    }

    // Engine 4 (SQ-08): the same network, audited.
    // - Line lengths are distinct primes (no two lines share an echo period); when Size moves, each read glides to its
    //   new length rather than jumping.
    // - Each line's absorption follows Jot: its gain for the displayed decay below the damping frequency and for a
    //   shorter decay above it (a first-order shelf), so the tail at 1 kHz lasts what Decay shows. Damping sets how
    //   much faster the highs die and where that starts.
    // - Every type plays the decay shown (Room no longer scales it by 0.6 or caps it at 2.5 s).
    // - Four lines are modulated, slowly and out of phase, to keep the tail from ringing.
    // - Shimmer mixes its shifted copy in at equal power, so the octave-up path does not shorten the tail.
    void processNetwork (float* left, float* right, int n, const Patch& p, float g0, float g1, float pre, float dryGain,
                         float wetGain, ReverbType type) noexcept
    {
        float lenScale = 1.0f, diffusion = 0.62f, dampMul = 1.0f, modMul = 1.0f;
        switch (type)
        {
            case ReverbType::Plate:   lenScale = 0.55f; diffusion = 0.72f; dampMul = 1.8f; modMul = 1.5f; break;
            case ReverbType::Room:    lenScale = 0.32f; diffusion = 0.5f;  dampMul = 0.7f; break;
            case ReverbType::Shimmer: lenScale = 1.15f; modMul = 1.3f; break;
            case ReverbType::Hall:
            case ReverbType::Spring:  break;
        }
        const bool shimmer = type == ReverbType::Shimmer;

        const float sizeScale = (0.35f + 1.3f * p[P::RevSize]) * lenScale;
        if (std::fabs (sizeScale - primedScale) > 1.0e-5f)
        {
            primedScale = sizeScale;
            const auto lengths = primeLengths (sizeScale, sampleRate);
            for (int i = 0; i < kLines; ++i)
                primeLen[(size_t) i] = (float) lengths[(size_t) i];
            if (! lengthsValid)
            {
                curLen = primeLen;
                lengthsValid = true;
            }
        }

        const float rt60 = std::fmax (0.1f, p[P::RevDecay]);
        const float damping = p[P::RevDamp];
        // The shelf's corner stays above the 1 kHz octave (review 2026-10-13 I1: at heavy Damping a corner near 1.5 kHz took
        // the decay shown down with the highs); Damping still sets how much faster the highs die above it.
        const float shelfHz = std::clamp (12000.0f * std::exp2 (-2.5f * damping) * dampMul, kMinShelfHz, 18000.0f);
        const float hfRatio = std::clamp (1.0f - 0.85f * damping / std::fmax (0.5f, dampMul), 0.1f, 1.0f);   // HF decay / Decay
        shimmerLp.setCutoff (std::fmin (9000.0f, shelfHz), sampleRate);
        shimmerHp.setCutoff (250.0f, sampleRate);

        // Shimmer's shifted path costs a share of each pass: its loss per second goes with the passes per second (1 / size;
        // measured 3 dB/s at Size 0.5), paid back up to 16 x the decay shown.
        const float shimmerLoss = kShimmerLossDbPerSec * (1.15f / sizeScale);
        const float loopRt = shimmer ? 60.0f / std::fmax (60.0f / rt60 - shimmerLoss, 60.0f / (16.0f * rt60)) : rt60;
        // Each line's shelf: its gain for the shorter decay above the corner, and its low gain set so that at 707 Hz - the
        // bottom of the 1 kHz octave, which decays slowest and sets the tail heard there - the line loses exactly what the
        // decay shown asks: |gH + (gL - gH) L(707 Hz)| = t, L the one-pole low-pass, solved for gL (review 2026-10-13 I1).
        const float shelfA = 1.0f - std::exp (-6.2831853f * shelfHz / (float) sampleRate);
        const float wRef = 6.2831853f * 707.0f / (float) sampleRate;
        const float denRe = 1.0f - (1.0f - shelfA) * std::cos (wRef), denIm = (1.0f - shelfA) * std::sin (wRef);
        const float den2 = denRe * denRe + denIm * denIm;
        const float lr = shelfA * denRe / den2, li = -shelfA * denIm / den2, l2 = lr * lr + li * li;
        std::array<float, kLines> gLow {}, gHigh {};
        for (int i = 0; i < kLines; ++i)
        {
            const float lenSec = primeLen[(size_t) i] / (float) sampleRate;
            const float target = std::fmin (0.9995f, std::pow (10.0f, -3.0f * lenSec / loopRt));
            const float gh = std::fmin (target, std::pow (10.0f, -3.0f * lenSec / (loopRt * hfRatio)));
            const float d = (-gh * lr + std::sqrt (std::fmax (0.0f, gh * gh * lr * lr - l2 * (gh * gh - target * target)))) / l2;
            gHigh[(size_t) i] = gh;
            gLow[(size_t) i] = std::clamp (gh + d, target, 0.9995f);
            damp[(size_t) i].setCutoff (shelfHz, sampleRate);
        }

        const double modInc = 0.6 / sampleRate;
        const float modDepth = 0.0004f * (float) sampleRate * modMul;
        const float glide = 1.0f / (0.05f * (float) sampleRate);   // a Size change settles in ~50 ms
        const float shimmerWindow = 0.08f * (float) sampleRate;
        const float shimmerStep = 1.0f / shimmerWindow;
        const float shimmerDry = std::sqrt (1.0f - kShimmerShare * kShimmerShare);
        const float gStep = (g1 - g0) / (float) n;

        for (int s = 0; s < n; ++s)
        {
            const float g = g0 + gStep * (float) s;
            predelay.push (0.5f * (left[s] + right[s]) * g);
            float x = predelay.read (pre);

            for (int d = 0; d < kDiffusers; ++d)
            {
                auto& ap = diffusers[(size_t) d];
                const float delayed = ap.read (diffLen[(size_t) d]);
                const float v = x + diffusion * delayed;
                ap.push (v);
                x = delayed - diffusion * v;
            }

            // Lines 1, 3, 5, 7 move slowly, a quarter cycle apart: sin, cos, -sin, -cos of one phase.
            const float ms = std::sin (6.2831853f * (float) modPhase) * modDepth, mc = std::cos (6.2831853f * (float) modPhase) * modDepth;
            const float mod[4] { ms, mc, -ms, -mc };
            std::array<float, kLines> o {};
            for (int i = 0; i < kLines; ++i)
            {
                auto& len = curLen[(size_t) i];
                len += (primeLen[(size_t) i] - len) * glide;
                float d = len;
                if (i & 1)
                    d += mod[i >> 1];
                const float y = lines[(size_t) i].read (d);
                o[(size_t) i] = gHigh[(size_t) i] * y + (gLow[(size_t) i] - gHigh[(size_t) i]) * damp[(size_t) i].lp (y);
            }

            if (shimmer)
            {
                float m = 0.0f;
                for (int i = 0; i < kLines; ++i)
                    m += (i & 1) ? -o[(size_t) i] : o[(size_t) i];
                shimmerLine.push (m * 0.125f);
                shimmerPhase += shimmerStep;
                if (shimmerPhase >= 1.0f) shimmerPhase -= 1.0f;
                const float ph2 = shimmerPhase < 0.5f ? shimmerPhase + 0.5f : shimmerPhase - 0.5f;
                const float a = std::sin (3.14159265f * shimmerPhase), b = std::sin (3.14159265f * ph2);
                const float up = shimmerLine.read (1.0f + shimmerWindow * (1.0f - shimmerPhase)) * a * a
                               + shimmerLine.read (1.0f + shimmerWindow * (1.0f - ph2)) * b * b;
                const float shifted = shimmerHp.hp (shimmerLp.lp (up)) * 2.8284271f;   // * sqrt (8): the lines' scale
                for (int i = 0; i < kLines; ++i)
                    o[(size_t) i] = shimmerDry * o[(size_t) i] + kShimmerShare * ((i & 1) ? -shifted : shifted);
            }

            hadamard8 (o);
            for (int i = 0; i < kLines; ++i)
                lines[(size_t) i].push (o[(size_t) i] + x * ((i & 1) ? -0.35f : 0.35f));

            float wl = (o[0] + o[2] + o[4] + o[6]) * 0.6f;
            float wr = (o[1] + o[3] + o[5] + o[7]) * 0.6f;
            wl = wetHp.apply (0, wl);
            wr = wetHp.apply (1, wr);

            const float wetMix = wetGain * g;
            const float dryMix = 1.0f + (dryGain - 1.0f) * g;
            left[s] = left[s] * dryMix + wl * wetMix;
            right[s] = right[s] * dryMix + wr * wetMix;

            modPhase += modInc;
            if (modPhase >= 1.0) modPhase -= 1.0;
        }
    }

    static bool isPrime (int v) noexcept
    {
        if (v < 2) return false;
        if (v % 2 == 0) return v == 2;
        for (int d = 3; d * d <= v; d += 2)
            if (v % d == 0) return false;
        return true;
    }

    static int nearestPrime (int x) noexcept
    {
        for (int k = 0; k < 1000; ++k)                           // prime gaps below 2^20 are under 120
        {
            if (isPrime (x + k)) return x + k;
            if (isPrime (x - k)) return x - k;
        }
        return x;
    }

    // One-pole magnitudes at f (for the spring loop's loss at 1 kHz).
    float onePoleLpGain (float cutoff, float f) const noexcept
    {
        const float a = 1.0f - std::exp (-6.2831853f * cutoff / (float) sampleRate);
        const float w = 6.2831853f * f / (float) sampleRate;
        return a / std::sqrt (1.0f - 2.0f * (1.0f - a) * std::cos (w) + (1.0f - a) * (1.0f - a));
    }
    float onePoleHpGain (float cutoff, float f) const noexcept
    {
        const float a = 1.0f - std::exp (-6.2831853f * cutoff / (float) sampleRate);
        const float w = 6.2831853f * f / (float) sampleRate;
        // x - lp(x): (1 - a)(1 - z^-1) / (1 - (1 - a) z^-1)
        return (1.0f - a) * 2.0f * std::sin (0.5f * w) / std::sqrt (1.0f - 2.0f * (1.0f - a) * std::cos (w) + (1.0f - a) * (1.0f - a));
    }

    static void hadamard8 (std::array<float, kLines>& a) noexcept
    {
        for (int h = 1; h < kLines; h <<= 1)
            for (int i = 0; i < kLines; i += h << 1)
                for (int j = i; j < i + h; ++j)
                {
                    const float x = a[(size_t) j], y = a[(size_t) (j + h)];
                    a[(size_t) j] = x + y;
                    a[(size_t) (j + h)] = x - y;
                }
        for (auto& v : a)
            v *= 0.35355339f; // 1/sqrt(8)
    }

    double sampleRate = 44100.0;
    DelayLine predelay;
    std::array<DelayLine, kDiffusers> diffusers;
    std::array<float, kDiffusers> diffLen {};
    std::array<DelayLine, kLines> lines;
    std::array<OnePole, kLines> damp;
    std::array<float, kLines> lastOut {};
    double modPhase = 0.0;
    EnableRamp ramp;
    WetHighPass wetHp;                  // SQ-06 (engine 2): no bass in the reverb
    bool cleanLowEnd = true;
    ReverbType lastType = ReverbType::Hall;

    std::array<DelayLine, 2> springLines;
    std::array<std::array<Allpass1, kSpringStages>, 2> springAp {};
    std::array<OnePole, 2> springLp, springHp;

    std::array<float, kLines> primeLen {}, curLen {};         // engine 4: target and gliding line lengths
    float primedScale = -1.0f;
    bool lengthsValid = false;

    static constexpr float kShimmerShare = 0.3f;           // share of the feedback that is shifted each pass
    static constexpr float kShimmerLossDbPerSec = 3.0f;    // engine 4: what the shifted path costs the tail at Size 0.5
    static constexpr float kMinShelfHz = 4000.0f;          // engine 4: the damping shelf's lowest corner
    DelayLine shimmerLine;
    OnePole shimmerLp, shimmerHp;
    float shimmerPhase = 0.0f;
};

} // namespace vf
