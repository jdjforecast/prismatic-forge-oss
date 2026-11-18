#pragma once

#include "../params/ParamTable.h"
#include <cmath>
#include <vector>

namespace vf
{

inline float fastTanh (float x) noexcept
{
    if (x > 3.0f) return 1.0f;
    if (x < -3.0f) return -1.0f;
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

inline float prewarp (float cutoffHz, double sampleRate) noexcept
{
    const float fc = std::fmin (cutoffHz, (float) (sampleRate * 0.45));
    return std::tan (3.14159265f * std::fmax (fc, 5.0f) / (float) sampleRate);
}

// Cytomic / Zavalishin TPT state-variable filter.
struct Svf
{
    float ic1 = 0.0f, ic2 = 0.0f;
    float a1 = 1.0f, a2 = 0.0f, a3 = 0.0f, k = 1.0f;

    void reset() noexcept { ic1 = ic2 = 0.0f; }
    // The other channel's coefficients (SQ-12: both channels share a cutoff; set once, copy).
    void copyCoefficients (const Svf& o) noexcept { a1 = o.a1; a2 = o.a2; a3 = o.a3; k = o.k; }

    void set (float g, float damping) noexcept
    {
        k = damping;
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }

    struct Out { float lp, bp, hp; };

    inline Out tick (float v0) noexcept
    {
        const float v3 = v0 - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1;
        ic2 = 2.0f * v2 - ic2;
        // Soft-limit the band-pass state so self-resonance saturates musically instead of exploding.
        if (std::fabs (ic1) > 2.0f)
            ic1 = 2.0f * fastTanh (ic1 * 0.5f);
        return { v2, v1, v0 - k * v1 - v2 };
    }
};

// 4-pole TPT ladder with a saturating (tanh) feedback path. All the non-linear models share one method (SQ-04): the
// zero-delay loop is solved linearly (the feedback estimate), then the non-linearity is applied at the loop input with
// that estimate - no Newton step (cheaper, and stable under audio-rate cutoff modulation).
// Engine 3 (SQ-04): passband compensation - the input enters the loop scaled by 1 + k, so the bass keeps its level as
// the resonance rises (the DC gain stays 1) - and k reaches 4.1, past the 4.0 a 4-pole ladder needs, so it rings on
// (self-oscillates) at full resonance, held by the tanh. Engines 1 and 2 keep the loop they had (k up to 3.96, the
// output lifted by 1 + 0.35 k; the bass falls as the resonance rises).
struct Ladder
{
    float s[4] { 0.0f, 0.0f, 0.0f, 0.0f };
    float G = 0.0f, oneOverOnePlusG = 1.0f, k = 0.0f, comp = 1.0f, inGain = 1.0f;

    void reset() noexcept { s[0] = s[1] = s[2] = s[3] = 0.0f; }
    void copyCoefficients (const Ladder& o) noexcept { G = o.G; oneOverOnePlusG = o.oneOverOnePlusG; k = o.k; comp = o.comp; inGain = o.inGain; }

    void set (float g, float resonance, int engine = 3) noexcept
    {
        G = g / (1.0f + g);
        oneOverOnePlusG = 1.0f / (1.0f + g);
        const bool compensated = engine >= 3;
        k = (compensated ? 4.1f : 3.96f) * resonance;
        comp = compensated ? 1.0f : 1.0f + 0.35f * k;
        inGain = compensated ? 1.0f + k : 1.0f;
    }

    inline float tick (float x) noexcept
    {
        const float S1 = s[0] * oneOverOnePlusG, S2 = s[1] * oneOverOnePlusG;
        const float S3 = s[2] * oneOverOnePlusG, S4 = s[3] * oneOverOnePlusG;
        const float G2 = G * G, G3 = G2 * G, G4 = G3 * G;
        const float sigma = G3 * S1 + G2 * S2 + G * S3 + S4;
        const float xin = x * inGain;
        const float y4Est = (G4 * xin + sigma) / (1.0f + k * G4);
        float u = fastTanh (xin - k * y4Est);

        for (int i = 0; i < 4; ++i)
        {
            const float v = (u - s[i]) * G;
            const float y = v + s[i];
            s[i] = y + v;
            u = y;
        }
        return u * comp;
    }
};

// 303-style diode ladder (approximation): the TPT ladder with a saturating stage at every pole,
// output taken between the third and fourth pole (a softer 18-24 dB slope) and less bass loss
// as the resonance rises - squelchy rather than whistling.
struct DiodeLadder
{
    float s[4] { 0.0f, 0.0f, 0.0f, 0.0f };
    float G = 0.0f, oneOverOnePlusG = 1.0f, k = 0.0f, comp = 1.0f;

    void reset() noexcept { s[0] = s[1] = s[2] = s[3] = 0.0f; }
    void copyCoefficients (const DiodeLadder& o) noexcept { G = o.G; oneOverOnePlusG = o.oneOverOnePlusG; k = o.k; comp = o.comp; }

    void set (float g, float resonance) noexcept
    {
        G = g / (1.0f + g);
        oneOverOnePlusG = 1.0f / (1.0f + g);
        k = 4.2f * resonance;
        comp = 1.0f + 0.5f * k;
    }

    inline float tick (float x) noexcept
    {
        const float S1 = s[0] * oneOverOnePlusG, S2 = s[1] * oneOverOnePlusG;
        const float S3 = s[2] * oneOverOnePlusG, S4 = s[3] * oneOverOnePlusG;
        const float G2 = G * G, G3 = G2 * G, G4 = G3 * G;
        const float sigma = G3 * S1 + G2 * S2 + G * S3 + S4;
        const float y4Est = (G4 * x + sigma) / (1.0f + k * G4);
        float u = fastTanh (1.2f * (x - k * y4Est)) * 0.8333f;
        float y3 = 0.0f;
        for (int i = 0; i < 4; ++i)
        {
            const float v = (fastTanh (u) - s[i]) * G;
            const float y = v + s[i];
            s[i] = y + v;
            u = y;
            if (i == 2) y3 = y;
        }
        return (0.55f * y3 + 0.45f * u) * comp;
    }
};

// Stereo per-voice filter wrapping all filter types behind one interface.
class VoiceFilter
{
public:
    // Allocates the comb delay lines for rates up to maxRate (call from prepare, never from the audio thread).
    void prepare (double sr, double maxRate = 0.0)
    {
        sampleRate = sr;
        const double sizedFor = std::fmax (sr, maxRate);
        int size = 1;
        while (size < (int) (sizedFor / kCombMinHz) + 8) size <<= 1;
        for (auto& b : comb)
            b.assign ((size_t) size, 0.0f);
        combMask = size - 1;
        reset();
    }

    // The rate it runs at (the host's x the voice's oversampling, SQ-11), up to prepare's maxRate. Audio thread: no
    // allocation; the state is cleared.
    void setSampleRate (double sr) noexcept
    {
        if (std::fabs (sr - sampleRate) > 1.0e-6)
        {
            sampleRate = sr;
            reset();
            fresh = true;
        }
    }

    void reset() noexcept
    {
        for (int c = 0; c < 2; ++c)
        {
            stage1[c].reset(); stage2[c].reset(); ladder[c].reset(); diode[c].reset();
            plain1[c].reset(); plain2[c].reset();
            f1[c].reset(); f2[c].reset(); f3[c].reset();
            if (combUsed) std::fill (comb[c].begin(), comb[c].end(), 0.0f);
            combDamp[c] = 0.0f;
        }
        combWrite = 0;
        combUsed = false;
        fresh = true;
    }

    // engine: the patch's engine version (Patch.h); morph: LP12's SVF morph, 0 LP .. 0.5 BP .. 1 HP (SQ-04).
    void setup (FilterType t, float cutoffHz, float resonance, float drive, int engine = 3, float morph = 0.0f) noexcept
    {
        if (t != type)
            fresh = true;
        type = t;
        engineVersion = engine;
        morphPos = std::fmin (std::fmax (morph, 0.0f), 1.0f);
        driveGain = 1.0f + 6.0f * drive;
        res = std::fmin (std::fmax (resonance, 0.0f), 1.0f);
        // Passband compensation: high resonance lowers the overall level (Moog-like) so the peak
        // stays within ~+15 dB and resonant sweeps don't slam the output limiter.
        resComp = (type == FilterType::Ladder || type == FilterType::Formant || type == FilterType::BP
                   || type == FilterType::Diode || type == FilterType::Comb)
                    ? 1.0f : 1.0f / (1.0f + 1.6f * res * res);
        const bool keptBass = keepBass;
        keepBass = engine >= 3 && (type == FilterType::LP12 || type == FilterType::LP24);
        if (keepBass && ! keptBass)
            for (int c = 0; c < 2; ++c) { plain1[c].reset(); plain2[c].reset(); }
        driveComp = 1.0f / std::pow (driveGain, 0.55f);
        gTarget = prewarp (cutoffHz, sampleRate);
        combTarget = (float) (sampleRate / std::fmin (std::fmax (cutoffHz, kCombMinHz), (float) (sampleRate * 0.45)));
        if (fresh)
        {
            gPrev = gTarget;
            combPrev = combTarget;
            fresh = false;
        }

        if (type == FilterType::Formant)
            setupFormant (cutoffHz, res);
    }

    // Cutoff (g) is interpolated per sample from the previous chunk's value.
    void process (float* left, float* right, int n) noexcept
    {
        float* ch[2] { left, right };
        const bool driven = driveGain > 1.001f;
        if (type == FilterType::Comb)
        {
            processComb (ch, n, driven);
            return;
        }
        const float gStep = (gTarget - gPrev) / (float) n;
        // A cutoff that holds (most sustained notes) needs its coefficients once, not every sample (SQ-12): the same g.
        const bool gliding = gTarget < gPrev || gTarget > gPrev;
        if (! gliding)
            setCoefficients (gPrev);

        for (int i = 0; i < n; ++i)
        {
            if (gliding)
                setCoefficients (gPrev + gStep * (float) (i + 1));
            for (int c = 0; c < 2; ++c)
            {
                float in = ch[c][i];
                if (driven)
                    in = fastTanh (in * driveGain) * driveComp;
                ch[c][i] = keepBass ? tickKeepingBass (c, in) : tick (c, in * resComp);
            }
        }
        gPrev = gTarget;
    }

private:
    // Engine 3, LP12 / LP24 (SQ-04 passband compensation): the resonance's level cap (resComp) scales the resonant
    // filter only, and the rest comes from a plain (Butterworth) low-pass at the same cutoff, so the bass keeps its
    // level while the peak stays capped. At zero resonance resComp is 1 and the plain path adds nothing.
    inline float tickKeepingBass (int c, float in) noexcept
    {
        const float resonant = tick (c, in);
        const float plainLp = type == FilterType::LP24 ? plain2[c].tick (plain1[c].tick (in).lp).lp : plain1[c].tick (in).lp;
        const float lpShare = type == FilterType::LP12 ? std::fmax (0.0f, 1.0f - 2.0f * morphPos) : 1.0f;   // morph's LP part
        return resComp * resonant + (1.0f - resComp) * lpShare * plainLp;
    }

    static constexpr float kCombMinHz = 25.0f;

    // Tuned feedback comb: peaks at the cutoff and its harmonics (metallic, pitched resonance;
    // with key track at 100 % it rings at the played note). Resonance = feedback.
    void processComb (float* const* ch, int n, bool driven) noexcept
    {
        if (comb[0].size() < 8) return;
        combUsed = true;
        const float fb = 0.3f + 0.68f * res;
        const float norm = 1.2f * std::sqrt (1.0f - fb);
        const float dampA = 1.0f - std::exp (-6.2831853f * std::fmin (16000.0f, (float) sampleRate / combTarget * 8.0f) / (float) sampleRate);
        const float dStep = (combTarget - combPrev) / (float) n;
        for (int i = 0; i < n; ++i)
        {
            const float d = std::fmin ((float) (combMask - 4), std::fmax (2.0f, combPrev + dStep * (float) (i + 1)));
            const int di = (int) d;
            const float fr = d - (float) di;
            for (int c = 0; c < 2; ++c)
            {
                float in = ch[c][i];
                if (driven) in = fastTanh (in * driveGain) * driveComp;
                const auto& buf = comb[c];
                const float a = buf[(size_t) ((combWrite - di) & combMask)];
                const float b = buf[(size_t) ((combWrite - di - 1) & combMask)];
                combDamp[c] += dampA * ((a + fr * (b - a)) - combDamp[c]);
                const float y = in * (1.0f - 0.5f * fb) + fastTanh (fb * combDamp[c]);
                comb[c][(size_t) combWrite] = y;
                ch[c][i] = y * norm;
            }
            combWrite = (combWrite + 1) & combMask;
        }
        combPrev = combTarget;
    }

    inline float tick (int c, float in) noexcept
    {
        switch (type)
        {
            case FilterType::LP12:
            {
                const auto o = stage1[c].tick (in);
                if (morphPos <= 0.0f)
                    return o.lp;
                // SVF morph (SQ-04): LP -> BP (unity peak) -> HP, crossfaded on the same state.
                const float bp = o.bp * stage1[c].k;
                return morphPos < 0.5f ? o.lp + 2.0f * morphPos * (bp - o.lp) : bp + (2.0f * morphPos - 1.0f) * (o.hp - bp);
            }
            case FilterType::LP24:  return stage2[c].tick (stage1[c].tick (in).lp).lp;
            case FilterType::BP:    return stage1[c].tick (in).bp * stage1[c].k;
            case FilterType::HP:    return stage1[c].tick (in).hp;
            case FilterType::Notch: { const auto o = stage1[c].tick (in); return o.lp + o.hp; }
            case FilterType::Ladder: return ladder[c].tick (in);
            case FilterType::Diode:  return diode[c].tick (in);
            case FilterType::Scream:
            {
                // The resonance path is clipped hard: at high resonance it screams and distorts.
                const float y = stage1[c].tick (in).lp;
                stage1[c].ic1 = 1.1f * fastTanh (stage1[c].ic1 * 0.909f);
                return y * (1.0f + 0.6f * res);
            }
            case FilterType::Comb:   return in;       // processed in processComb()
            case FilterType::Formant:
            {
                const float a = f1[c].tick (in).bp * f1[c].k;
                const float b = f2[c].tick (in).bp * f2[c].k;
                const float d = f3[c].tick (in).bp * f3[c].k;
                return 1.6f * (a + 0.7f * b + 0.45f * d);
            }
        }
        return in;
    }

    inline void setCoefficients (float g) noexcept
    {
        switch (type)
        {
            // Both channels share the cutoff: the left's coefficients are computed, the right copies them (SQ-12).
            case FilterType::LP24:
                stage1[0].set (g, 1.848f); stage2[0].set (g, 0.765f + (0.12f - 0.765f) * res);
                stage1[1].copyCoefficients (stage1[0]); stage2[1].copyCoefficients (stage2[0]);
                if (keepBass)
                {
                    plain1[0].set (g, 1.848f); plain2[0].set (g, 0.765f);
                    plain1[1].copyCoefficients (plain1[0]); plain2[1].copyCoefficients (plain2[0]);
                }
                break;
            case FilterType::Ladder:
                ladder[0].set (g, res, engineVersion);
                ladder[1].copyCoefficients (ladder[0]);
                break;
            case FilterType::Diode:
                diode[0].set (g, res);
                diode[1].copyCoefficients (diode[0]);
                break;
            case FilterType::Scream:
                stage1[0].set (g, 2.0f - 1.98f * res);
                stage1[1].copyCoefficients (stage1[0]);
                break;
            case FilterType::Formant: case FilterType::Comb:
                break;
            case FilterType::LP12: case FilterType::BP: case FilterType::HP: case FilterType::Notch:
                stage1[0].set (g, 2.0f - 1.9f * res);   // k >= 0.1 (Q <= 10)
                stage1[1].copyCoefficients (stage1[0]);
                if (keepBass)
                {
                    plain1[0].set (g, 1.414f);
                    plain1[1].copyCoefficients (plain1[0]);
                }
                break;
        }
    }

    void setupFormant (float cutoffHz, float resonance) noexcept
    {
        // Cutoff sweeps the vowel: U O A E I across 100 Hz .. 8 kHz.
        static constexpr float table[5][3] { { 300, 870, 2240 }, { 570, 840, 2410 }, { 730, 1090, 2440 },
                                             { 530, 1840, 2480 }, { 270, 2290, 3010 } };
        const float m = std::fmin (std::fmax (std::log2 (std::fmax (cutoffHz, 100.0f) / 100.0f) / std::log2 (80.0f), 0.0f), 1.0f);
        const float fp = m * 4.0f;
        const int i0 = (int) fp;
        const int i1 = i0 < 4 ? i0 + 1 : 4;
        const float fr = fp - (float) i0;
        const float damping = 0.35f - 0.27f * resonance;

        for (int c = 0; c < 2; ++c)
        {
            f1[c].set (prewarp (table[i0][0] + fr * (table[i1][0] - table[i0][0]), sampleRate), damping);
            f2[c].set (prewarp (table[i0][1] + fr * (table[i1][1] - table[i0][1]), sampleRate), damping);
            f3[c].set (prewarp (table[i0][2] + fr * (table[i1][2] - table[i0][2]), sampleRate), damping);
        }
    }

    double sampleRate = 44100.0;
    FilterType type = FilterType::LP24;
    float driveGain = 1.0f, driveComp = 1.0f, resComp = 1.0f;
    float res = 0.0f, gPrev = 0.1f, gTarget = 0.1f, morphPos = 0.0f;
    int engineVersion = 3;
    float combPrev = 100.0f, combTarget = 100.0f;
    bool fresh = true;
    Svf stage1[2], stage2[2], f1[2], f2[2], f3[2];
    Svf plain1[2], plain2[2];          // engine 3: the plain low-pass that keeps the bass (tickKeepingBass)
    bool keepBass = false;
    Ladder ladder[2];
    DiodeLadder diode[2];
    std::vector<float> comb[2];
    float combDamp[2] {};
    int combMask = 0, combWrite = 0;
    bool combUsed = true;              // the lines hold audio (reset() clears them only then)
};

} // namespace vf
