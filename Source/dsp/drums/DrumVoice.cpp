#include "DrumVoice.h"
#include <algorithm>

namespace vf::drums
{

namespace
{
    constexpr double twoPi = 6.283185307179586;

    // TR-808 hi-hat oscillator frequencies (Hz), the commonly cited values (SPEC 10.1).
    constexpr float kHatFreqs[6] { 205.3f, 304.4f, 369.6f, 522.7f, 540.0f, 800.0f };

    inline float polyBlep (double t, double dt) noexcept
    {
        if (t < dt)       { t /= dt; return (float) (t + t - t * t - 1.0); }
        if (t > 1.0 - dt) { t = (t - 1.0) / dt; return (float) (t * t + t + t + 1.0); }
        return 0.0f;
    }

    // Band-limited square (PolyBLEP), phase in [0, 1).
    inline float square (double phase, double inc) noexcept
    {
        float s = phase < 0.5 ? 1.0f : -1.0f;
        s += polyBlep (phase, inc);
        s -= polyBlep (std::fmod (phase + 0.5, 1.0), inc);
        return s;
    }
}

float rowDecayMs (const KitParams& k, Row row) noexcept
{
    switch (row)
    {
        case Row::Kick:      return k.kick.bodyDecayMs;
        case Row::Snare:
        case Row::Clap:      return k.snare.decayMs;
        case Row::ClosedHat: return k.hat.closedDecayMs;
        case Row::OpenHat:   return k.hat.openDecayMs;
        case Row::Perc:      return k.perc.decayMs;
    }
    return 100.0f;
}

void DrumVoice::start (Row r, const KitParams& kit, float velocity, uint64_t newOrder, uint32_t seed) noexcept
{
    row = r;
    order = newOrder;
    active = true;
    t = 0;
    phase = phase2 = 0.0;
    fadeGain = 1.0f;
    fadeStep = 0.0f;
    burst = 0;
    dcX = dcY = 0.0f;
    rng = FastRandom (seed);
    f1Svf.reset(); f2Svf.reset(); f3Svf.reset();
    const double sr = sampleRate;
    noiseScale = (float) std::sqrt (sr / 44100.0);
    f3Svf.set (16000.0f, 0.7f, sr);
    const float vel = std::clamp (velocity, 0.0f, 1.0f);
    env = 1.0f;
    envCoef = t60Coef (rowDecayMs (kit, r), sr);

    switch (r)
    {
        case Row::Kick:
        {
            // f(t) = f_end + (f_start - f_end) * e^(-t / tau_pitch); tanh drive + x^2, then a DC blocker.
            f0 = kit.kick.startHz;
            f1 = kit.kick.endHz;
            pitchEnv = 1.0f;
            pitchCoef = (float) std::exp (-1.0 / (std::max (1.0, (double) kit.kick.pitchDecayMs) * 0.001 * sr));
            drive = std::clamp (kit.kick.drive, 0.0f, 1.0f);
            click = std::clamp (kit.kick.click, 0.0f, 1.0f);
            dcR = (float) std::exp (-twoPi * 10.0 / sr);
            env2 = 1.0f;
            env2Coef = t60Coef (6.0f, sr);                          // the click
            f1Svf.set (1800.0f, 0.7f, sr);
            gain = 0.72f * vel;
            break;
        }
        case Row::Snare:
        case Row::Clap:
        {
            snareMode = r == Row::Clap ? SnareMode::Clap : kit.snare.mode;
            f0 = kit.snare.toneHz;
            noiseMix = std::clamp (kit.snare.noiseMix, 0.0f, 1.0f);
            pitchEnv = 1.0f;
            pitchCoef = (float) std::exp (-1.0 / (0.005 * sr));
            if (snareMode == SnareMode::Snare)
            {
                env2 = 1.0f;
                env2Coef = t60Coef (0.4f * kit.snare.decayMs, sr);  // tonal body, faster than the noise
                f1Svf.set (kit.snare.noiseHpHz, 0.7f, sr);
                gain = 0.8f * vel;
            }
            else if (snareMode == SnareMode::Clap)
            {
                // 4 noise bursts 10 ms apart, then the tail (band-passed noise).
                env = 0.0f;                                         // the tail starts after the bursts
                env2 = 1.0f;
                env2Coef = t60Coef (9.0f, sr);
                f1Svf.set (1200.0f, 1.1f, sr);
                gain = 1.1f * vel;
            }
            else
            {
                f0 = 840.0f;
                f1 = 2100.0f;
                env2 = 1.0f;
                env2Coef = t60Coef (15.0f, sr);
                f1Svf.set (3500.0f, 0.7f, sr);
                gain = 0.7f * vel;
            }
            break;
        }
        case Row::ClosedHat:
        case Row::OpenHat:
        {
            // 6 square oscillators at non-harmonic frequencies (or noise) -> band-pass ~8.5 kHz -> high-pass.
            hatSource = kit.hat.source;
            for (size_t i = 0; i < 6; ++i)
            {
                hatInc[i] = (float) (kHatFreqs[i] / sr);
                hatPhase[i] = rng.uniform();
            }
            f1Svf.set (8500.0f, 1.2f, sr);
            f2Svf.set (std::clamp (kit.hat.hpHz, 1000.0f, 16000.0f), 0.7f, sr);
            gain = (hatSource == HatSource::Metallic6 ? 1.6f : 1.1f) * vel;
            break;
        }
        case Row::Perc:
        {
            percMode = kit.perc.mode;
            f0 = kit.perc.freqHz;
            if (percMode == PercMode::Bell)
            {
                // 2-operator FM; the index decays faster than the amplitude.
                f1 = kit.perc.freqHz * std::clamp (kit.perc.ratio, 0.5f, 8.0f);
                env2 = 1.0f;
                env2Coef = t60Coef (kit.perc.decayMs / 3.0f, sr);
                gain = 0.55f * vel;
            }
            else if (percMode == PercMode::Rim)
            {
                f0 = 840.0f;
                f1 = 2100.0f;
                env2 = 1.0f;
                env2Coef = t60Coef (15.0f, sr);
                f1Svf.set (3500.0f, 0.7f, sr);
                gain = 0.7f * vel;
            }
            else
            {
                pitchEnv = 1.0f;
                pitchCoef = (float) std::exp (-1.0 / (0.02 * sr));
                gain = 0.8f * vel;
            }
            break;
        }
    }
}

void DrumVoice::choke() noexcept
{
    fade (3.0f);
}

void DrumVoice::fade (float ms) noexcept
{
    if (! active)
        return;
    const float step = 1.0f / (float) std::max (1.0, (double) ms * 0.001 * sampleRate);
    fadeStep = std::max (fadeStep, step);
}

float DrumVoice::kick() noexcept
{
    const float freq = f1 + (f0 - f1) * pitchEnv;
    pitchEnv *= pitchCoef;
    phase += freq / sampleRate;
    phase -= std::floor (phase);
    const float s = (float) std::sin (twoPi * phase);
    const float d = 1.0f + 9.0f * drive;
    const float y = std::tanh (d * s) / std::tanh (d) + 0.15f * drive * s * s;   // drive: y = tanh(d x) + 0.15 x^2
    const float blocked = y - dcX + dcR * dcY;                                  // DC blocker (~10 Hz)
    dcX = y;
    dcY = blocked;
    float out = blocked / (1.0f + 0.15f * drive) * env;
    if (click > 0.0f && env2 > 1.0e-4f)
    {
        out += f1Svf.highPass (noise()) * env2 * 0.35f * click;
        env2 *= env2Coef;
    }
    env *= envCoef;
    return out;
}

float DrumVoice::rim() noexcept
{
    // A 1.2 ms pulse excites two high-Q band-passes at 840 Hz and 2.1 kHz; their impulse response is
    // a pair of damped sines with the row's T60, plus a little noise high-passed above 3.5 kHz.
    phase += f0 / sampleRate;
    phase2 += f1 / sampleRate;
    const float pulse = t < (int64_t) (0.0012 * sampleRate) ? 0.4f : 0.0f;
    float out = ((float) std::sin (twoPi * phase) + 0.6f * (float) std::sin (twoPi * phase2)) * env * 0.55f;
    out += pulse;
    if (env2 > 1.0e-4f)
    {
        out += f1Svf.highPass (noise()) * env2 * 0.2f;
        env2 *= env2Coef;
    }
    env *= envCoef;
    return out;
}

float DrumVoice::snare (SnareMode mode) noexcept
{
    if (mode == SnareMode::Rim)
        return rim();

    if (mode == SnareMode::Clap)
    {
        const int64_t gap = (int64_t) (0.010 * sampleRate);
        if (t % gap == 0 && t / gap < 4)
            env2 = 1.0f;                                    // next burst
        if (t == 3 * gap)
            env = 0.75f;                                    // the tail starts with the last burst
        const float n = f1Svf.bandPass (noise());
        const float out = n * (env2 + env);
        env2 *= env2Coef;
        env *= envCoef;
        return out;
    }

    // Tonal body (two partials with a short pitch drop) + high-passed noise.
    const float pitch = f0 * (1.0f + 0.25f * pitchEnv);
    pitchEnv *= pitchCoef;
    phase += pitch / sampleRate;
    phase2 += pitch * 1.47 / sampleRate;
    const float body = (0.6f * (float) std::sin (twoPi * phase) + 0.4f * (float) std::sin (twoPi * phase2)) * env2;
    const float hiss = f1Svf.highPass (noise()) * env;
    env2 *= env2Coef;
    env *= envCoef;
    return body * (1.0f - noiseMix) + hiss * noiseMix * 1.3f;
}

float DrumVoice::hat() noexcept
{
    float src = 0.0f;
    if (hatSource == HatSource::Metallic6)
    {
        for (size_t i = 0; i < 6; ++i)
        {
            src += square (hatPhase[i], hatInc[i]);
            hatPhase[i] += hatInc[i];
            if (hatPhase[i] >= 1.0) hatPhase[i] -= 1.0;
        }
        src *= 1.0f / 6.0f;
    }
    else
        src = rng.bipolar() * noiseScale;
    const float out = f3Svf.lowPass (f2Svf.highPass (f1Svf.bandPass (src))) * env;
    env *= envCoef;
    return out;
}

float DrumVoice::perc() noexcept
{
    switch (percMode)
    {
        case PercMode::Rim:
            return rim();
        case PercMode::Tom:
        {
            const float freq = f0 * (1.0f + 0.6f * pitchEnv);
            pitchEnv *= pitchCoef;
            phase += freq / sampleRate;
            const float out = (float) std::sin (twoPi * phase) * env;
            env *= envCoef;
            return out;
        }
        case PercMode::Bell:
            break;
    }
    phase += f0 / sampleRate;
    phase2 += f1 / sampleRate;
    const float index = 3.0f * env2;
    const float out = (float) std::sin (twoPi * phase + index * std::sin (twoPi * phase2)) * env;
    env2 *= env2Coef;
    env *= envCoef;
    return out;
}

void DrumVoice::render (float* left, float* right, int n) noexcept
{
    for (int i = 0; i < n && active; ++i)
    {
        float s = 0.0f;
        switch (row)
        {
            case Row::Kick:      s = kick(); break;
            case Row::Snare:
            case Row::Clap:      s = snare (snareMode); break;
            case Row::ClosedHat:
            case Row::OpenHat:   s = hat(); break;
            case Row::Perc:      s = perc(); break;
        }
        if (fadeStep > 0.0f)
        {
            fadeGain -= fadeStep;
            if (fadeGain <= 0.0f) { active = false; fadeGain = 0.0f; }
        }
        s *= gain * fadeGain;
        left[i] += s;
        if (right != nullptr)
            right[i] += s;
        ++t;

        // Done below -80 dB (the clap's tail starts after its bursts).
        const bool clapBursts = (row == Row::Clap || (row == Row::Snare && snareMode == SnareMode::Clap)) && t < (int64_t) (0.031 * sampleRate);
        if (! clapBursts && env < 1.0e-4f && (row != Row::Kick || env2 < 1.0e-4f || click <= 0.0f))
            active = false;
    }
}

} // namespace vf::drums
