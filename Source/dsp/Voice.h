#pragma once

#include "Envelope.h"
#include "Filter.h"
#include "Oscillator.h"
#include "SampleLayer.h"
#include "Transient.h"
#include "../params/Patch.h"
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <memory>

namespace vf
{

// MPE (PF-045, SPEC 13.2): the latest expression on each member channel (index = MIDI channel - 1). A voice started on a
// member channel plays its channel's bend, pressure and slide (CC 74).
struct MpeChannels
{
    std::array<float, 16> bend {};       // -1..1 (times bendRange)
    std::array<float, 16> pressure {};   // 0..1
    std::array<float, 16> timbre {};     // 0..1, 0.5 = centre (no change)
    float bendRange = 48.0f;             // semitones
    void reset() noexcept { bend.fill (0.0f); pressure.fill (0.0f); timbre.fill (0.5f); }
};

// Shared per-chunk context supplied by the engine.
struct VoiceContext
{
    const Patch* patch = nullptr;
    const SampleData* sample = nullptr;
    float lfo1 = 0.0f, lfo2 = 0.0f;
    float modWheel = 0.0f, aftertouch = 0.0f;
    float bendSemis = 0.0f;
    int oversample = 2;                  // SQ-11: 1 (Draft), 2 (Standard) or 4 (HQ) for notes starting now
    bool alignTo4x = false;              // SQ-11b: Standard below 88.2 kHz - a 2x note waits to line up with 4x ones
    const MpeChannels* mpe = nullptr;    // PF-045: per-channel expression, null when MPE is off
    bool stackUnison = false;            // A2: Unison Stack x2 granted for a note starting now (the engine's voice budget)
};

// A2 (engine 5): a smoothed random walk in -1..1, a new target every `minLength`..3 x `minLength` s (cosine glide),
// seeded per note.
struct DriftWalk
{
    float from = 0.0f, to = 0.0f, t = 0.0f, length = 1.0f, minLength = 0.4f;

    void start (FastRandom& r, float shortest = 0.4f) noexcept
    {
        minLength = shortest;
        from = r.bipolar();
        to = r.bipolar();
        length = minLength * (1.0f + 2.0f * r.uniform());
        t = r.uniform() * length;
    }
    float value() const noexcept
    {
        const float x = t / length;
        return from + (to - from) * (0.5f - 0.5f * std::cos (x * 3.14159265f));
    }
    void advance (float seconds, FastRandom& r) noexcept
    {
        t += seconds;
        if (t >= length)                 // a chunk is a few ms and a segment at least 0.2 s: at most one step
        {
            t = std::fmod (t - length, minLength);
            from = to;
            to = r.bipolar();
            length = minLength * (1.0f + 2.0f * r.uniform());
        }
    }
};

class Voice
{
public:
    static constexpr int kChunk = 32;

    // An oversampler's real delay through up and down, in host samples, measured on a 1 kHz tone (SQ-11b): 3 at 2x and 4
    // at 4x from 44.1 to 96 kHz (JUCE reports 3.14 and 4.43; 5 at 4x at 192 kHz). The amp envelope waits that long.
    // Allocates; prepare time only. Leaves the oversampler reset.
    static int measuredDelay (juce::dsp::Oversampling<float>& os, double sampleRate, int chunk);

    void prepare (double sr);            // allocates (filter comb lines): never on the audio thread

    // Starts the voice. glideFromNote < 0 means no glide.
    void start (int note, float velocity, float glideFromNote, uint64_t order, const VoiceContext& ctx, uint32_t seed) noexcept;
    // Mono/legato: move to a new note. retrigger restarts envelopes from their current level.
    void changeNote (int note, float velocity, bool retrigger, const VoiceContext& ctx) noexcept;
    void release() noexcept;
    // Smooth fade to silence (SQ-05): 2 ms on a voice steal, 5 ms on transport stop.
    void kill (float fadeMs = 2.0f) noexcept;
    void hardStop() noexcept;

    // Adds up to kChunk samples into left/right.
    void render (float* left, float* right, int n, const VoiceContext& ctx) noexcept;

    bool isActive() const noexcept   { return active; }
    bool isReleased() const noexcept { return released; }
    bool isKilling() const noexcept  { return ampEnv.isKilling(); }
    int getNote() const noexcept     { return note; }
    // MPE (PF-045): the member channel the note plays on (1..15 = MIDI channel 2..16), 0 for none.
    void setChannel (int memberChannel) noexcept { channel = memberChannel; }
    // SQ-10 review I2: notes started on the same sample as this one (its transient plays at their group's gain).
    void setStartInstant (uint64_t i) noexcept { startInstant = i; }
    uint64_t getStartInstant() const noexcept { return startInstant; }
    void setTransientGroup (int k) noexcept { transient.setGroupSize (k); }
    int getChannel() const noexcept  { return channel; }
    uint64_t getOrder() const noexcept { return order; }
    // A2: the voice's slot (its analog "voice card": fixed offsets scaled by Voice Variance) and the oscillator voices
    // it runs (unison x stack, A + B), which the engine's unison budget counts.
    void setSlot (int index) noexcept;
    int oscVoices() const noexcept { return active ? oscVoiceCount : 0; }
    float getLevel() const noexcept  { return ampEnv.value(); }

    bool sustained = false;          // note-off deferred by the sustain pedal

private:
    void updateEnvelopes (const Patch& p) noexcept;

    double sampleRate = 44100.0;
    bool active = false, released = false;
    int note = 60;
    int channel = 0;
    uint64_t startInstant = 0;
    float velocity = 1.0f;
    uint64_t order = 0;
    float randomValue = 0.0f;

    double currentPitch = 60.0, targetPitch = 60.0;
    float penvLevel = 0.0f;
    double subPhase = 0.0, lastSubInc = -1.0;
    float lastGainL = -1.0f, lastGainR = -1.0f;

    Oscillator oscA, oscB;
    // SQ-11 (and SQ-02's FM / sync): the voice's non-linear block - filter and drive - runs at `oversample` x the host
    // rate (1, 2 or 4, fixed for the note), between JUCE's polyphase IIR half-band filters (allocated in prepare). An
    // FM or hard-sync oscillator pair renders at that rate too (its partials cannot be band-limited by a table); the
    // other sources are band-limited and render at the host rate, then go up with the rest.
    int oversample = 1;
    bool pairOversampled = false;
    std::unique_ptr<juce::dsp::Oversampling<float>> up2, up4;
    // The amp envelope waits for the oversampled audio (its half-band filters delay it 3 / 4 samples at 2x / 4x):
    // otherwise it runs ahead and an attack clicks (review 2026-10-07 I2).
    int latency2 = 0, latency4 = 0, envDelay = 0, envPos = 0;
    // SQ-11b: at Standard some notes run at 4x and others at 2x; a 2x note waits latency4 - latency2 samples more so all
    // of them reach the output together (and the host is told one latency).
    int alignDelay = 0, alignPos = 0;
    std::array<float, 8> alignL {}, alignR {};
    int smpPos = 0;                                  // the direct sample route's delay line (envDelay samples)
    std::array<float, 8> smpLineL {}, smpLineR {};
    std::array<float, 8> envLine {};
    SampleLayer sampleLayer;
    TransientLayer transient;        // SQ-10
    VoiceFilter filter, filter2;
    bool filter2Active = false;
    Envelope ampEnv, filtEnv, modEnv;
    Envelope smpEnv;                 // gate for the Direct sample route (own release, no ADSR shaping)
    FastRandom rng;

    float pink[7] {};
    float pinkPole[5] {}, pinkGain[5] {}, pinkDensity = 1.0f;   // from the sample rate (prepare)
    float crackle = 0.0f, crackleDecay = 0.86f;

    float lastALevel = 0.0f, lastBLevel = 0.0f, lastSmpLevel = 0.0f, lastSub = 0.0f, lastNoise = 0.0f;

    // A2 analog life (engine 5, fixed at note start). Drift: random walks seeded per note; variance: this slot's fixed
    // offsets (its "voice card"); warmth: asymmetric soft saturation before the filter, at the filter's rate.
    bool analog = false, stacked = false;
    float driftAmt = 0.0f, varAmt = 0.0f, envScale = 1.0f;
    int oscVoiceCount = 0;
    FastRandom analogRng;
    DriftWalk pitchWalk, cutoffWalk;
    std::array<DriftWalk, Oscillator::kMaxVoices> walkA, walkB;
    std::array<float, Oscillator::kMaxVoices> centsA {}, centsB {};
    float slotPitch = 0.0f, slotCutoff = 0.0f, slotEnv = 0.0f;              // -1..1 per slot
    std::array<float, Oscillator::kMaxVoices> slotUnisonA {}, slotUnisonB {};
    float dcInL = 0.0f, dcOutL = 0.0f, dcInR = 0.0f, dcOutR = 0.0f;         // the warmth stage's DC blocker

    float bufL[kChunk] {}, bufR[kChunk] {};
    float oscL[4 * kChunk] {}, oscR[4 * kChunk] {}, sync[4 * kChunk] {}, pm[4 * kChunk] {}, monoB[4 * kChunk] {};   // at the oscillators' rate
    float smpL[kChunk] {}, smpR[kChunk] {};
    float parL[4 * kChunk] {}, parR[4 * kChunk] {};          // filter 2 in parallel, at the voice's rate
};

} // namespace vf
