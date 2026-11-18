#include "Voice.h"
#include <algorithm>
#include <cmath>

namespace vf
{

// MPE (PF-045): full pressure opens a member-channel note's filter by this many octaves. A slide (CC 74) moves both
// wavetable positions by up to +-0.5 from its centre (64).
static constexpr float kMpePressureOctaves = 2.0f;

namespace
{
    inline double midiToHz (double note) noexcept { return 440.0 * std::exp2 ((note - 69.0) / 12.0); }
    inline float clamp01 (float x) noexcept { return std::fmin (1.0f, std::fmax (0.0f, x)); }

    inline float polyBlep (double t, double dt) noexcept
    {
        if (t < dt) { t /= dt; return (float) (t + t - t * t - 1.0); }
        if (t > 1.0 - dt) { t = (t - 1.0) / dt; return (float) (t * t + t + t + 1.0); }
        return 0.0f;
    }

    SampleLayer::Settings sampleSettings (const Patch& p, double pitch, float posMod, float densityMod)
    {
        SampleLayer::Settings s;
        s.granular = p.choice (P::SmpMode) == 1;
        s.pitchRatio = std::exp2 ((pitch - (double) p[P::SmpRoot] + (double) p[P::SmpTune]) / 12.0);
        s.start = p[P::SmpStart];
        s.loop = p.on (P::SmpLoop);
        s.grainPos = clamp01 (p[P::GrPos] + posMod);
        s.grainSizeMs = p[P::GrSize];
        s.grainDensity = p[P::GrDensity] * std::exp2 (densityMod * 2.0f);
        s.spray = p[P::GrSpray];
        s.pitchRand = p[P::GrPitchRand];
        s.reverse = p[P::GrReverse];
        return s;
    }
}

int Voice::measuredDelay (juce::dsp::Oversampling<float>& os, double sr, int chunk)
{
    constexpr int length = 1024, maxLag = 16;
    std::vector<float> in ((size_t) length), outL ((size_t) length);
    for (int i = 0; i < length; ++i)
        in[(size_t) i] = (float) std::sin (2.0 * juce::MathConstants<double>::pi * 1000.0 * i / sr);
    std::vector<float> l ((size_t) chunk), r ((size_t) chunk);
    os.reset();
    for (int pos = 0; pos < length; pos += chunk)
    {
        const int n = std::min (chunk, length - pos);
        std::copy (in.begin() + pos, in.begin() + pos + n, l.begin());
        std::copy (in.begin() + pos, in.begin() + pos + n, r.begin());
        float* ch[2] { l.data(), r.data() };
        juce::dsp::AudioBlock<float> block (ch, 2, (size_t) n);
        os.processSamplesUp (block);
        os.processSamplesDown (block);
        std::copy (l.begin(), l.begin() + n, outL.begin() + pos);
    }
    os.reset();
    int best = 0;
    double bestC = -1.0e30;
    for (int lag = 0; lag <= maxLag; ++lag)
    {
        double c = 0.0;
        for (int i = 256; i < length - maxLag; ++i) c += (double) in[(size_t) i] * outL[(size_t) (i + lag)];
        if (c > bestC) { bestC = c; best = lag; }
    }
    return best;
}

void Voice::prepare (double sr)
{
    sampleRate = sr;
    oscA.prepare (sr);
    oscB.prepare (sr);
    using OS = juce::dsp::Oversampling<float>;
    up2 = std::make_unique<OS> (2, 1, OS::filterHalfBandPolyphaseIIR, true, false);
    up4 = std::make_unique<OS> (2, 2, OS::filterHalfBandPolyphaseIIR, true, false);
    up2->initProcessing ((size_t) kChunk);
    up4->initProcessing ((size_t) kChunk);
    latency2 = measuredDelay (*up2, sr, kChunk);
    latency4 = measuredDelay (*up4, sr, kChunk);
    sampleLayer.prepare (sr);
    transient.prepare (sr);
    filter.prepare (sr, 4.0 * sr);
    filter2.prepare (sr, 4.0 * sr);
    ampEnv.prepare (sr);
    filtEnv.prepare (sr);
    modEnv.prepare (sr);
    smpEnv.prepare (sr);

    // Noise shaping follows the sample rate (SPEC 5.9): Paul Kellet's pink-noise poles were designed
    // at 44.1 kHz; they keep their corner frequencies here, and the level per Hz stays the same at any
    // rate (44.1 kHz gives exactly the original coefficients). Crackle keeps its decay time.
    static constexpr double poles[5] { 0.99886, 0.99332, 0.96900, 0.86650, 0.55000 };
    static constexpr double gains[5] { 0.0555179, 0.0750759, 0.1538520, 0.3104856, 0.5329522 };
    const double ratio = 44100.0 / sr;
    pinkDensity = (float) std::sqrt (sr / 44100.0);
    for (int i = 0; i < 5; ++i)
    {
        const double pole = std::pow (poles[i], ratio);
        pinkPole[i] = (float) pole;
        pinkGain[i] = (float) (gains[i] * (1.0 - pole) / (1.0 - poles[i])) * pinkDensity;
    }
    crackleDecay = (float) std::pow (0.86, ratio);
    hardStop();
}

void Voice::updateEnvelopes (const Patch& p) noexcept
{
    // A2: drift and variance scale the times a little per note (envScale is exactly 1 otherwise).
    const float s = envScale;
    ampEnv.setParams (p[P::AmpA] * s, p[P::AmpD] * s, p[P::AmpS], p[P::AmpR] * s, p[P::AmpACurve], p[P::AmpDCurve], p[P::AmpRCurve]);
    filtEnv.setParams (p[P::FltA] * s, p[P::FltD] * s, p[P::FltS], p[P::FltR] * s);
    modEnv.setParams (p[P::ModA], p[P::ModD], p[P::ModS], p[P::ModR]);
    smpEnv.setParams (0.001f, 0.05f, 1.0f, p[P::AmpR]);
}

void Voice::setSlot (int index) noexcept
{
    FastRandom r ((uint32_t) (0x5EEDu + 7919u * (uint32_t) index));
    slotPitch = r.bipolar();
    slotCutoff = r.bipolar();
    slotEnv = r.bipolar();
    for (auto& v : slotUnisonA) v = r.bipolar();
    for (auto& v : slotUnisonB) v = r.bipolar();
}

void Voice::start (int newNote, float vel, float glideFromNote, uint64_t newOrder, const VoiceContext& ctx, uint32_t seed) noexcept
{
    const Patch& p = *ctx.patch;
    rng = FastRandom (seed);

    active = true;
    released = false;
    sustained = false;
    note = newNote;
    velocity = vel;
    order = newOrder;
    randomValue = rng.bipolar();

    targetPitch = (double) newNote;
    currentPitch = glideFromNote >= 0.0f ? (double) glideFromNote : (double) newNote;
    penvLevel = 1.0f;
    subPhase = 0.0;
    lastSubInc = -1.0;
    lastGainL = lastGainR = -1.0f;
    crackle = 0.0f;
    std::fill (std::begin (pink), std::end (pink), 0.0f);

    // Quality (SQ-11): the note's oversampling, fixed while it sounds. FM or hard sync in the patch (or FM in its mod
    // matrix): the oscillator pair renders at that rate too.
    bool fmRouted = false;
    for (int slot = 0; slot < kNumModSlots; ++slot)
        fmRouted = fmRouted || (p.choice (modSrc (slot)) > 0 && p.choice (modDst (slot)) == (int) ModDst::Fm && std::abs (p[modAmt (slot)]) > 1.0e-6f);
    // A2 analog life: fixed for the note (engine 5 and later; amounts 0 = the engine-4 voice exactly).
    analog = engineVersion (p) >= 5;
    driftAmt = analog ? clamp01 (p[P::Drift]) : 0.0f;
    varAmt = analog ? clamp01 (p[P::VoiceVariance]) : 0.0f;
    stacked = analog && p.choice (P::UnisonStack) == 1 && ctx.stackUnison;
    envScale = 1.0f;
    if (driftAmt > 0.0f || varAmt > 0.0f)
    {
        analogRng = FastRandom (seed ^ 0xA2D1F7u);
        pitchWalk.start (analogRng, 0.15f);      // pitch (0.15-0.45 s) and cutoff (0.25-0.75 s) wander faster than
        cutoffWalk.start (analogRng, 0.25f);     // the unison voices against each other
        for (auto& w : walkA) w.start (analogRng, 0.25f);
        for (auto& w : walkB) w.start (analogRng, 0.25f);
        envScale = std::clamp (1.0f + 0.12f * driftAmt * analogRng.bipolar() + 0.15f * varAmt * slotEnv, 0.7f, 1.3f);
    }
    dcInL = dcOutL = dcInR = dcOutR = 0.0f;
    {
        const int stack = stacked ? 2 : 1;
        oscVoiceCount = std::min (Oscillator::kMaxVoices, (int) p[P::AUnison] * stack)
                      + (p.on (P::BOn) ? std::min (Oscillator::kMaxVoices, (int) p[P::BUnison] * stack) : 0);
    }

    oversample = ctx.oversample >= 4 ? 4 : ctx.oversample >= 2 ? 2 : 1;
    pairOversampled = oversample > 1 && (p[P::FmAmount] > 0.001f || fmRouted || p.on (P::BSync));
    oscA.prepare (sampleRate * (pairOversampled ? oversample : 1));
    oscB.prepare (sampleRate * (pairOversampled ? oversample : 1));
    filter.setSampleRate (sampleRate * oversample);
    filter2.setSampleRate (sampleRate * oversample);
    if (up2 != nullptr) up2->reset();
    if (up4 != nullptr) up4->reset();
    alignDelay = ctx.alignTo4x && oversample == 2 ? std::clamp (latency4 - latency2, 0, (int) alignL.size() - 1) : 0;
    alignL.fill (0.0f);
    alignR.fill (0.0f);
    alignPos = 0;
    smpLineL.fill (0.0f);
    smpLineR.fill (0.0f);
    smpPos = 0;
    envDelay = std::min ((oversample == 4 ? latency4 : oversample == 2 ? latency2 : 0) + alignDelay, (int) envLine.size() - 1);
    envLine.fill (0.0f);
    envPos = 0;

    // Phase per oscillator (SQ-03); Global follows Osc Phase as before (and draws its random phases in the same order).
    auto phaseMode = [&p] (P which)
    {
        switch (p.choice (which))
        {
            case 1:  return Oscillator::PhaseMode::Spread;
            case 2:  return Oscillator::PhaseMode::Random;
            case 3:  return Oscillator::PhaseMode::Free;
            default: return p.choice (P::OscPhase) == 1 ? Oscillator::PhaseMode::Random : Oscillator::PhaseMode::Zero;
        }
    };
    oscA.reset (phaseMode (P::APhase), rng);
    oscB.reset (phaseMode (P::BPhase), rng);
    filter.reset();
    filter2.reset();
    filter2Active = false;

    updateEnvelopes (p);
    ampEnv.resetToIdle();
    filtEnv.resetToIdle();
    modEnv.resetToIdle();
    smpEnv.resetToIdle();
    ampEnv.noteOn();
    filtEnv.noteOn();
    modEnv.noteOn();
    smpEnv.noteOn();

    lastALevel = p.on (P::AOn) ? p[P::ALevel] : 0.0f;
    lastBLevel = p.on (P::BOn) ? p[P::BLevel] : 0.0f;
    lastSmpLevel = p[P::SmpLevel];
    lastSub = p[P::SubLevel];
    lastNoise = p[P::NoiseLevel];

    sampleLayer.start (ctx.sample, sampleSettings (p, currentPitch, 0.0f, 0.0f), rng.next());
    // The transient layer (SQ-10) starts with the body: after the oversampling delay the amp envelope waits for too.
    transient.start (p, ctx.sample, midiToHz ((double) newNote), seed, envDelay);
}

void Voice::changeNote (int newNote, float vel, bool retrigger, const VoiceContext& ctx) noexcept
{
    note = newNote;
    targetPitch = (double) newNote;
    released = false;
    sustained = false;

    if (retrigger)
    {
        velocity = vel;
        penvLevel = 1.0f;
        ampEnv.noteOn();
        filtEnv.noteOn();
        modEnv.noteOn();
        smpEnv.noteOn();
        sampleLayer.start (ctx.sample, sampleSettings (*ctx.patch, targetPitch, 0.0f, 0.0f), rng.next());
        transient.start (*ctx.patch, ctx.sample, midiToHz ((double) newNote), (uint32_t) order * 2654435761u + (uint32_t) newNote, envDelay);
    }
}

void Voice::release() noexcept
{
    released = true;
    ampEnv.noteOff();
    filtEnv.noteOff();
    modEnv.noteOff();
    smpEnv.noteOff();
}

void Voice::kill (float fadeMs) noexcept
{
    released = true;
    ampEnv.kill (fadeMs);
    smpEnv.kill (fadeMs);
    transient.fadeOut ((int) std::lround (fadeMs * 0.001 * sampleRate));
}

void Voice::hardStop() noexcept
{
    active = false;
    released = false;
    sustained = false;
    ampEnv.resetToIdle();
    filtEnv.resetToIdle();
    modEnv.resetToIdle();
    transient.stop();
}

void Voice::render (float* left, float* right, int n, const VoiceContext& ctx) noexcept
{
    if (! active || n <= 0)
        return;

    const Patch& p = *ctx.patch;
    updateEnvelopes (p);

    const float fEnv = filtEnv.advance (n);
    const float mEnv = modEnv.advance (n);

    // --- modulation matrix -------------------------------------------------
    float src[(int) ModSrc::Count] {};
    src[(int) ModSrc::Lfo1] = ctx.lfo1;
    src[(int) ModSrc::Lfo2] = ctx.lfo2;
    src[(int) ModSrc::ModEnv] = mEnv;
    src[(int) ModSrc::FiltEnv] = fEnv;
    src[(int) ModSrc::Velocity] = velocity;
    src[(int) ModSrc::ModWheel] = ctx.modWheel;
    // MPE (PF-045): a note on a member channel plays its own bend, pressure and slide; pressure is its Aftertouch too.
    const bool mpeNote = ctx.mpe != nullptr && channel > 0;
    const float pressure = mpeNote ? std::max (ctx.mpe->pressure[(size_t) channel], ctx.aftertouch) : ctx.aftertouch;   // channel 1's too
    const float noteBend = mpeNote ? ctx.mpe->bend[(size_t) channel] * ctx.mpe->bendRange : 0.0f;
    const float slide = mpeNote ? ctx.mpe->timbre[(size_t) channel] - 0.5f : 0.0f;
    src[(int) ModSrc::Aftertouch] = pressure;
    src[(int) ModSrc::KeyTrack] = (float) ((currentPitch - 60.0) / 60.0);
    src[(int) ModSrc::Random] = randomValue;

    // 16 slots (PF-043); invert flips the source: 1 - x for a one-way source, -x for a two-way one.
    float dst[(int) ModDst::Count] {};
    for (int s = 0; s < kNumModSlots; ++s)
    {
        const int si = p.choice (modSrc (s));
        const int di = p.choice (modDst (s));
        const float amt = p[modAmt (s)];
        if (si > 0 && di > 0 && amt != 0.0f && si < (int) ModSrc::Count && di < (int) ModDst::Count)
        {
            float v = src[si];
            if (p.on (modInv (s)))
                v = isBipolar ((ModSrc) si) ? -v : 1.0f - v;
            dst[di] += v * amt;
        }
    }

    // --- pitch ---------------------------------------------------------------
    const auto mode = (VoiceMode) p.choice (P::VoiceMode);
    const float glide = p[P::Glide];
    if (mode != VoiceMode::Poly && glide > 0.0005f)
    {
        const double coef = 1.0 - std::exp (-(double) n / (glide * 0.25 * sampleRate));
        currentPitch += (targetPitch - currentPitch) * coef;
    }
    else
    {
        currentPitch = targetPitch;
    }

    penvLevel *= (float) std::exp (-(double) n / (std::fmax (0.005f, p[P::PenvDecay]) * 0.33 * sampleRate));
    double basePitch = currentPitch + ctx.bendSemis + noteBend + p[P::PenvAmt] * penvLevel + dst[(int) ModDst::Pitch] * 24.0f;

    // A2: drift (slow walks) and the slot's variance move pitch, each unison voice and the cutoff a little.
    const bool alive = driftAmt > 0.0f || varAmt > 0.0f;
    float lifeOct = 0.0f;
    if (alive)
    {
        const float dt = (float) n / (float) sampleRate;
        pitchWalk.advance (dt, analogRng);
        cutoffWalk.advance (dt, analogRng);
        for (auto& w : walkA) w.advance (dt, analogRng);
        for (auto& w : walkB) w.advance (dt, analogRng);
        basePitch += (double) (driftAmt * 14.0f * pitchWalk.value() + varAmt * 5.0f * slotPitch) * 0.01;   // cents
        for (size_t u = 0; u < centsA.size(); ++u)
        {
            centsA[u] = driftAmt * 6.0f * walkA[u].value() + varAmt * 3.0f * slotUnisonA[u];
            centsB[u] = driftAmt * 6.0f * walkB[u].value() + varAmt * 3.0f * slotUnisonB[u];
        }
        lifeOct = driftAmt * 0.35f * cutoffWalk.value() + varAmt * 0.2f * slotCutoff;
    }
    const int stack = stacked ? 2 : 1;
    const double nyq = sampleRate * 0.49;

    std::fill_n (bufL, n, 0.0f);
    std::fill_n (bufR, n, 0.0f);

    // --- oscillators -----------------------------------------------------------
    const float fm = clamp01 (p[P::FmAmount] + dst[(int) ModDst::Fm]);
    const bool aOn = p.on (P::AOn);
    const bool bOn = p.on (P::BOn);
    const float detuneMod = dst[(int) ModDst::Detune];

    // Band-limit headroom: FM sidebands reach ~(index + 1) x the modulator above the carrier and
    // synced slaves have steep edges, so both read darker mips to keep aliasing down.
    oscA.setBrightnessHeadroom (fm > 0.001f ? 1.0 + 6.0 * (double) (fm * fm) : 1.0);
    oscB.setBrightnessHeadroom (p.on (P::BSync) ? 2.5 : 1.0);

    // An oversampled pair renders at the voice's rate into oscL / oscR and joins the rest after it goes up (below);
    // otherwise the pair renders into the host-rate buffer with everything else.
    const int pairFactor = pairOversampled ? oversample : 1;
    const int osN = n * pairFactor;
    float* outL = pairOversampled ? oscL : bufL;
    float* outR = pairOversampled ? oscR : bufR;
    if (pairOversampled)
    {
        std::fill_n (oscL, osN, 0.0f);
        std::fill_n (oscR, osN, 0.0f);
    }

    const double pitchA = basePitch + 12.0 * p[P::AOct] + p[P::ASemi] + p[P::AFine] * 0.01;
    oscA.setup (p.choice (P::ATable), clamp01 (p[P::APos] + dst[(int) ModDst::OscAPos] + slide),
                std::clamp (midiToHz (pitchA), 0.5, nyq), (int) p[P::AUnison] * stack,
                clamp01 (p[P::ADetune] + detuneMod), p[P::ASpread], (Oscillator::DetuneCurve) p.choice (P::ADetuneCurve),
                engineVersion (p) < 3, alive ? centsA.data() : nullptr);

    if (bOn || fm > 0.001f)
    {
        const double pitchB = basePitch + 12.0 * p[P::BOct] + p[P::BSemi] + p[P::BFine] * 0.01 + dst[(int) ModDst::OscBPitch] * 24.0f;
        oscB.setup (p.choice (P::BTable), clamp01 (p[P::BPos] + dst[(int) ModDst::OscBPos] + slide),
                    std::clamp (midiToHz (pitchB), 0.5, nyq), (int) p[P::BUnison] * stack,
                    clamp01 (p[P::BDetune] + detuneMod), p[P::BSpread], (Oscillator::DetuneCurve) p.choice (P::BDetuneCurve),
                    engineVersion (p) < 3, alive ? centsB.data() : nullptr);

        const float* syncPtr = nullptr;
        if (p.on (P::BSync))
        {
            oscA.advanceMaster (sync, osN);
            syncPtr = sync;
        }

        const float bLevel = bOn ? p[P::BLevel] : 0.0f;
        oscB.render (outL, outR, osN, lastBLevel, bLevel, nullptr, syncPtr, fm > 0.001f ? monoB : nullptr);
        lastBLevel = bLevel;
    }
    else
    {
        lastBLevel = 0.0f;
    }

    if (aOn)
    {
        const float* pmPtr = nullptr;
        if (fm > 0.001f)
        {
            const float depth = fm * fm * 1.2f;
            for (int i = 0; i < osN; ++i)
                pm[i] = monoB[i] * depth;
            pmPtr = pm;
        }
        const float aLevel = p[P::ALevel];
        oscA.render (outL, outR, osN, lastALevel, aLevel, pmPtr, nullptr, nullptr);
        lastALevel = aLevel;
    }
    else
    {
        lastALevel = 0.0f;
    }


    // --- sub -----------------------------------------------------------------
    const float subLevel = clamp01 (p[P::SubLevel] + dst[(int) ModDst::SubLevel]);
    if (subLevel > 0.0f || lastSub > 0.0f)
    {
        const double subPitch = basePitch - 12.0 * (1 + p.choice (P::SubOct));
        const double incTarget = std::clamp (midiToHz (subPitch), 0.5, nyq) / sampleRate;
        if (lastSubInc <= 0.0) lastSubInc = incTarget;
        const double incStep = (incTarget - lastSubInc) / n;
        const int shape = p.choice (P::SubShape);
        const float gStep = (subLevel - lastSub) / (float) n;

        for (int i = 0; i < n; ++i)
        {
            float s;
            if (shape == 0)
                s = std::sin (6.2831853f * (float) subPhase);
            else if (shape == 1)
                s = subPhase < 0.5 ? (float) (4.0 * subPhase - 1.0) : (float) (3.0 - 4.0 * subPhase);
            else
            {
                const double inc = lastSubInc + incStep * i;
                s = subPhase < 0.5 ? 1.0f : -1.0f;
                s += polyBlep (subPhase, inc);
                s -= polyBlep (std::fmod (subPhase + 0.5, 1.0), inc);
                s *= 0.7f;
            }
            const float g = (lastSub + gStep * (float) i) * 0.8f;
            bufL[i] += s * g;
            bufR[i] += s * g;
            subPhase += lastSubInc + incStep * (i + 1);
            if (subPhase >= 1.0)
                subPhase -= 1.0;
        }
        lastSubInc = incTarget;
        lastSub = subLevel;
    }

    // --- noise ---------------------------------------------------------------
    const float noiseLevel = clamp01 (p[P::NoiseLevel] + dst[(int) ModDst::Noise]);
    if (noiseLevel > 0.0f || lastNoise > 0.0f)
    {
        const int type = p.choice (P::NoiseType);
        const float gStep = (noiseLevel - lastNoise) / (float) n;
        const float crackleProb = (float) (0.0012 * 44100.0 / sampleRate);

        for (int i = 0; i < n; ++i)
        {
            const float w = rng.bipolar();
            float s = w;
            if (type == 1)
            {
                for (int k = 0; k < 5; ++k)
                    pink[k] = pinkPole[k] * pink[k] + w * pinkGain[k];
                const float wd = w * pinkDensity;           // the near-Nyquist terms: same level per Hz
                pink[5] = -0.7616f * pink[5] - wd * 0.0168980f;
                s = (pink[0] + pink[1] + pink[2] + pink[3] + pink[4] + pink[5] + pink[6] + wd * 0.5362f) * 0.11f;
                pink[6] = wd * 0.115926f;
            }
            else if (type == 2)
            {
                if (rng.uniform() < crackleProb)
                    crackle = rng.bipolar();
                else
                    crackle *= crackleDecay;
                s = crackle + w * 0.02f;
            }
            const float g = (lastNoise + gStep * (float) i) * 0.5f;
            bufL[i] += s * g;
            bufR[i] += s * g;
        }
        lastNoise = noiseLevel;
    }

    // --- sample layer ------------------------------------------------------------
    const float smpLevel = p[P::SmpLevel];
    const bool direct = p.choice (P::SmpRoute) == 1;
    bool directActive = false;
    if (ctx.sample != nullptr && (smpLevel > 0.0f || lastSmpLevel > 0.0f))
    {
        const auto settings = sampleSettings (p, basePitch, dst[(int) ModDst::SmpPos], dst[(int) ModDst::GrainDensity]);
        if (direct)
        {
            std::fill (smpL, smpL + n, 0.0f);
            std::fill (smpR, smpR + n, 0.0f);
            sampleLayer.render (ctx.sample, settings, smpL, smpR, n, lastSmpLevel, smpLevel);
            directActive = true;
        }
        else
            sampleLayer.render (ctx.sample, settings, bufL, bufR, n, lastSmpLevel, smpLevel);
    }
    lastSmpLevel = smpLevel;

    // --- filter ------------------------------------------------------------------
    const float cutoffOct = p[P::FltKeytrack] * (float) ((currentPitch - 60.0) / 12.0)
                          + p[P::FltEnvAmt] * fEnv * 7.0f
                          + dst[(int) ModDst::Cutoff] * 5.0f
                          + (mpeNote ? pressure * kMpePressureOctaves : 0.0f)       // MPE pressure opens this note's filter
                          + lifeOct;                                                // A2 drift / variance (0 otherwise)
    const float cutoff = std::clamp (p[P::FltCutoff] * std::exp2 (cutoffOct), 20.0f, 20000.0f);
    filter.setup ((FilterType) p.choice (P::FltType), cutoff, clamp01 (p[P::FltRes] + dst[(int) ModDst::Resonance]), p[P::FltDrive],
                  engineVersion (p), p[P::FltMorph]);

    // Up: the filter and its drive run at the voice's rate (SQ-11); an oversampled FM / sync pair joins here.
    auto* os = oversample == 4 ? up4.get() : oversample == 2 ? up2.get() : nullptr;
    float* hostChannels[2] { bufL, bufR };
    juce::dsp::AudioBlock<float> hostBlock (hostChannels, 2, (size_t) n);
    float* fl = bufL;
    float* fr = bufR;
    int fn = n;
    if (os != nullptr)
    {
        auto upBlock = os->processSamplesUp (hostBlock);
        fl = upBlock.getChannelPointer (0);
        fr = upBlock.getChannelPointer (1);
        fn = (int) upBlock.getNumSamples();
        if (pairOversampled)
            for (int i = 0; i < fn; ++i) { fl[i] += oscL[i]; fr[i] += oscR[i]; }
    }

    // A2 warmth: asymmetric soft saturation of the oscillator bus, before the filter and at its rate. Unity gain for
    // small signals; the bias adds even harmonics; a 10 Hz DC blocker removes the offset it leaves.
    if (analog && p[P::Warmth] > 0.0f)
    {
        const float w = clamp01 (p[P::Warmth]);
        const float k = 1.0f + 4.0f * w, bias = 0.2f * w;
        auto fastTanh = [] (float x) { x = std::clamp (x, -3.0f, 3.0f); const float x2 = x * x; return x * (27.0f + x2) / (27.0f + 9.0f * x2); };
        const float tb = fastTanh (k * bias);
        // The curve's slope where the bias puts it: d/dx [x (27 + x^2) / (27 + 9 x^2)] = (x^2 - 9)^2 / (9 (x^2 + 3)^2).
        const float x0 = k * bias, x0s = x0 * x0;
        const float slope = k * (x0s - 9.0f) * (x0s - 9.0f) / (9.0f * (x0s + 3.0f) * (x0s + 3.0f));
        const float norm = 1.0f / std::max (0.25f, slope);
        const float r = (float) std::exp (-2.0 * juce::MathConstants<double>::pi * 10.0 / (sampleRate * oversample));
        for (int i = 0; i < fn; ++i)
        {
            const float yl = (fastTanh (k * (fl[i] + bias)) - tb) * norm;
            const float yr = (fastTanh (k * (fr[i] + bias)) - tb) * norm;
            dcOutL = yl - dcInL + r * dcOutL; dcInL = yl; fl[i] = dcOutL;
            dcOutR = yr - dcInR + r * dcOutR; dcInR = yr; fr[i] = dcOutR;
        }
    }

    if (p.on (P::Flt2On))
    {
        // Filter 2 follows filter 1's key track / envelope / modulation by Follow (0 = fixed cutoff).
        const float cutoff2 = std::clamp (p[P::Flt2Cutoff] * std::exp2 (cutoffOct * p[P::Flt2Follow]), 20.0f, 20000.0f);
        if (! filter2Active) filter2.reset();
        filter2Active = true;
        filter2.setup ((FilterType) p.choice (P::Flt2Type), cutoff2, clamp01 (p[P::Flt2Res]), 0.0f, engineVersion (p));
        if (p.choice (P::FltRouting) == (int) FilterRouting::Parallel)
        {
            std::copy (fl, fl + fn, parL);
            std::copy (fr, fr + fn, parR);
            filter.process (fl, fr, fn);
            filter2.process (parL, parR, fn);
            for (int i = 0; i < fn; ++i) { fl[i] += parL[i]; fr[i] += parR[i]; }
        }
        else
        {
            filter.process (fl, fr, fn);
            filter2.process (fl, fr, fn);
        }
    }
    else
    {
        filter2Active = false;
        filter.process (fl, fr, fn);
    }

    // Down to the host rate (into bufL / bufR).
    if (os != nullptr)
        os->processSamplesDown (hostBlock);
    if (alignDelay > 0)                                  // SQ-11b: line a 2x note up with the 4x ones
        for (int i = 0; i < n; ++i)
        {
            alignL[(size_t) alignPos] = bufL[i];
            alignR[(size_t) alignPos] = bufR[i];
            const auto from = (size_t) ((alignPos - alignDelay) & 7);
            bufL[i] = alignL[from];
            bufR[i] = alignR[from];
            alignPos = (alignPos + 1) & 7;
        }

    // --- amp -------------------------------------------------------------------------
    const float velGain = 1.0f - p[P::AmpVel] * (1.0f - velocity * velocity);
    const float ampMod = std::clamp (1.0f + dst[(int) ModDst::Amp], 0.0f, 2.0f);
    const float pan = std::clamp (dst[(int) ModDst::Pan], -1.0f, 1.0f);
    const float angle = (pan + 1.0f) * 0.25f * 3.14159265f;
    const float panL = std::cos (angle) * 1.41421356f;
    const float panR = std::sin (angle) * 1.41421356f;
    const float gL = velGain * ampMod * panL, gR = velGain * ampMod * panR;
    if (lastGainL < 0.0f) { lastGainL = gL; lastGainR = gR; }
    const float stepL = (gL - lastGainL) / (float) n, stepR = (gR - lastGainR) / (float) n;

    // Amp / pan modulation is ramped across the chunk (no zipper on fast tremolo or auto-pan).
    for (int i = 0; i < n; ++i)
    {
        envLine[(size_t) envPos] = ampEnv.next();
        const float e = envLine[(size_t) ((envPos - envDelay) & 7)];
        envPos = (envPos + 1) & 7;
        left[i] += bufL[i] * e * (lastGainL + stepL * (float) (i + 1));
        right[i] += bufR[i] * e * (lastGainR + stepR * (float) (i + 1));
    }

    // Direct sample route: after the filter, gated by its own envelope (velocity / pan still apply), and as late as the
    // body (the oversampling delay, review 2026-10-13 M3).
    for (int i = 0; i < n; ++i)
    {
        const float g = smpEnv.next();
        smpLineL[(size_t) smpPos] = directActive ? smpL[i] * g : 0.0f;
        smpLineR[(size_t) smpPos] = directActive ? smpR[i] * g : 0.0f;
        const auto from = (size_t) ((smpPos - envDelay) & 7);
        smpPos = (smpPos + 1) & 7;
        left[i] += smpLineL[from] * (lastGainL + stepL * (float) (i + 1));
        right[i] += smpLineR[from] * (lastGainR + stepR * (float) (i + 1));
    }
    // Transient layer (SQ-10): after the amp envelope, with the voice's velocity, amp modulation and pan.
    if (transient.isSounding())
        transient.render (left, right, n, gL, gR, ctx.sample);
    lastGainL = gL;
    lastGainR = gR;

    const bool sampleSounding = directActive && smpEnv.isActive() && sampleLayer.isSounding();
    if (! ampEnv.isActive() && ! sampleSounding && ! transient.isSounding())
        active = false;
}

} // namespace vf
