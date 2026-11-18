#pragma once

namespace vf
{

// Host timing info for one block. When the host transport is stopped the processor
// keeps a free-running ppq clock so tempo-synced features still move.
struct Transport
{
    double sampleRate = 44100.0;
    double bpm = 120.0;
    double ppqAtStart = 0.0;     // quarter notes at the first sample of the block
    bool playing = false;
    int timeSigNum = 4;
    int timeSigDen = 4;

    double samplesPerBeat() const noexcept { return sampleRate * 60.0 / bpm; }
    double ppqAt (int sampleOffset) const noexcept { return ppqAtStart + sampleOffset / samplesPerBeat(); }
    double beatsPerBar() const noexcept { return timeSigNum * 4.0 / timeSigDen; }
};

} // namespace vf
