#pragma once

#include "../params/Patch.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <atomic>

namespace vf
{

// Values written by the audio thread (from MIDI CC) that take precedence over host parameter values
// until the message thread has mirrored them to the host.
struct ControlLayer
{
    std::array<std::atomic<float>, kNumParams> value {};
    std::array<std::atomic<uint32_t>, kNumParams> seq {};        // bumped by the audio thread
    std::array<std::atomic<uint32_t>, kNumParams> mirrored {};   // set by the message thread

    // audio thread
    void write (int i, float realValue) noexcept
    {
        value[(size_t) i].store (realValue, std::memory_order_relaxed);
        seq[(size_t) i].fetch_add (1, std::memory_order_release);
    }

    void applyTo (Patch& p) const noexcept
    {
        for (int i = 0; i < kNumParams; ++i)
            if (seq[(size_t) i].load (std::memory_order_acquire) != mirrored[(size_t) i].load (std::memory_order_acquire))
                p.v[(size_t) i] = value[(size_t) i].load (std::memory_order_relaxed);
    }
};

enum class CcMode : int
{
    Absolute = 0, RelativeTwos = 1, RelativeOffset64 = 2,
    // Pads mapped to triggers (scene pads): a hit is reported instead of a value being written.
    PadMomentary = 3,       // fires when the CC goes up (press); the release is ignored
    PadToggle = 4           // fires on every change (pads in toggle mode send on / off alternately)
};

// CC -> parameter mapping (omni channel), and note -> trigger mapping (pads that send notes, on a
// channel). Learning and mapping lookups are lock-free.
class MidiLearn
{
public:
    MidiLearn();

    // ---- message thread -----------------------------------------------------------
    void arm (P param, CcMode mode = CcMode::Absolute) noexcept;
    void cancel() noexcept                         { armedParam.store (-1); }
    int armedParameter() const noexcept            { return armedParam.load(); }
    void clearParam (P param) noexcept;
    void clearAll() noexcept;
    void loadAkaiDefaults() noexcept;              // CC 70-77 -> macros 1-8 (MPK mini mk3 default knobs)

    struct Mapping { int cc; P param; CcMode mode; };
    std::vector<Mapping> mappings() const;
    int ccForParam (P param) const noexcept;       // -1 if unmapped

    // Pads that send notes. channel 0 = any channel.
    struct NoteMapping { int note; int channel; P param; };
    std::vector<NoteMapping> noteMappings() const;
    int noteForParam (P param, int* channel = nullptr) const noexcept;   // -1 if unmapped

    // Scene pads: parameters that are hit, not set.
    // Pads (notes or on / off CCs) that fire something: the scene pads and Dice.
    static bool isTrigger (int param) noexcept
    {
        return (param >= idx (P::SceneBuild) && param <= idx (P::SceneWashOut)) || param == idx (P::Dice);
    }

    std::unique_ptr<juce::XmlElement> toXml() const;
    void fromXml (const juce::XmlElement& xml);

    // A learn completed since the last call? (for UI feedback)
    bool popLearned (int& cc, int& param) noexcept;

    // Call after presets / generated patches load: absolute knobs must pick the value up again.
    void resetPickup() noexcept                    { pickupResetRequested.store (true); }

    // ---- audio thread -------------------------------------------------------------
    // Hits on trigger parameters (scene pads) found in one block.
    struct Hits
    {
        std::array<int, 16> params {};
        int count = 0;
        void add (int p) noexcept { if (count < (int) params.size()) params[(size_t) count++] = p; }
    };

    // Scans CCs (and notes, for pads) in the buffer, learns if armed, writes mapped values into the
    // control layer and reports pad hits. `current` must already include the control layer; it is
    // updated in place so that several relative-encoder ticks in one block accumulate.
    // masterOnly (MPE on, PF-045): CCs on channels 2-16 are per-note expression (CC 74 = slide), so mapped controls
    // listen on channel 1 only (SPEC 7.2); pads that send notes are unaffected.
    void process (const juce::MidiBuffer& midi, Patch& current, ControlLayer& layer, Hits* hits = nullptr, bool masterOnly = false) noexcept;

    // True for notes mapped to a pad: the synth does not play them.
    bool consumesNote (int channel, int note) const noexcept;

    static bool isLearnable (int cc) noexcept { return cc > 0 && cc < 120 && cc != 32 && cc != 64; }

private:
    static int32_t pack (int param, CcMode mode) noexcept { return (int32_t) ((param & 0xffff) | ((int) mode << 16)); }
    static int unpackParam (int32_t v) noexcept           { return v & 0xffff; }
    static CcMode unpackMode (int32_t v) noexcept         { return (CcMode) ((v >> 16) & 0xff); }

    std::array<std::atomic<int32_t>, 128> map;             // -1 = unmapped
    std::array<std::atomic<int32_t>, 128> noteMap;         // param | channel << 16, -1 = unmapped
    std::atomic<int> armedParam { -1 };
    std::atomic<int> armedMode { 0 };
    std::atomic<int> learnedCc { -1 }, learnedParam { -1 };
    std::atomic<bool> pickupResetRequested { false };

    // audio-thread only
    std::array<bool, 128> pickedUp {};
    std::array<float, 128> lastCcNorm {};
    std::array<int, 128> lastCcValue {};
};

} // namespace vf
