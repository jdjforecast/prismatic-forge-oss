#pragma once

#include "../dsp/Transport.h"
#include "../params/Patch.h"
#include <array>
#include <atomic>

namespace vf
{

// Motion scenes: Build, Drop, Breakdown, Fill, Tape Stop, Wash Out. A scene fires when its pad
// parameter changes value (either way, so toggle-mode controller pads fire on every press) or when
// fire() is called; it starts on the next bar line, follows the host PPQ for its length and then hands
// the sound back unchanged. Each scene is a set of lanes (target, curve, depth) applied on the audio
// thread; Motion Amount scales every lane. "Print" only decides whether hits go through the parameter
// (recorded by Live as trigger automation) - the scene itself always plays the same way.
namespace motion
{
    enum class Scene { Build, Drop, Breakdown, Fill, TapeStop, WashOut, Count };
    constexpr int kNumScenes = (int) Scene::Count;

    enum class Curve { Ramp, Exp, SCurve, Step, LateRamp, Wobble, Decay };

    // A lane moves one parameter by `depth` (in normalised 0..1 units) along a curve, or drives an
    // internal target (engine pitch / output gain) when param == P::Count.
    enum class Internal { None, PitchSemis, GainDb };
    struct Lane
    {
        P param = P::Count;
        Curve curve = Curve::Ramp;
        float depth = 0.0f;                 // normalised offset (or semitones / dB for internal targets)
        Internal internal = Internal::None;
        P forceOn = P::Count;               // an effect switch to hold on while the scene runs
    };

    struct SceneDef
    {
        const char* name;
        const char* description;
        std::array<Lane, 8> lanes;
        int numLanes;
        float fixedBeats;                   // > 0: ignores the Scene Length parameter (Drop = 1 bar)
        float releaseBeats = 0.0f;          // after the scene: fade back over this long (0 = snap back on the bar)
    };

    const SceneDef& definition (Scene s) noexcept;
    float curveValue (Curve c, float t, double beatInScene) noexcept;   // t = 0..1 progress
    P triggerParam (Scene s) noexcept;
    double lengthBeats (int lengthChoice) noexcept;                     // "1 bar" .. "16 bars" -> beats (4/4)
}

class MotionEngine
{
public:
    enum class State : int { Idle, Armed, Running };

    struct SceneStatus
    {
        std::atomic<int> state { 0 };
        std::atomic<double> startPpq { 0.0 }, lengthBeats { 0.0 };
        std::atomic<uint32_t> fires { 0 };                   // hits so far (UI flash, tests)
    };

    // Once per block: reads the scene pads (a rising edge fires: recorded Print hits are short pulses,
    // so loop wraps, playback start and export never add scenes) and advances the scene states.
    void beginBlock (const Patch& target, const Transport& t, int numSamples) noexcept;

    // Fires a scene without touching its parameter (any thread; nothing is recorded by the host).
    void fire (motion::Scene s) noexcept { requests[(size_t) s].fetch_add (1, std::memory_order_release); }
    // After a state / preset restore: take the pad values as they are, without firing.
    void resync() noexcept { resyncRequested.store (true, std::memory_order_release); }

    // Per sub-block: applies the running scenes' offsets to the effective patch.
    // macroLanes = true: only lanes on macros (applied before the macros are expanded);
    // false: every other lane (applied to the effective patch).
    void apply (Patch& patch, const Patch& target, double ppq, bool macroLanes) noexcept;

    float pitchSemis() const noexcept { return internalPitch; }
    float gainLinear() const noexcept { return internalGain; }
    void reset() noexcept;

    // Lane values for a scene at a position.
    static float laneOffset (const motion::Lane& lane, motion::Scene s, double ppq, double startPpq, double lengthBeats, float amount,
                             double releaseBeats = 0.0) noexcept;

    std::array<SceneStatus, motion::kNumScenes> status;     // read by the UI

    // Two hits closer than this are one hit.
    static constexpr double kDebounceSeconds = 0.25;
    // A hit this soon after a bar line starts the scene in that bar, not the next one (a hit on the
    // downbeat that reaches the host a little late still lands where it was played).
    static constexpr double kLateGraceBeats = 0.25;
    // Length of a printed hit (0 -> 1 -> 0) in the host's automation.
    static constexpr double kPulseSeconds = 0.12;

private:
    std::array<float, motion::kNumScenes> lastValue { -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f };
    std::array<double, motion::kNumScenes> lastFire { -1.0e9, -1.0e9, -1.0e9, -1.0e9, -1.0e9, -1.0e9 };
    std::array<std::atomic<uint32_t>, motion::kNumScenes> requests {};
    std::array<uint32_t, motion::kNumScenes> seenRequests {};
    std::atomic<bool> resyncRequested { false };
    double clockSeconds = 0.0;
    std::array<State, motion::kNumScenes> state {};
    std::array<double, motion::kNumScenes> startPpq {}, length {}, release {};
    float internalPitch = 0.0f, internalGain = 1.0f;
};

} // namespace vf
