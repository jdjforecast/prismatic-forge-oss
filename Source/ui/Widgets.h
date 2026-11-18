#pragma once

#include "Chassis.h"
#include "UiContext.h"

namespace vf::ui
{

// The role colour of a control, chosen by what it controls (SPEC 8.1): amber = energy / drive / gain /
// dynamics, magenta = filter / resonance / envelopes / triggers, cyan = space / time / modulation
// sources, violet (text tone) = movement / texture / modulation amounts.
juce::Colour roleColour (P param);

// A parameter's value as shown on screen (real value, readable units): "1.84 kHz", "4.2 ms", "-6.0 dB",
// "64%", "+68%", "+7 st".
juce::String formatValue (P param, float real);

// The knob (SPEC 8.4): label above, dark cap, 270 degree track, value arc in the role colour, a thin
// violet halo showing the modulation depth the matrix applies to this parameter, mono value below.
// Right-click: MIDI Learn / clear / reset / type a value. Double-click: reset. Shift-drag: fine.
// Large knobs (macros) show the label and "CC 70 · 64%" underneath.
class Knob final : public juce::Component, private juce::Timer
{
public:
    Knob (UiContext& ctx, P param, juce::String label, bool large = false);
    ~Knob() override;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseEnter (const juce::MouseEvent&) override { hovering = true; repaint(); }
    void mouseExit (const juce::MouseEvent&) override  { hovering = false; repaint(); }

    P getParam() const noexcept { return param; }
    juce::Slider& getSlider() noexcept { return slider; }
    // Compact (matrix rows): a small knob with its value to the right, no label.
    void setCompact (bool c) { compact = c; resized(); repaint(); }
    // Normalised range the modulation matrix sweeps around the value (lo == hi: none).
    juce::Range<float> getModRange() const noexcept { return modRange; }

private:
    struct KnobSlider final : public juce::Slider
    {
        std::function<void()> onRightClick;
        juce::Point<float> virtualPos, lastPos;

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu() && onRightClick) { onRightClick(); return; }
            virtualPos = lastPos = e.position;
            juce::Slider::mouseDown (e);
        }
        // Shift = fine: a virtual cursor moves at 1/8 speed, so switching mid-drag never jumps.
        void mouseDrag (const juce::MouseEvent& e) override
        {
            const auto delta = e.position - lastPos;
            lastPos = e.position;
            virtualPos += e.mods.isShiftDown() ? delta * 0.125f : delta;
            juce::Slider::mouseDrag (e.withNewPosition (virtualPos));
        }
        void paint (juce::Graphics&) override {}     // the Knob draws everything
    };

    void showMenu();
    void handleMenuResult (int result, MidiLearn& ml);
    void typeValue();
    void timerCallback() override;
    void updateModRange();
    juce::Rectangle<int> knobArea() const;

    UiContext& ctx;
    P param;
    juce::String label;
    bool large, hovering = false, compact = false;
    int mappedCc = -1;
    bool armed = false;
    juce::Range<float> modRange;
    juce::Colour role;
    KnobSlider slider;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> attachment;
    chassis::CachedLayer cap;
};

class ChoiceBox final : public juce::Component
{
public:
    ChoiceBox (UiContext& ctx, P param, juce::String label);
    void paint (juce::Graphics&) override;
    void resized() override;
    juce::ComboBox& getCombo() noexcept { return combo; }

private:
    juce::String label;
    juce::ComboBox combo;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> attachment;
};

class Toggle final : public juce::Component
{
public:
    Toggle (UiContext& ctx, P param, juce::String label);
    void resized() override;
    juce::ToggleButton& getButton() noexcept { return button; }

private:
    juce::ToggleButton button;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> attachment;
};

// Rounded panel with a title and an optional power switch bound to an "on" parameter.
class Panel : public juce::Component
{
public:
    Panel (UiContext& ctx, juce::String title, std::optional<P> onParam = std::nullopt, juce::Colour accent = colours::cyan);

    void paint (juce::Graphics&) override;
    void resized() override;

    // Child controls are laid out in a grid inside the content area.
    void addControl (juce::Component* c);
    void setColumns (int c) { columns = c; resized(); }
    // Restricts the control grid to part of the panel (the rest is used by other views).
    void setControlArea (juce::Rectangle<int> area) { controlArea = area; resized(); }
    juce::Rectangle<int> getContentArea() const;

    template <typename T, typename... Args>
    T* make (Args&&... args)
    {
        auto owned = std::make_unique<T> (std::forward<Args> (args)...);
        auto* raw = owned.get();
        owned_.push_back (std::move (owned));
        addControl (raw);
        return raw;
    }

    // A visual (waveform, envelope, LFO) placed left of or above the control grid.
    template <typename T, typename... Args>
    T* makeVisual (bool placeLeft, float fraction, Args&&... args)
    {
        auto owned = std::make_unique<T> (std::forward<Args> (args)...);
        auto* raw = owned.get();
        owned_.push_back (std::move (owned));
        visual = raw;
        visualLeft = placeLeft;
        visualFraction = fraction;
        addAndMakeVisible (raw);
        return raw;
    }

protected:
    UiContext& ctx;
    juce::String title;
    juce::Colour accent;
    int columns = 4;
    std::vector<juce::Component*> controls;
    std::vector<std::unique_ptr<juce::Component>> owned_;
    juce::Component* visual = nullptr;
    bool visualLeft = true;
    float visualFraction = 0.4f;
    std::optional<juce::Rectangle<int>> controlArea;
    juce::String helpTopic;
    std::unique_ptr<juce::TextButton> info;
    std::unique_ptr<juce::ToggleButton> power;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> powerAttachment;
    chassis::CachedLayer card;                 // card face + title, rebuilt on resize / power change
};

// Lays out components in a grid of equal cells.
void layoutGrid (juce::Rectangle<int> area, const std::vector<juce::Component*>& items, int columns, int gap = 6);

} // namespace vf::ui
