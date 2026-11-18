#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <memory>

namespace vf
{

// Immutable once published to the audio thread. Created and destroyed off the audio thread;
// the processor keeps old instances alive for a grace period (deferred deletion).
struct SampleData
{
    juce::AudioBuffer<float> buffer;   // 1 or 2 channels
    double sampleRate = 44100.0;
    juce::String name;
    juce::File file;
    // The embedded FLAC a restored set held (decodeFlac), saved again as is: re-encoding the decoded floats moved the
    // loudest samples by 1 LSB per save (FIX-01). Empty for a sample made any other way; a changed sample is a new one.
    juce::MemoryBlock embeddedFlac;

    // Not copyable: an edit made on a copy of a restored sample would still save the unedited FLAC.
    SampleData() = default;
    SampleData (const SampleData&) = delete;
    SampleData& operator= (const SampleData&) = delete;
    SampleData (SampleData&&) = default;
    SampleData& operator= (SampleData&&) = default;

    int length() const noexcept { return buffer.getNumSamples(); }
    int channels() const noexcept { return buffer.getNumChannels(); }

    // Linear-interpolated read, pos in samples. Out-of-range returns 0.
    inline float read (int ch, double pos) const noexcept
    {
        const int n = buffer.getNumSamples();
        if (pos < 0.0 || pos >= (double) (n - 1))
            return 0.0f;
        const int i = (int) pos;
        const float t = (float) (pos - i);
        const float* d = buffer.getReadPointer (ch < buffer.getNumChannels() ? ch : 0);
        return d[i] + t * (d[i + 1] - d[i]);
    }
};

using SampleDataPtr = std::shared_ptr<const SampleData>;

} // namespace vf
