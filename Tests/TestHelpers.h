#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <atomic>
#include <cmath>
#include <vector>

#include "dsp/SynthEngine.h"
#include "dsp/fx/FxChain.h"
#include "params/Macros.h"

// The C++ standard fixes what std::mt19937 returns, but not how std::normal_distribution and
// std::uniform_int_distribution use it. libstdc++ (Linux) and libc++ (macOS) differ, so one seed makes a slightly
// different sound on each. The limits that were measured on macOS and are too tight for the Linux sounds have a Linux
// value next to them. Define this as 1 to test with libstdc++'s draws on another system.
#ifndef VF_LINUX_RANDOM
 #if JUCE_LINUX
  #define VF_LINUX_RANDOM 1
 #else
  #define VF_LINUX_RANDOM 0
 #endif
#endif

namespace vftest
{

// Allocation counter (global operator new is replaced in AllocCounter.cpp).
extern std::atomic<bool> countAllocations;
extern std::atomic<long> allocationCount;

struct ScopedAllocCount
{
    ScopedAllocCount()  { allocationCount = 0; countAllocations = true; }
    ~ScopedAllocCount() { countAllocations = false; }
    long count() const  { return allocationCount.load(); }
};

struct Stereo
{
    std::vector<float> l, r;
    explicit Stereo (int n = 0) : l ((size_t) n, 0.0f), r ((size_t) n, 0.0f) {}
    int size() const { return (int) l.size(); }

    float peak() const
    {
        float p = 0.0f;
        for (size_t i = 0; i < l.size(); ++i)
            p = std::max (p, std::max (std::abs (l[i]), std::abs (r[i])));
        return p;
    }

    bool finite() const
    {
        for (size_t i = 0; i < l.size(); ++i)
            if (! std::isfinite (l[i]) || ! std::isfinite (r[i]))
                return false;
        return true;
    }

    float rms (int from = 0, int to = -1) const
    {
        if (to < 0) to = size();
        double s = 0.0;
        for (int i = from; i < to; ++i)
            s += (double) l[(size_t) i] * l[(size_t) i] + (double) r[(size_t) i] * r[(size_t) i];
        return (float) std::sqrt (s / std::max (1, 2 * (to - from)));
    }
};

inline vf::Transport makeTransport (double sr = 48000.0, double bpm = 120.0)
{
    vf::Transport t;
    t.sampleRate = sr;
    t.bpm = bpm;
    t.playing = true;
    t.ppqAtStart = 0.0;
    return t;
}

// Renders the engine (no FX) for `seconds`, with a note held for `holdSeconds`.
inline Stereo renderNote (const vf::Patch& patch, int note, double holdSeconds, double seconds,
                          double sr = 48000.0, int block = 256)
{
    vf::SynthEngine engine;
    engine.prepare (sr, block);
    const int total = (int) (seconds * sr);
    const int holdSamples = (int) (holdSeconds * sr);
    Stereo out (total);
    auto t = makeTransport (sr);

    engine.noteOn (note, 0.9f, patch);
    bool released = false;
    for (int pos = 0; pos < total; pos += block)
    {
        const int n = std::min (block, total - pos);
        if (! released && pos >= holdSamples)
        {
            engine.noteOff (note, patch);
            released = true;
        }
        t.ppqAtStart = pos / t.samplesPerBeat();
        engine.render (out.l.data() + pos, out.r.data() + pos, n, patch, t);
    }
    return out;
}

// Deterministic "random" patch within parameter ranges (used for fuzzing).
inline vf::Patch randomPatch (juce::Random& rng)
{
    vf::Patch p = vf::Patch::defaults();
    for (const auto& s : vf::paramTable())
    {
        if (s.scope == vf::Scope::Session || s.scope == vf::Scope::Performance)
            continue;
        p[s.index] = s.denormalise (rng.nextFloat());
    }
    // keep fuzzing fast & audible
    p[vf::P::AmpA] = 0.002f;
    p[vf::P::AmpR] = 0.1f;
    p[vf::P::MasterGain] = -6.0f;
    p.clampAll();
    return p;
}

} // namespace vftest
