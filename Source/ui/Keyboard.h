#pragma once

#include "Chassis.h"
#include "UiContext.h"
#include <juce_audio_utils/juce_audio_utils.h>

namespace vf::ui
{

// Macro knob strip (always visible, the controller-friendly face of the plugin).
class MacroStrip final : public juce::Component
{
public:
    explicit MacroStrip (UiContext& ctx);
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    UiContext& ctx;
    std::vector<std::unique_ptr<juce::Component>> knobs;
};

// The keyboard state must exist before MidiKeyboardComponent's constructor registers with it,
// so it lives in a base class that is initialised first (base-from-member idiom).
struct KeyboardStateHolder
{
    juce::MidiKeyboardState localState;
};

// On-screen keyboard: plays the synth through a lock-free queue, shows sounding notes, and
// highlights suggested notes (Vibe mode chord guide) in colour.
class HighlightKeyboard final : private KeyboardStateHolder,
                                public juce::MidiKeyboardComponent
{
public:
    explicit HighlightKeyboard (UiContext& ctx);
    ~HighlightKeyboard() override;

    // note -> colour (empty clears)
    void setHighlights (std::vector<std::pair<int, juce::Colour>> notes);

    // Sizes the keys so the whole range fills the component width (call after setBounds).
    void fitKeysToWidth();

    // The active controller's zone (SPEC 7.3): a cyan outline over MIDI notes lo..hi with a label
    // ("AKAI MPK MINI · C3 to C5"). lo > hi hides it.
    void setZone (int lo, int hi, const juce::String& label);

    void paintOverChildren (juce::Graphics&) override;

private:
    // MidiKeyboardComponent already privately derives from Listener and Timer, so use helpers.
    struct UserNotes final : juce::MidiKeyboardState::Listener
    {
        explicit UserNotes (HighlightKeyboard& k) : owner (k) {}
        void handleNoteOn (juce::MidiKeyboardState*, int, int note, float velocity) override;
        void handleNoteOff (juce::MidiKeyboardState*, int, int note, float) override;
        HighlightKeyboard& owner;
    };
    struct Poller final : juce::Timer
    {
        explicit Poller (HighlightKeyboard& k) : owner (k) {}
        void timerCallback() override { owner.pollSoundingNotes(); }
        HighlightKeyboard& owner;
    };

    void pollSoundingNotes();

    void drawWhiteNote (int note, juce::Graphics&, juce::Rectangle<float> area, bool isDown, bool isOver,
                        juce::Colour lineColour, juce::Colour textColour) override;
    void drawBlackNote (int note, juce::Graphics&, juce::Rectangle<float> area, bool isDown, bool isOver,
                        juce::Colour noteFillColour) override;

    juce::Colour highlightFor (int note) const;

    UiContext& ctx;
    UserNotes userNotes { *this };
    Poller poller { *this };
    std::array<bool, 128> sounding {};
    std::array<juce::Colour, 128> highlight {};
    uint16_t scaleMask = 0, chordMask = 0;       // pitch classes (Vibe on): scale tones, last chord
    int zoneLo = 1, zoneHi = 0;
    juce::String zoneLabel;
};

} // namespace vf::ui
