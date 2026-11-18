#pragma once

#include <optional>

#include <complex>

#include "Chassis.h"
#include "UiContext.h"

namespace vf::ui
{

// Writes a parameter from the UI with a proper host gesture.
void setParamFromUi (UiContext& ctx, P p, float realValue);

// Oscillator waveform: the current morphed frame drawn bright, the table's other frames stacked
// behind it (wavetable-synth style). Drag horizontally to morph the position, scroll to change table,
// right-click for the table / shape menu, double-click to reset. Quick shape chips underneath.
class WaveDisplay final : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    WaveDisplay (UiContext& ctx, P tableParam, P posParam, P onParam, juce::Colour accent);

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    // Name of the frame nearest to a position in a table ("Saw", "Vowel A", "FM 1:2", ...).
    static juce::String frameName (int table, float position);

private:
    void timerCallback() override;
    void showMenu();
    juce::Rectangle<int> waveArea() const;

    UiContext& ctx;
    P tableParam, posParam, onParam;
    juce::Colour accent;
    int lastTable = -1;
    float lastPos = -1.0f;
    bool lastOn = true;
    float dragStartPos = 0.0f;
    std::array<juce::TextButton, 5> shapes;
};

// ADSR curve with draggable points (attack / decay+sustain / release).
class EnvelopeDisplay final : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    // curves: the attack / decay / release curve parameters (SQ-05), when the envelope has them.
    EnvelopeDisplay (UiContext& ctx, P attack, P decay, P sustain, P release, juce::Colour accent,
                     std::optional<std::array<P, 3>> curves = std::nullopt);

    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

private:
    void timerCallback() override;
    // Time <-> x mapping (log-ish so short plucks and long pads both read well).
    float timeToWidth (float seconds) const;
    float widthToTime (float w) const;
    std::array<juce::Point<float>, 4> points() const;   // start, peak, sustain start, release end

    std::array<float, 3> curveValues() const;           // attack, decay, release curves (the defaults without parameters)

    UiContext& ctx;
    P a, d, s, r;
    juce::Colour accent;
    std::optional<std::array<P, 3>> curves;
    int dragging = -1;
    std::array<float, 7> last { -1, -1, -1, -1, -1, -1, -1 };
};

// LFO shape preview (two cycles) with the rate / division as a label.
class LfoDisplay final : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    // which: 0 = LFO 1, 1 = LFO 2 (its live cursor); phase / smooth: PF-047's start phase and smoothing.
    LfoDisplay (UiContext& ctx, int which, P shape, P sync, P rate, P division, P phase, P smooth, juce::Colour accent);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;

    // The curve as the engine plays it: value at t cycles from the LFO's start (phase offset and smoothing in).
    static std::vector<float> curve (LfoShape shape, float startPhase, float smooth, int pointsPerCycle, int cycles);

private:
    void timerCallback() override;
    UiContext& ctx;
    int which;
    P shape, sync, rate, division, phase, smooth;
    juce::Colour accent;
    std::array<float, 6> last { -1, -1, -1, -1, -1, -1 };
    float cursorPhase = -1.0f, cursorValue = 0.0f;
};

// Filter magnitude response (type / cutoff / resonance); drag to set cutoff (x) and resonance (y).
class FilterDisplay final : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    FilterDisplay (UiContext& ctx, juce::Colour accent);
    void paint (juce::Graphics&) override;
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    // Analytic response of the engine's filter at freq (matches dsp/Filter.h).
    // engine: the patch's engine version (SQ-04: engine 3's ladder and low-passes keep their bass); morph: LP12's SVF
    // morph (0 LP .. 0.5 BP .. 1 HP).
    static std::complex<double> response (FilterType type, float cutoff, float resonance, float freq, int engine = 3, float morph = 0.0f);
    static float responseDb (FilterType type, float cutoff, float resonance, float freq, int engine = 3, float morph = 0.0f);
    // Both filters as routed (serial = product, parallel = sum) when filter 2 is on.
    static float patchResponseDb (const Patch& p, float freq);

private:
    void timerCallback() override;
    UiContext& ctx;
    juce::Colour accent;
    std::array<float, 10> last {};
};

} // namespace vf::ui
