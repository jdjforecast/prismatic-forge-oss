#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include <array>
#include <vector>

namespace vf
{

constexpr int kMelBands = 40;
constexpr int kMfcc = 13;
constexpr int kHarmonics = 16;

// Perceptual / structural description of a short sound, computed at a fixed analysis rate.
struct AudioFeatures
{
    double sampleRate = 24000.0;
    float duration = 0.0f;                  // seconds of non-silent audio analysed
    float trimStart = 0.0f;                 // where that audio starts in the input (leading silence cut)

    // Pitch
    float f0 = 0.0f;                        // Hz (0 = unpitched)
    float pitchConfidence = 0.0f;           // 0..1 (YIN)
    float midiNote = 60.0f;                 // fractional
    float f0SlopeStart = 0.0f;              // semitones between onset and steady part (808 drop > 0)
    bool polyphonic = false;                // several unrelated pitches (chords, phrases)

    // Envelope (normalised to peak)
    std::vector<float> envelope;            // RMS per hop
    float attack = 0.01f, decay = 0.2f, sustain = 0.7f, release = 0.2f;

    // Spectrum
    std::vector<float> centroid;            // Hz per frame
    float centroidMean = 1000.0f;
    float rolloff = 5000.0f;                // Hz (85 % energy)
    float flatness = 0.0f;                  // 0 tonal .. 1 noise
    std::array<float, kHarmonics> harmonics {};   // relative to the strongest (steady part)
    float oddEvenRatio = 1.0f;              // odd / even harmonic energy
    float inharmonicity = 0.0f;             // energy between harmonics (0..1)
    float beating = 0.0f;                   // amplitude modulation depth (unison / chorus hint)
    std::vector<std::array<float, kMelBands>> mel;   // log-mel frames
    std::array<float, kMfcc> mfccMean {}, mfccStd {};

    // Stereo & structure
    float width = 0.0f;                     // side / mid energy (computed before the mono mix)
    std::vector<float> onsets;              // seconds
    std::array<float, 12> chroma {};        // pitch-class energy (for chords / phrases)

    // The notes (with octave) played between onsets: phrases and chords are re-rendered with these,
    // so a bass line is matched in its own register, not as a chord around middle C.
    struct Segment { float start = 0.0f, end = 0.0f; std::array<int, 4> notes {}; int count = 0; };
    std::vector<Segment> segments;

    float hopSeconds() const noexcept { return 256.0f / (float) sampleRate; }
};

namespace features
{
    constexpr double kAnalysisRate = 24000.0;
    constexpr int kFft = 1024;
    constexpr int kHop = 256;

    // Resamples to the analysis rate, trims leading silence, keeps at most maxSeconds.
    // Stereo width is measured before the mono mix. withNotes: also find the notes of every segment
    // (the matcher's target; skipped for the thousands of candidate renders). Worker thread only.
    AudioFeatures analyse (const juce::AudioBuffer<float>& audio, double sampleRate, double maxSeconds = 2.0, bool withNotes = false);

    // YIN on a mono segment; returns f0 (0 if none) and confidence.
    std::pair<float, float> yin (const float* x, int n, double sampleRate, float minHz = 30.0f, float maxHz = 2000.0f);
    // Checks a YIN pitch against the harmonic spectrum: returns the octave up when the energy sits only
    // on even multiples (a sub-oscillator under the note), and 0 for a chord's common period when
    // rejectMissingFundamental (no energy at the first three harmonics).
    float refinePitch (const float* x, int n, double sampleRate, float f0, bool rejectMissingFundamental);

    // Distances used by the matcher.
    float pitchedDistance (const AudioFeatures& target, const AudioFeatures& candidate);
    float timbreDistance (const AudioFeatures& target, const AudioFeatures& candidate);

    // Mono resampling helper (linear-phase Lagrange); returns a buffer at newRate.
    juce::AudioBuffer<float> resample (const juce::AudioBuffer<float>& in, double inRate, double newRate);
}

} // namespace vf
