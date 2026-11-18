#pragma once

#include "Pattern.h"
#include "../core/UiBridge.h"
#include "../dsp/Transport.h"
#include <atomic>
#include <limits>

namespace vf
{

// Steps the drum lane on the host clock (audio thread, no allocation): kit hits for the built-in
// player and General MIDI drum notes for the plugin's MIDI out. Same swing as the other lanes.
class DrumMachine
{
public:
    struct Hit { int sample = 0; uint8_t voice = 0; uint8_t velocity = 0; };

    void prepare (double sampleRate) noexcept;
    void reset() noexcept;

    // running: the transport plays, or the Vibe lanes are sounding (keys held / a Jam chord).
    // Kit hits land in hits(); MIDI notes are added to midiOut (sample-ordered).
    void process (const vibe::DrumLane& lane, float swing, const Transport& t, int numSamples, bool running,
                  EventList& midiOut, const vibe::Groove& groove = {}, uint32_t seed = 1,
                  const vibe::Feel& feel = {}) noexcept;   // groove: PF-052; feel and rolls: PF-062

    int numHits() const noexcept { return hitCount; }
    const Hit& hit (int i) const noexcept { return hits[(size_t) i]; }
    // Every hit of this block whatever the lane plays through (kit, MIDI out or both), in time order: Capture records
    // them (SEQ-4: "Capture: Selected lane" with Drums).
    int numPlayed() const noexcept { return playedCount; }
    const Hit& played (int i) const noexcept { return playedHits[(size_t) i]; }

    std::atomic<int> currentStep { -1 };      // UI playhead

    static double stepBeats (const vibe::DrumLane& lane) noexcept;

private:
    struct Off { int64_t due = 0; uint8_t note = 0; uint8_t channel = 10; };
    void flushOffs (EventList& midiOut, int numSamples, bool all) noexcept;

    double sampleRate = 44100.0;
    double lastPpq = -1.0e12, expectedPpq = -1.0;
    std::array<double, vibe::kDrumVoices> lastRollPpq { -1.0e12, -1.0e12, -1.0e12, -1.0e12, -1.0e12, -1.0e12 };   // per voice
    std::array<double, vibe::kDrumVoices> lastLinePpq { -1.0e12, -1.0e12, -1.0e12, -1.0e12, -1.0e12, -1.0e12 };   // per row
    int64_t sampleClock = 0, nextBlockSample = -1;
    bool wasRunning = false;
    std::array<Hit, 128> hits {};
    int hitCount = 0;
    std::array<Hit, 128> playedHits {};
    int playedCount = 0;
    std::array<Off, 64> offs {};
    int numOffs = 0;
};

} // namespace vf
