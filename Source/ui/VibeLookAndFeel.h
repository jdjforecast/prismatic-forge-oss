#pragma once

#include "Chassis.h"

namespace vf::ui
{

class VibeLookAndFeel final : public juce::LookAndFeel_V4
{
public:
    VibeLookAndFeel();      // also becomes the process's default LookAndFeel (dialogs, tooltips, menus)
    ~VibeLookAndFeel() override;

    // JUCE widgets that ask for the default sans-serif font get the embedded Inter (SPEC 8.2).
    juce::Typeface::Ptr getTypefaceForFont (const juce::Font&) override;

    void drawRotarySlider (juce::Graphics&, int x, int y, int w, int h, float pos, float start, float end, juce::Slider&) override;
    void drawLinearSlider (juce::Graphics&, int x, int y, int w, int h, float pos, float minPos, float maxPos,
                           juce::Slider::SliderStyle, juce::Slider&) override;
    void drawButtonBackground (juce::Graphics&, juce::Button&, const juce::Colour&, bool highlighted, bool down) override;
    void drawButtonText (juce::Graphics&, juce::TextButton&, bool highlighted, bool down) override;
    void drawToggleButton (juce::Graphics&, juce::ToggleButton&, bool highlighted, bool down) override;
    void drawComboBox (juce::Graphics&, int w, int h, bool down, int bx, int by, int bw, int bh, juce::ComboBox&) override;
    juce::Font getComboBoxFont (juce::ComboBox&) override { return font (12.5f); }
    void positionComboBoxText (juce::ComboBox&, juce::Label&) override;
    juce::Font getTextButtonFont (juce::TextButton&, int) override { return font (12.5f, true); }
    juce::Font getLabelFont (juce::Label&) override { return font (12.0f); }
    juce::Font getPopupMenuFont() override { return font (13.0f); }
    void drawTextEditorOutline (juce::Graphics&, int w, int h, juce::TextEditor&) override;
    void fillTextEditorBackground (juce::Graphics&, int w, int h, juce::TextEditor&) override;
    juce::Slider::SliderLayout getSliderLayout (juce::Slider&) override;
};

} // namespace vf::ui
