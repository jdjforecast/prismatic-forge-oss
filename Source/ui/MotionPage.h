#pragma once

#include "Pages.h"
#include "VibePage.h"
#include "../motion/EarCandy.h"
#include "../motion/MotionEngine.h"

namespace vf::ui
{

// A scene pad: click to arm (the scene starts on the next bar), right-click for MIDI learn.
// Shows "next bar" while armed and a progress fill while running.
class ScenePad final : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    ScenePad (UiContext& ctx, motion::Scene scene);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void trigger();

private:
    void timerCallback() override;

    UiContext& ctx;
    motion::Scene scene;
    int lastState = -1;
    float lastProgress = -1.0f;
    juce::String mapping;                   // "CC 20", "Note C1 ch 10", or empty
};

// Waveform of the last ear-candy render.
class ClipView final : public juce::Component
{
public:
    void setAudio (const juce::AudioBuffer<float>* audio);
    void paint (juce::Graphics&) override;

private:
    std::vector<std::pair<float, float>> peaks;
};

class EarCandyPanel final : public Panel, private juce::Timer
{
public:
    explicit EarCandyPanel (UiContext& ctx);
    void resized() override;
    void paint (juce::Graphics&) override;

    void renderAndPreview (earcandy::Type type, int bars);

private:
    void timerCallback() override;
    earcandy::Request makeRequest (earcandy::Type type, int bars) const;

    std::array<std::unique_ptr<juce::TextButton>, earcandy::kNumTypes> typeButtons;
    juce::ComboBox bars;
    juce::TextButton renderButton { "Render" }, previewButton { "Play" };
    std::unique_ptr<DragMidiButton> dragButton;
    ClipView clipView;
    earcandy::Type selected = earcandy::Type::Riser;
    juce::AudioBuffer<float> lastAudio;
    double lastRate = 48000.0;
    juce::String lastName, status;
    juce::File lastFile;
    bool rendering = false;
    std::shared_ptr<bool> alive = std::make_shared<bool> (true);
    std::shared_ptr<std::atomic<bool>> renderCancel = std::make_shared<std::atomic<bool>> (false);

public:
    ~EarCandyPanel() override { *alive = false; renderCancel->store (true); }
};

class IdeasPanel final : public Panel
{
public:
    IdeasPanel (UiContext& ctx, EarCandyPanel& candy, std::array<ScenePad*, motion::kNumScenes> pads);
    void resized() override;
    void paint (juce::Graphics&) override;
    void refresh();

private:
    EarCandyPanel& candy;
    std::array<ScenePad*, motion::kNumScenes> pads;
    juce::ComboBox section;
    std::vector<earcandy::Suggestion> ideas;
    std::vector<std::unique_ptr<juce::TextButton>> tryButtons;
    std::vector<juce::Rectangle<int>> rows;
};

// XY morph pad: the four variations sit at the corners (A top-left, B top-right, C bottom-left,
// D bottom-right); dragging the dot blends them. Touching it switches Morph on.
class MorphPad final : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    explicit MorphPad (UiContext& ctx);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

private:
    void timerCallback() override;
    juce::Rectangle<float> padArea() const;
    std::pair<float, float> positionFor (juce::Point<float> p) const;

    UiContext& ctx;
    float lastX = -1.0f, lastY = -1.0f;
    bool lastOn = false, dragging = false;
    uint32_t lastSerial = 0;
};

// Rolls four new variations around the current sound (right-click: MIDI learn for a pad).
class DiceButton final : public juce::TextButton
{
public:
    explicit DiceButton (UiContext& ctx);
    void mouseDown (const juce::MouseEvent&) override;

private:
    UiContext& ctx;
};

// Lays two panels out one above the other inside a page row (it is not a parent of them).
class Stack final : public juce::Component
{
public:
    Stack (juce::Component& top, juce::Component& bottom, float topWeight) : a (top), b (bottom), weight (topWeight) {}
    void resized() override
    {
        auto r = getBounds();
        a.setBounds (r.removeFromTop ((int) ((float) r.getHeight() * weight)));
        r.removeFromTop (sizes::gap);
        b.setBounds (r);
    }

private:
    juce::Component& a;
    juce::Component& b;
    float weight;
};

class MotionPage final : public Page
{
public:
    explicit MotionPage (UiContext& ctx);

private:
    std::unique_ptr<Stack> rightColumn;
};

} // namespace vf::ui
