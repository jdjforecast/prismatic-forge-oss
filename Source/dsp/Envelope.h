#pragma once

#include <cmath>
#include <cstring>

namespace vf
{

// ADSR with RC-style curves (SQ-05): the attack aims past 1.0 (its overshoot target) and stops at 1.0; decay and
// release aim past their end (an undershoot) and stop there, or are plain exponentials (no undershoot). Each stage has
// a curve, 0..1: the attack from nearly linear (target 4.0) to snappy (1.03), 0.5 = target 1.3 (the sound before
// SQ-05); decay and release from nearly linear (undershoot = the whole span) to exponential (1, the sound before).
// Stage times keep their meaning whatever the curve: the attack reaches 1.0 in its time, decay and release cover 99 %
// (-40 dB) of their span in theirs.
// Click protection: kill() fades along a quintic smoothstep (2 ms on a voice steal, 5 ms on transport stop); a voice
// that restarts while it still sounds blends from where it was into its new attack over 0.5 ms. A fresh note's onset
// is left alone (its transient is the sound).
class Envelope
{
public:
    enum class Stage { Idle, Attack, Decay, Sustain, Release, Fade };

    void prepare (double sr) noexcept { sampleRate = sr; }

    void setParams (float attackS, float decayS, float sustainLevel, float releaseS,
                    float attackCurve = 0.5f, float decayCurve = 1.0f, float releaseCurve = 1.0f) noexcept
    {
        const float now[7] { attackS, decayS, sustainLevel, releaseS, attackCurve, decayCurve, releaseCurve };
        if (std::memcmp (now, last, sizeof (now)) == 0)
            return;   // unchanged (bitwise) - skip recomputing coefficients
        std::memcpy (last, now, sizeof (now));
        sustain = std::fmin (std::fmax (sustainLevel, 0.0f), 1.0f);

        // Attack: target T = 1 + 0.3 x 100^(0.5 - curve); the time constant makes it reach 1.0 at attackS.
        const float ac = std::fmin (std::fmax (attackCurve, 0.0f), 1.0f);
        const bool classicAttack = std::fabs (ac - 0.5f) < 1.0e-6f;
        attackTarget = classicAttack ? 1.3f : 1.0f + 0.3f * std::pow (100.0f, 0.5f - ac);
        attackCoef = coef (attackS / (classicAttack ? 1.466f : std::log (attackTarget / (attackTarget - 1.0f))));
        decayUnder = undershoot (decayCurve);
        decayCoef = coef (decayS / spanConstant (decayUnder));
        releaseUnder = undershoot (releaseCurve);
        releaseTime = releaseS;
        if (stage != Stage::Fade)
            releaseCoef = coef (releaseS / spanConstant (releaseUnder));
    }

    void noteOn() noexcept
    {
        // A restart while it still sounds: blend from the gain it was giving (not its internal level: a second restart
        // inside a blend would jump) into the new attack (0.5 ms).
        blendLeft = stage != Stage::Idle && lastOut > 1.0e-4f ? blendSamples() : 0;
        blendFrom = lastOut;
        blendTotal = blendLeft;
        if (stage == Stage::Fade)
            level = 0.0f;                        // a fading voice's new note starts from silence (the blend covers it)
        stage = Stage::Attack;
        releaseCoef = coef (releaseTime / spanConstant (releaseUnder));
    }

    void noteOff() noexcept
    {
        if (stage != Stage::Idle && stage != Stage::Fade)
        {
            stage = Stage::Release;
            releaseFrom = level;
        }
    }

    // Smooth fade to silence (voice steal: 2 ms, transport stop: 5 ms).
    void kill (float fadeMs = 2.0f) noexcept
    {
        if (stage == Stage::Idle)
            return;
        fadeTotal = std::fmax (1.0f, (float) (fadeMs * 0.001 * sampleRate));
        fadePos = 0.0f;
        fadeFrom = lastOut;                      // from the gain it was giving (a kill inside a blend must not jump)
        blendLeft = 0;
        stage = Stage::Fade;
    }

    void resetToIdle() noexcept { stage = Stage::Idle; level = 0.0f; blendLeft = 0; lastOut = 0.0f; }

    // The gain for this sample: the stage curves and the restart blend.
    inline float next() noexcept { return lastOut = stageNext(); }

    // Advances n samples and returns the level at the start (control-rate use).
    inline float advance (int n) noexcept
    {
        const float start = level;
        for (int i = 0; i < n; ++i)
            next();
        return start;
    }

    bool isActive() const noexcept   { return stage != Stage::Idle; }
    bool isReleasing() const noexcept { return stage == Stage::Release || stage == Stage::Fade; }
    bool isKilling() const noexcept  { return stage == Stage::Fade; }
    float value() const noexcept     { return level; }
    Stage getStage() const noexcept  { return stage; }

private:
    // The stage curves and the restart blend.
    inline float stageNext() noexcept
    {
        switch (stage)
        {
            case Stage::Idle: return 0.0f;
            case Stage::Attack:
                level += (attackTarget - level) * attackCoef;
                if (level >= 1.0f) { level = 1.0f; stage = Stage::Decay; }
                break;
            case Stage::Decay:
                level += (sustain - decayUnder * (1.0f - sustain) - level) * decayCoef;
                if (decayUnder > 0.0f ? level <= sustain : std::fabs (level - sustain) < 1.0e-4f)
                {
                    level = sustain;
                    stage = Stage::Sustain;
                }
                break;
            case Stage::Sustain:
                level = sustain;
                if (sustain <= 0.0f) stage = Stage::Idle;
                break;
            case Stage::Release:
                level += (-releaseUnder * releaseFrom - level) * releaseCoef;
                if (level < 1.0e-4f) { level = 0.0f; stage = Stage::Idle; }
                break;
            case Stage::Fade:
            {
                // Quintic smoothstep: level, slope and curvature all continuous at both ends (a raised cosine's
                // curvature jumps, which a 2 ms fade turns into a click 58 dB down).
                fadePos += 1.0f;
                const float x = std::fmin (fadePos / fadeTotal, 1.0f);
                level = fadeFrom * (1.0f - x * x * x * (10.0f + x * (-15.0f + 6.0f * x)));
                if (fadePos >= fadeTotal) { level = 0.0f; stage = Stage::Idle; }
                return level;
            }
        }
        if (blendLeft > 0)
        {
            const float w = 0.5f - 0.5f * std::cos (3.14159265f * (float) (blendTotal - --blendLeft) / (float) blendTotal);
            return blendFrom + w * (level - blendFrom);
        }
        return level;
    }

    float coef (float timeConstantS) const noexcept
    {
        const double samples = std::fmax (1.0, (double) timeConstantS * sampleRate);
        return (float) (1.0 - std::exp (-1.0 / samples));
    }

    // Decay / release undershoot from the curve: 0 at 1 (exponential), the whole span at 0 (nearly linear).
    static float undershoot (float curve) noexcept
    {
        const float c = std::fmin (std::fmax (curve, 0.0f), 1.0f);
        return (1.0f - c) * (1.0f - c);
    }

    // Time constants in a stage time: the stage covers 99 % of its span (-40 dB) in its time.
    static float spanConstant (float under) noexcept
    {
        return under <= 0.0f ? 4.6f : std::log ((1.0f + under) / (0.01f + under));
    }

    int blendSamples() const noexcept { return (int) std::fmax (1.0, std::round (0.0005 * sampleRate)); }

    double sampleRate = 44100.0;
    Stage stage = Stage::Idle;
    float level = 0.0f, sustain = 1.0f;
    float attackTarget = 1.3f, decayUnder = 0.0f, releaseUnder = 0.0f, releaseFrom = 1.0f, releaseTime = 0.25f;
    float attackCoef = 1.0f, decayCoef = 1.0f, releaseCoef = 1.0f;
    float fadeTotal = 1.0f, fadePos = 0.0f, fadeFrom = 0.0f;
    float blendFrom = 0.0f, lastOut = 0.0f;
    int blendLeft = 0, blendTotal = 1;
    float last[7] { -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f };
};

} // namespace vf
