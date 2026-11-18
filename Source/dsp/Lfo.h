#pragma once

#include "Oscillator.h"   // FastRandom
#include "Transport.h"
#include "../params/ParamTable.h"
#include <atomic>
#include <cmath>

namespace vf
{

// Global (per-engine) LFO, bipolar output. Tempo-synced LFOs lock to host ppq while playing.
class Lfo
{
public:
    void prepare (double sr, uint32_t seed) noexcept { sampleRate = sr; rng = FastRandom (seed); reset(); }

    void reset() noexcept
    {
        phase = 0.0;
        lastRead = 0.0;
        smoothedValid = false;
        retriggered = false;
        prevRandom = rng.bipolar();
        nextRandom = rng.bipolar();
        held = prevRandom;
    }

    // A note restarts the cycle without a new random value. When the cycle had just ended (the phase passed its end since
    // the last read), that cycle's new value is taken first, as before PF-047. Synced to a playing host the position
    // sets the phase, so a retrigger changes nothing there (review 2026-10-08 I3: it used to swallow grid steps).
    void retrigger() noexcept
    {
        if (syncPlaying)
            return;
        double pending = phase + lastStart;
        pending -= std::floor (pending);
        if (pending < lastRead - 0.5)
            newCycle();
        phase = 0.0;
        retriggered = true;
    }

    // Returns the value at the start of the chunk and advances by n samples. startPhase (0..1 of a cycle) shifts where
    // the shape is read (PF-047); smooth (0..1) slews the output, its time constant smooth^2 x a quarter of the cycle
    // (0 = the raw shape).
    float tick (int n, const Transport& t, int sampleOffset, LfoShape shape, bool sync, float rateHz, int divIndex,
                float startPhase = 0.0f, float smooth = 0.0f) noexcept
    {
        const double divBeats = choices::divisionInBeats (divIndex);
        syncPlaying = sync && t.playing;
        lastStart = (double) startPhase;

        if (syncPlaying)
        {
            const double ppq = t.ppqAt (sampleOffset);
            phase = ppq / divBeats;
            phase -= std::floor (phase);
        }

        // Where the shape is read; a cycle of the shape as read begins when it wraps (the random shapes take their
        // next value there, so a phase offset moves their steps too). A retrigger restarts without a new value.
        double readAt = phase + (double) startPhase;
        readAt -= std::floor (readAt);
        if (readAt < lastRead - 0.5 && ! retriggered)
            newCycle();
        retriggered = false;
        lastRead = readAt;
        float value = shapeAt (shape, readAt);

        const double hz = sync ? (t.bpm / 60.0) / divBeats : (double) rateHz;
        if (smooth > 0.0f && hz > 0.0)
        {
            const double tau = (double) (smooth * smooth) * 0.25 / hz;          // seconds
            const float k = (float) (1.0 - std::exp (-(double) n / (tau * sampleRate)));
            smoothed = smoothedValid ? smoothed + (value - smoothed) * k : value;
            smoothedValid = true;
            value = smoothed;
        }
        else
        {
            smoothed = value;
            smoothedValid = true;
        }
        phase += hz * n / sampleRate;
        if (phase >= 1.0)
            phase -= std::floor (phase);

        current = value;
        uiPhase.store ((float) readAt, std::memory_order_relaxed);
        uiValue.store (value, std::memory_order_relaxed);
        return value;
    }

    float value() const noexcept { return current; }

    // For the display (PF-047): where the shape was last read (0..1, phase offset included) and the value it gave.
    std::atomic<float> uiPhase { 0.0f }, uiValue { 0.0f };

private:
    void newCycle() noexcept
    {
        prevRandom = nextRandom;
        nextRandom = rng.bipolar();
        held = prevRandom;
    }

    float shapeAt (LfoShape shape, double ph) const noexcept
    {
        const float p = (float) ph;
        switch (shape)
        {
            case LfoShape::Sine:         return std::sin (6.2831853f * p);
            case LfoShape::Triangle:     return p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p;
            case LfoShape::Saw:          return 1.0f - 2.0f * p;                 // falling saw (classic "wub")
            case LfoShape::Square:       return p < 0.5f ? 1.0f : -1.0f;
            case LfoShape::SampleHold:   return held;
            case LfoShape::SmoothRandom:
            {
                const float s = 0.5f - 0.5f * std::cos (3.14159265f * p);
                return prevRandom + (nextRandom - prevRandom) * s;
            }
        }
        return 0.0f;
    }

    double sampleRate = 44100.0;
    double phase = 0.0;
    float current = 0.0f, smoothed = 0.0f;
    double lastRead = 0.0, lastStart = 0.0;
    bool smoothedValid = false, retriggered = false, syncPlaying = false;
    float prevRandom = 0.0f, nextRandom = 0.0f, held = 0.0f;
    FastRandom rng;
};

} // namespace vf
