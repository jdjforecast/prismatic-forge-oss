#pragma once

#include "FxUtil.h"
#include "../Filter.h"
#include "../Transport.h"
#include "../../params/Patch.h"

namespace vf
{

// Tempo-synced stereo / ping-pong delay with filtered, softly saturated feedback.
// Modes: Digital (the original), Tape (wow / flutter, darker and saturating repeats, slow
// re-pitching when the time changes), Reverse (each delay-length chunk plays backwards).
class Delay
{
public:
    void prepare (double sr, int)
    {
        sampleRate = sr;
        for (auto& l : lines)
            l.prepare ((int) (4.5 * sr));
        ramp.prepare (sr);
        wetHp.prepare (sr);
        reset();
    }

    void reset()
    {
        for (auto& l : lines) l.clear();
        for (auto& f : lp) f.reset();
        for (auto& f : hp) f.reset();
        wetHp.reset();
        smoothedDelay = -1.0f;
        wowPhase = flutterPhase = 0.0;
        revPos = 0.0f;
    }

    void settle (const Patch& p) noexcept { ramp.settle (p.on (P::DlyOn)); }

    void process (float* left, float* right, int n, const Patch& p, const Transport& t) noexcept
    {
        float g0, g1;
        const bool on = p.on (P::DlyOn);
        if (ramp.justEnabled (on)) reset();
        if (! ramp.update (on, n, g0, g1))
            return;
        const bool cleanLowEnd = engineVersion (p) >= 2;

        // Divisions longer than a bar (shared with the LFO list) are capped at one bar.
        const double beats = std::min (choices::divisionInBeats (p.choice (P::DlyDiv)), t.beatsPerBar());
        const float target = (float) std::fmin (beats * t.samplesPerBeat(), (double) lines[0].capacity() - 8.0);
        if (smoothedDelay < 0.0f) smoothedDelay = target;
        const float smooth = 1.0f - std::exp (-1.0f / (0.08f * (float) sampleRate));

        const auto mode = (DelayMode) p.choice (P::DlyMode);
        if (mode != lastMode)
        {
            reset();
            lastMode = mode;
            if (smoothedDelay < 0.0f) smoothedDelay = target;
        }
        const bool tape = mode == DelayMode::Tape, reverse = mode == DelayMode::Reverse;
        const float tapeSmooth = 1.0f - std::exp (-1.0f / (0.35f * (float) sampleRate));   // tape re-pitches slowly
        const float revLen = std::fmax (64.0f, std::fmin (target, 0.5f * ((float) lines[0].capacity() - 8.0f)));

        const float fb = p[P::DlyFeedback];
        const float mix = p[P::DlyMix];
        const bool ping = p.on (P::DlyPingPong);
        const float tone = p[P::DlyTone];
        for (int c = 0; c < 2; ++c)
        {
            lp[c].setCutoff (1200.0f * std::exp2 (tone * 4.0f) * (tape ? 0.55f : 1.0f), sampleRate);
            hp[c].setCutoff (40.0f + tone * 260.0f + (tape ? 50.0f : 0.0f), sampleRate);
        }
        const float gStep = (g1 - g0) / (float) n;
        const double wowInc = 0.55 / sampleRate, flutterInc = 6.3 / sampleRate;

        for (int i = 0; i < n; ++i)
        {
            smoothedDelay += (target - smoothedDelay) * (tape ? tapeSmooth : smooth);
            float dl, dr;
            if (reverse)
            {
                // Two read heads half a chunk apart, each sweeping backwards through the last chunk
                // (delay 2 * pos), with sin^2 windows that sum to one.
                revPos += 1.0f;
                if (revPos >= revLen) revPos -= revLen;
                const float p2 = revPos + 0.5f * revLen < revLen ? revPos + 0.5f * revLen : revPos - 0.5f * revLen;
                const float w1 = std::sin (3.14159265f * revPos / revLen), w2 = std::sin (3.14159265f * p2 / revLen);
                dl = lines[0].read (1.0f + 2.0f * revPos) * w1 * w1 + lines[0].read (1.0f + 2.0f * p2) * w2 * w2;
                dr = lines[1].read (1.0f + 2.0f * revPos) * w1 * w1 + lines[1].read (1.0f + 2.0f * p2) * w2 * w2;
            }
            else if (tape)
            {
                wowPhase += wowInc;
                if (wowPhase >= 1.0) wowPhase -= 1.0;
                flutterPhase += flutterInc;
                if (flutterPhase >= 1.0) flutterPhase -= 1.0;
                const float wobble = 1.0f + 0.0035f * std::sin (6.2831853f * (float) wowPhase)
                                          + 0.0009f * std::sin (6.2831853f * (float) flutterPhase);
                dl = lines[0].read (smoothedDelay * wobble);
                dr = lines[1].read (smoothedDelay * wobble * 1.0004f);
            }
            else
            {
                dl = lines[0].read (smoothedDelay);
                dr = lines[1].read (smoothedDelay);
            }
            const float drive = tape ? 1.8f : 1.0f;          // tape saturates earlier, same small-signal gain
            const float fl = fastTanh (hp[0].hp (lp[0].lp (dl)) * fb * drive) / drive;
            const float fr = fastTanh (hp[1].hp (lp[1].lp (dr)) * fb * drive) / drive;

            const float m = mix * (g0 + gStep * (float) i);
            const float inGate = g0 + gStep * (float) i;   // stop feeding new input while fading out

            if (ping)
            {
                const float mono = 0.5f * (left[i] + right[i]) * inGate;
                lines[0].push (mono + fr);
                lines[1].push (fl);
            }
            else
            {
                lines[0].push (left[i] * inGate + fl);
                lines[1].push (right[i] * inGate + fr);
            }

            if (cleanLowEnd) { dl = wetHp.apply (0, dl); dr = wetHp.apply (1, dr); }   // the output tap, not the loop
            left[i] += dl * m;
            right[i] += dr * m;
        }
    }

private:
    double sampleRate = 44100.0;
    DelayLine lines[2];
    OnePole lp[2], hp[2];
    float smoothedDelay = -1.0f;
    EnableRamp ramp;
    WetHighPass wetHp;                  // SQ-06 (engine 2): echoes without bass
    DelayMode lastMode = DelayMode::Digital;
    double wowPhase = 0.0, flutterPhase = 0.0;
    float revPos = 0.0f;
};

} // namespace vf
