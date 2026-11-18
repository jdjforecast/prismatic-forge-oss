#pragma once

#include "Lfo.h"
#include "Transport.h"
#include "Voice.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <array>

namespace vf
{

// Polyphonic engine: voice allocation (poly/mono/legato + glide), sustain pedal, global LFOs,
// MIDI controllers. Renders from a Patch only, so it is used both live and offline.
class SynthEngine
{
public:
    static constexpr int kMaxVoices = 16;   // audible voices
    static constexpr int kVoicePool = 32;   // extra slots let stolen voices fade out (idle voices cost nothing)

    void prepare (double sampleRate, int maxBlockSize);
    void reset() noexcept;                  // silence everything immediately

    void setSample (const SampleData* s) noexcept { sample = s; }
    void setMotionPitch (float semis) noexcept { motionSemis = semis; }   // motion scenes (tape stop)
    // At most this many audible voices (SEQ-2: a lane's part plays fewer than the main sound's 16).
    void setVoiceLimit (int n) noexcept { voiceLimit = n < 1 ? 1 : (n > kMaxVoices ? kMaxVoices : n); }
    // The host is rendering offline (SQ-11): notes starting now use HQ when the patch's HQ Offline is on.
    void setOffline (bool isOffline) noexcept { offline = isOffline; }

    // Renders one block (clears the buffer first). MIDI timestamps are respected sample-accurately.
    void process (juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi, const Patch& patch, const Transport& transport) noexcept;

    // Direct control (offline rendering / tests). Call render() afterwards. memberChannel (MPE, PF-045): 1..15 for MIDI
    // channels 2..16 with MPE on (the note plays its channel's expression and its note-off must come on it), else 0.
    void noteOn (int note, float velocity, const Patch& patch, int memberChannel = 0) noexcept;
    void noteOff (int note, const Patch& patch, int memberChannel = 0) noexcept;
    void allNotesOff() noexcept;
    // Host transport stop: every voice fades out in ~5 ms (fast) or releases with its own envelope,
    // and the mono note stack and sustain pedal are cleared so nothing can hang.
    void stopAll (bool fast) noexcept;
    void render (float* left, float* right, int numSamples, const Patch& patch, const Transport& transport, int blockOffset = 0) noexcept;

    // Handles one MIDI message (notes, bend, pressure, controllers, LFO retrigger).
    void handleMidi (const juce::MidiMessage& m, const Patch& patch) noexcept;

    int activeVoiceCount() const noexcept;
    const Lfo& getLfo (int which) const noexcept { return which == 0 ? lfo1 : lfo2; }   // the LFO displays (PF-047)
    // The oversampling a note starting now gets (SQ-11): Quality, or HQ when rendering offline with HQ Offline on.
    int oversampleFor (const Patch& patch) const noexcept;
    // SQ-11b: below 88.2 kHz, Standard runs the analog-prototype filters at 4x (and lines its 2x notes up with them).
    bool standardIs4x() const noexcept { return sampleRate < 88200.0; }
    static bool analogPrototype (int filterType) noexcept;
    float getModWheel() const noexcept { return modWheel; }

private:
    bool stackAllowed (const Patch& patch) const noexcept;   // A2: the unison budget for a note starting now
public:
   #if VIBEFORGE_TESTS
    int oscVoicesForTests() const noexcept { int n = 0; for (const auto& v : voices) n += v.oscVoices(); return n; }
   #endif
private:
    Voice* allocateVoice() noexcept;
    VoiceContext makeContext (const Patch& patch) const noexcept;
    void removeHeld (int note, int memberChannel) noexcept;     // with MPE, only that channel's entry
    void readMpe (const Patch& patch) noexcept;     // the MPE switch and bend range (PF-045)

    double sampleRate = 44100.0;
    std::array<Voice, kVoicePool> voices;
    Lfo lfo1, lfo2;
    float lfo1Value = 0.0f, lfo2Value = 0.0f;

    float modWheel = 0.0f, aftertouch = 0.0f, bendSemis = 0.0f, motionSemis = 0.0f;
    MpeChannels mpe;                       // PF-045: member channels' bend, pressure and slide
    bool mpeOn = false;                    // the patch's MPE switch, read per block
    float bendNormalised = 0.0f;
    bool sustainDown = false;
    bool offline = false;
    int voiceLimit = kMaxVoices;

    std::array<int, 32> held {};           // mono note stack (last-note priority)
    std::array<int, 32> heldChannel {};    // ... and each note's member channel (MPE: the fallback note plays its finger)
    int numHeld = 0;
    int lastNote = -1;
    uint64_t counter = 0;
    uint64_t instant = 1;                  // advances whenever audio is rendered: notes with the same one start together
    uint32_t seedCounter = 1;
    const SampleData* sample = nullptr;

public:
    // Voice randomness (random phase, unison drift) starts from this seed (offline renders).
    void setSeed (uint32_t s) noexcept { seedCounter = s == 0 ? 1 : s; }
};

} // namespace vf
