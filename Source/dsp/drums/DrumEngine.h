#pragma once

#include "DrumVoice.h"

namespace vf::drums
{

// The drum voices (SPEC 10): a pre-allocated pool separate from the synth's 16 voices. A new hit
// takes a free voice or steals the oldest; a row's previous hit is choked (drum machines are
// monophonic per row) and the closed hat chokes the open hat. Audio thread, no allocation.
class DrumEngine
{
public:
    static constexpr int kVoices = 16;

    void prepare (double sampleRate) noexcept;
    void reset() noexcept;                                    // hard clear

    void setKit (const KitParams& k) noexcept { kit = k; }
    const KitParams& getKit() const noexcept { return kit; }

    // Starts a hit now (the next render() plays it from its first sample).
    void trigger (Row row, float velocity) noexcept;
    // Adds the drums into left / right (right may be null: mono).
    void render (float* left, float* right, int n) noexcept;
    // Transport stop: every hit fades out over `ms`.
    void fadeAll (float ms = 5.0f) noexcept;

    int activeVoices() const noexcept;

private:
    double sampleRate = 44100.0;
    KitParams kit;
    std::array<DrumVoice, kVoices> voices;
    uint64_t counter = 0;
    uint32_t seed = 0x2545f491u;
};

} // namespace vf::drums
