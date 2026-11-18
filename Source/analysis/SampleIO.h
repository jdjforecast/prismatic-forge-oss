#pragma once

#include "../dsp/SampleData.h"
#include <juce_audio_formats/juce_audio_formats.h>

namespace vf::sampleio
{

constexpr double kMaxSeconds = 20.0;        // longer files are truncated (sampler / granular source); a set's
                                            // FLAC is saved again uncut, so raising this lengthens such sets
constexpr double kMaxStoredRate = 48000.0;  // higher rates are resampled before embedding

juce::String wildcard();                    // "*.wav;*.aif;..." for file choosers
bool isSupported (const juce::File& file);

// Decodes an audio file (WAV, AIFF, FLAC, Ogg, MP3/M4A via Core Audio), keeps at most two
// channels and kMaxSeconds, and normalises the peak to -1 dBFS. Any thread except audio.
SampleDataPtr load (const juce::File& file, juce::String& error);

// Wraps an in-memory buffer (drag-out capture, tests) the same way load() treats files.
SampleDataPtr fromBuffer (juce::AudioBuffer<float> buffer, double sampleRate, const juce::String& name,
                          const juce::File& file = {});

// Lossless round trip used to embed the sample in the plugin state (24-bit FLAC). decodeFlac keeps the bytes in
// embeddedFlac: encoding its floats again is not bit-exact (the loudest samples lose 1 LSB), so save those instead.
juce::MemoryBlock encodeFlac (const SampleData& sample);
SampleDataPtr decodeFlac (const juce::MemoryBlock& flac, const juce::String& name, const juce::File& file);

} // namespace vf::sampleio
