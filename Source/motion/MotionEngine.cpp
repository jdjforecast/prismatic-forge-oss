#include "MotionEngine.h"
#include "../params/ParamTable.h"
#include <cmath>

namespace vf
{

namespace motion
{
    const SceneDef& definition (Scene s) noexcept
    {
        using C = Curve;
        using I = Internal;
        // constexpr: built at compile time, so the first call (on the audio thread) runs no initialiser.
        static constexpr std::array<SceneDef, kNumScenes> defs {{
            { "Build", "Opens the filter, adds energy, noise and space, and pumps harder into the next section",
              {{ { P::FltCutoff, C::Exp, 0.35f }, { P::MacroEnergy, C::Ramp, 0.35f }, { P::NoiseLevel, C::Exp, 0.3f },
                 { P::RevMix, C::Ramp, 0.25f, I::None, P::RevOn }, { P::PumpDepth, C::Ramp, 0.3f, I::None, P::PumpOn },
                 { P::OutHp, C::LateRamp, 0.25f }, { P::OutWidth, C::Ramp, 0.15f } }}, 7, 0.0f },
            { "Drop", "One bar of rising high-pass and reverb wash; everything slams back on the next downbeat",
              {{ { P::OutHp, C::SCurve, 0.55f }, { P::RevMix, C::LateRamp, 0.35f, I::None, P::RevOn },
                 { P::MacroEnergy, C::Ramp, 0.25f }, { P::NoiseLevel, C::Exp, 0.25f } }}, 4, 4.0f },
            { "Breakdown", "Darker, wider and more spacious, with less pump and energy",
              {{ { P::OutLp, C::SCurve, -0.35f }, { P::MacroSpace, C::SCurve, 0.35f }, { P::MacroEnergy, C::SCurve, -0.3f },
                 { P::PumpDepth, C::Step, -0.6f }, { P::OutWidth, C::SCurve, 0.25f } }}, 5, 0.0f, 4.0f },
            { "Fill", "A one-bar echo-out and filter wobble to lead into the next phrase",
              {{ { P::DlyMix, C::LateRamp, 0.45f, I::None, P::DlyOn }, { P::DlyFeedback, C::LateRamp, 0.25f },
                 { P::FltCutoff, C::Wobble, 0.2f }, { P::MacroMovement, C::Ramp, 0.3f } }}, 4, 4.0f },
            { "Tape Stop", "The sound slows down and stops like a turntable losing power",
              {{ { P::Count, C::Exp, -24.0f, I::PitchSemis }, { P::Count, C::LateRamp, -40.0f, I::GainDb },
                 { P::OutLp, C::Exp, -0.25f } }}, 3, 2.0f },
            { "Wash Out", "Drowns the sound in reverb and echoes, then lets the tail carry you out",
              {{ { P::RevMix, C::SCurve, 0.55f, I::None, P::RevOn }, { P::RevDecay, C::Ramp, 0.3f },
                 { P::DlyMix, C::SCurve, 0.35f, I::None, P::DlyOn }, { P::DlyFeedback, C::Ramp, 0.25f },
                 { P::OutLp, C::SCurve, -0.2f }, { P::GfxShimmer, C::Ramp, 0.3f }, { P::MacroEnergy, C::SCurve, -0.2f } }}, 7, 0.0f, 4.0f },
        }};
        return defs[(size_t) juce::jlimit (0, kNumScenes - 1, (int) s)];
    }

    float curveValue (Curve c, float t, double beatInScene) noexcept
    {
        t = juce::jlimit (0.0f, 1.0f, t);
        switch (c)
        {
            case Curve::Ramp:     return t;
            case Curve::Exp:      return t * t;
            case Curve::SCurve:   return t * t * (3.0f - 2.0f * t);
            case Curve::Step:     return t > 0.0f ? 1.0f : 0.0f;
            case Curve::LateRamp: return t < 0.5f ? 0.0f : (t - 0.5f) * 2.0f;
            case Curve::Wobble:   return (float) std::sin (beatInScene * juce::MathConstants<double>::twoPi * 4.0) * std::min (1.0f, t * 2.0f);  // 1/16 wobble
            case Curve::Decay:    return 1.0f - t;
        }
        return t;
    }

    P triggerParam (Scene s) noexcept
    {
        static const P p[] { P::SceneBuild, P::SceneDrop, P::SceneBreakdown, P::SceneFill, P::SceneTapeStop, P::SceneWashOut };
        return p[juce::jlimit (0, kNumScenes - 1, (int) s)];
    }

    double lengthBeats (int choice) noexcept
    {
        static const double bars[] { 1.0, 2.0, 4.0, 8.0, 16.0 };
        return bars[juce::jlimit (0, 4, choice)] * 4.0;
    }
}

using namespace motion;

void MotionEngine::reset() noexcept
{
    lastValue.fill (-1.0f);
    lastFire.fill (-1.0e9);
    state.fill (State::Idle);
    internalPitch = 0.0f;
    internalGain = 1.0f;
    for (auto& s : status) s.state = 0;
}

void MotionEngine::beginBlock (const Patch& target, const Transport& t, int numSamples) noexcept
{
    const double ppq = t.ppqAtStart;
    const double blockEnd = ppq + numSamples / t.samplesPerBeat();
    const double bar = t.beatsPerBar();
    const bool resync = resyncRequested.exchange (false, std::memory_order_acq_rel);
    for (int i = 0; i < kNumScenes; ++i)
    {
        // A hit: the pad parameter rose (a printed pulse, a pad through the host) or fire() was called.
        // Only the rising edge counts (review I2: flips made loop wraps and playback start fire).
        // The first block after a restore only takes the values in.
        const float v = target[triggerParam ((Scene) i)] >= 0.5f ? 1.0f : 0.0f;
        bool hit = ! resync && lastValue[(size_t) i] >= 0.0f && v > 0.5f && lastValue[(size_t) i] < 0.5f
                && clockSeconds - lastFire[(size_t) i] > kDebounceSeconds;
        lastValue[(size_t) i] = v;
        if (const auto r = requests[(size_t) i].load (std::memory_order_acquire); r != seenRequests[(size_t) i])
        {
            seenRequests[(size_t) i] = r;
            hit = true;
        }
        if (hit)
        {
            // Arm: start on the next bar line - or in this bar, if the hit came just after its downbeat.
            const double barStart = std::floor ((ppq + 1.0e-6) / bar) * bar;
            const double next = ppq - barStart < kLateGraceBeats ? barStart : barStart + bar;
            const auto& def = definition ((Scene) i);
            state[(size_t) i] = State::Armed;
            startPpq[(size_t) i] = next;
            length[(size_t) i] = def.fixedBeats > 0.0f ? def.fixedBeats : lengthBeats (target.choice (P::SceneLength));
            release[(size_t) i] = def.releaseBeats;
            lastFire[(size_t) i] = clockSeconds;
            status[(size_t) i].fires.fetch_add (1, std::memory_order_relaxed);
        }

        auto& st = state[(size_t) i];
        if (st == State::Armed && blockEnd > startPpq[(size_t) i])
            st = State::Running;
        if (st == State::Running && ppq >= startPpq[(size_t) i] + length[(size_t) i] + release[(size_t) i])
            st = State::Idle;                           // finished (and faded back): the sound is handed back unchanged
        if (st == State::Running && ppq < startPpq[(size_t) i] - bar)
            st = State::Idle;                           // host jumped back before the scene: cancel

        status[(size_t) i].state.store ((int) st, std::memory_order_relaxed);
        status[(size_t) i].startPpq.store (startPpq[(size_t) i], std::memory_order_relaxed);
        status[(size_t) i].lengthBeats.store (length[(size_t) i], std::memory_order_relaxed);
    }
    clockSeconds += numSamples / std::max (1.0, t.sampleRate);
}

float MotionEngine::laneOffset (const Lane& lane, Scene, double ppq, double start, double lengthBeats, float amount,
                                double releaseBeats) noexcept
{
    if (ppq < start || lengthBeats <= 0.0)
        return 0.0f;
    const float t = (float) ((ppq - start) / lengthBeats);
    if (t >= 1.0f)
    {
        // Release: from the end value back to nothing (the wash-out tail carries you out).
        const double intoRelease = ppq - (start + lengthBeats);
        if (releaseBeats <= 0.0 || intoRelease >= releaseBeats)
            return 0.0f;
        return lane.depth * curveValue (lane.curve, 1.0f, lengthBeats) * amount * (float) (1.0 - intoRelease / releaseBeats);
    }
    return lane.depth * curveValue (lane.curve, t, ppq - start) * amount;
}

void MotionEngine::apply (Patch& effective, const Patch& target, double ppq, bool macroLanes) noexcept
{
    const float amount = juce::jlimit (0.0f, 1.0f, target[P::MotionAmount]);
    float pitch = 0.0f, gainDb = 0.0f;
    for (int i = 0; i < kNumScenes; ++i)
    {
        if (state[(size_t) i] != State::Running || ppq < startPpq[(size_t) i])
            continue;
        const auto& def = definition ((Scene) i);
        for (int l = 0; l < def.numLanes; ++l)
        {
            const auto& lane = def.lanes[(size_t) l];
            const float off = laneOffset (lane, (Scene) i, ppq, startPpq[(size_t) i], length[(size_t) i], amount, release[(size_t) i]);
            if (lane.internal == Internal::PitchSemis) { pitch += off; continue; }
            if (lane.internal == Internal::GainDb)     { gainDb += off; continue; }
            const bool isMacro = lane.param >= P::MacroEnergy && lane.param <= P::MacroTexture;
            if (isMacro != macroLanes)
                continue;
            if (lane.forceOn != P::Count && off != 0.0f)
                effective[lane.forceOn] = 1.0f;
            const auto& sp = spec (lane.param);
            effective[lane.param] = sp.denormalise (juce::jlimit (0.0f, 1.0f, sp.normalise (effective[lane.param]) + off));
        }
    }
    if (! macroLanes)
    {
        internalPitch = pitch;
        internalGain = juce::Decibels::decibelsToGain (gainDb, -80.0f);
    }
}

} // namespace vf
