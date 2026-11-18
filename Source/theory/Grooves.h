#pragma once

#include <juce_core/juce_core.h>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <vector>

namespace vf::vibe
{

// A groove (SPEC 11.3, `grooves/*.json`): a feel laid over every sequencer lane and the drum lane - per 16th of the
// bar, a velocity scale, a micro-timing offset and a probability, plus a swing for the Swing control (PF-052). Plain
// data: it is copied into the Sequencer for the audio thread.
constexpr int kGrooveSteps = 64;

// Defaulted == compares the floats exactly: the UI asks "is this the same groove", not "is it close".
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"
struct Groove
{
    int length = 0;                                       // 16ths it spans before repeating; 0 = no groove
    float swing = -1.0f;                                  // for the Swing control, 0 (50 %) .. 1 (75 %); -1 = none
    std::array<float, kGrooveSteps> velocity {}, offsetMs {}, probability {};

    Groove() { velocity.fill (1.0f); probability.fill (1.0f); }
    bool active() const noexcept { return length > 0; }
    bool operator== (const Groove&) const = default;
};
#pragma clang diagnostic pop

struct GrooveFile
{
    juce::String id, name;
    Groove groove;
};

// Parses and validates a groove (SPEC 11.3 / 11.4): schemaVersion 1, a grooveId, steps with index 0..63, velocity 0..1,
// microTimingMs -25..25, probability 0..1, swingPercent 50..75. Invalid: nullopt and the reason. The groove spans 16, 32,
// 48 or 64 16ths (whole bars), whichever holds its last step.
std::optional<GrooveFile> parseGroove (const juce::String& json, juce::String* error = nullptr);

// The groove as a groove file: every step of its length (so parseGroove reads the same length back), offsets to 0.01 ms.
juce::String grooveToJson (const GrooveFile& file);

// Built-in grooves (Resources/grooves/groove_NN_<id>.json, compiled in), in file order.
const std::vector<GrooveFile>& builtInGrooves();
int findBuiltInGroove (const juce::String& id);        // index into builtInGrooves(), -1 if none

// Every groove: the built-in ones (same indices), then the ones from expansion packs (F-02, packs::current()). An
// index stays valid for the session; the set stores grooves by id.
const std::vector<GrooveFile>& grooves();
int findGroove (const juce::String& id);               // index into grooves(), -1 if none

// Audio thread. The groove of the step that starts at `stepTime` (beats): its 16th of the bar picks the groove step.
struct GrooveStep
{
    float velocity = 1.0f, probability = 1.0f;
    double offsetBeats = 0.0;                             // micro-timing, at most 45 % of a step either way
};
GrooveStep grooveAt (const Groove& groove, double stepTime, double stepBeats, double bpm) noexcept;

// Whether a step plays under the groove's probability: deterministic per (step, lane, seed), so a loop repeats.
bool groovePlays (float probability, int64_t step, uint32_t lane, uint32_t seed) noexcept;

// Human feel (PF-062): the sequencer pushed (shiftMs < 0) or laid back, plus a timing jitter of up to +-12 ms and a
// velocity jitter of up to +-30 % at 1. Deterministic per (step, lane, seed), so a loop repeats.
struct Feel
{
    float strumMs = 0.0f, velocityJitter = 0.0f, timingJitter = 0.0f, shiftMs = 0.0f;
    bool active() const noexcept { return strumMs > 0.0f || velocityJitter > 0.0f || timingJitter > 0.0f || std::abs (shiftMs) > 1.0e-6f; }
};
double feelOffsetBeats (const Feel& feel, int64_t step, uint32_t lane, uint32_t seed, double bpm) noexcept;
float feelVelocity (const Feel& feel, int64_t step, uint32_t lane, uint32_t seed) noexcept;

// A step's whole timing offset (groove + feel), held within 45 % of the step so steps never change places.
double stepOffsetBeats (const Groove& groove, const Feel& feel, int64_t step, double stepBeats, uint32_t lane, uint32_t seed,
                        double bpm) noexcept;

} // namespace vf::vibe
