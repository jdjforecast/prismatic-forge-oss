#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <vector>

// Model input features (C1): a log-mel spectrogram, computed the same way by the data engine (VibeForgeDataset, which
// streams training examples to tools/ml) and by the plug-in before it asks ModelHost for a prediction, so a model sees at
// run time exactly what it was trained on. Worker threads only (allocates).
namespace vf::ml
{

struct MelSpec
{
    double sampleRate = 16000.0;
    int fftSize = 512;                // 32 ms
    int hop = 160;                    // 10 ms
    int bins = 64;
    float minHz = 30.0f, maxHz = 8000.0f;
};

// Frames for `samples` samples: one per hop, the last one zero-padded.
int melFrames (int samples, const MelSpec& spec = {});

// Mono samples at spec.sampleRate -> natural-log mel power, [bins][frames] row-major (bin-major: a model reads it as a
// 1 x bins x frames image). Hann window; HTK mel scale with triangular filters of unit height; log (power + 1e-10).
std::vector<float> logMel (const float* samples, int count, const MelSpec& spec = {});

// The stereo render folded to mono (the average of the channels).
std::vector<float> monoOf (const juce::AudioBuffer<float>& buffer);

// C2 sound -> patch input: the first 2 s at 32 kHz (zero-padded), log-mel of the mid and of the side channel (96 bins,
// 30 Hz - 15 kHz, FFT 1024, hop 320): [2][96][200], mid first.
MelSpec soundToPatchSpec();
constexpr int kSoundToPatchFrames = 200;
std::vector<float> soundToPatchFeatures (const juce::AudioBuffer<float>& audio, double sampleRate);

} // namespace vf::ml
