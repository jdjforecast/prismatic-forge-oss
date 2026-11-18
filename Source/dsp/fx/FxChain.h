#pragma once

#include "Delay.h"
#include "Dimension.h"
#include "Drive.h"
#include "GranularFx.h"
#include "ModFx.h"
#include "Output.h"
#include "Pump.h"
#include "Reverb.h"
#include "Squash.h"

namespace vf
{

// Fixed-order effects chain: Drive > Squash > Mod FX > Granular > Dimension > Delay > Reverb > Pump > Output.
// (Squash sits before Pump so upward compression cannot refill the duck.)
// Engine 2 (SQ-06): Mono bass works on the voice bus, after Drive and Squash (808 saturation keeps the whole band) and
// before the time-based effects, whose wet signals are high-passed on both sides.
class FxChain
{
public:
    void prepare (double sampleRate, int maxBlock)
    {
        drive.prepare (sampleRate, maxBlock);
        modFx.prepare (sampleRate, maxBlock);
        granular.prepare (sampleRate, maxBlock);
        dimension.prepare (sampleRate, maxBlock);
        delay.prepare (sampleRate, maxBlock);
        reverb.prepare (sampleRate, maxBlock);
        pump.prepare (sampleRate, maxBlock);
        squash.prepare (sampleRate, maxBlock);
        output.prepare (sampleRate, maxBlock);
        monoBass.prepare (sampleRate);
    }

    void reset()
    {
        drive.reset(); modFx.reset(); granular.reset(); dimension.reset(); delay.reset();
        reverb.reset(); pump.reset(); squash.reset(); output.reset();
        monoBass.reset();
    }

    // Effects that are on start fully on (no 12 ms fade-in): offline renders and a freshly loaded plugin play
    // the sound as it sounds once loaded. Only when nothing is playing (the fade-in is what keeps toggles click-free).
    void settle (const Patch& p) noexcept
    {
        drive.settle (p); squash.settle (p); modFx.settle (p); granular.settle (p); dimension.settle (p);
        delay.settle (p); reverb.settle (p); pump.settle (p);
    }

    int latencySamples() const { return drive.latencySamples(); }
    double delaySamples() const { return drive.delaySamples(); }

    // left/right must hold at least n samples; n must not exceed the prepared block size.
    void process (float* left, float* right, int n, const Patch& p, const Transport& t) noexcept
    {
        drive.process (left, right, n, p);
        squash.process (left, right, n, p);
        if (engineVersion (p) >= 2)
            monoBass.process (left, right, n, p.on (P::OutMonoBass));
        modFx.process (left, right, n, p);
        granular.process (left, right, n, p);
        dimension.process (left, right, n, p);
        delay.process (left, right, n, p, t);
        reverb.process (left, right, n, p);
        pump.process (left, right, n, p, t);
        output.process (left, right, n, p);
    }

private:
    Drive drive;
    ModFx modFx;
    GranularFx granular;
    Dimension dimension;                     // SQ-09
    Delay delay;
    Reverb reverb;
    Pump pump;
    Squash squash;
    Output output;
    MonoBassStage monoBass;                  // engine 2 (engine 1: Output's side high-pass)
};

} // namespace vf
