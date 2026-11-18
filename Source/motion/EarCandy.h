#pragma once

#include "../ai/SoundIntent.h"
#include "../params/Patch.h"
#include "../dsp/SampleData.h"
#include "../theory/Theory.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <atomic>
#include <memory>

namespace vf::earcandy
{

enum class Type { Riser, Downlifter, Impact, ReverseSwell, Stutter, TapeStop, ShimmerCloud, NoiseSweep, Count };
constexpr int kNumTypes = (int) Type::Count;

const char* name (Type t);
const char* description (Type t);
int defaultBars (Type t);

struct Request
{
    Type type = Type::Riser;
    int bars = 2;
    double bpm = 120.0;
    double sampleRate = 48000.0;
    Patch patch = Patch::defaults();      // the current sound, macros as set (used by the tonal types)
    std::shared_ptr<const SampleData> sample;   // the sample layer, if the sound uses one
    int key = 9;
    theory::Scale scale = theory::Scale::Minor;
    uint32_t seed = 1;
    std::shared_ptr<std::atomic<bool>> cancel;   // set it to stop a render early (plugin closing)
};

// Renders offline with the current patch, key and tempo (worker thread). Stereo, peak <= -1 dBFS.
// Length = bars at the tempo (impacts and swells add their natural tail / lead-in inside that).
juce::AudioBuffer<float> render (const Request& request);

// 24-bit WAV in Music/VibeForge/Renders with a unique name (never overwritten); returns the file.
juce::File writeWav (const juce::AudioBuffer<float>& audio, double sampleRate, const juce::String& name, const juce::File& folder = {});
juce::File rendersDir();

// Smart suggestions: ear candy and motion scenes that fit the genre and the section.
struct Suggestion
{
    juce::String title, why;
    bool isScene = false;
    int scene = -1;                 // motion::Scene when isScene
    Type type = Type::Riser;
    int bars = 2;
};
enum class Section { Intro, Build, Drop, Breakdown, Outro, Any };
std::vector<Suggestion> suggest (Genre genre, Section section, int count = 5);

} // namespace vf::earcandy
