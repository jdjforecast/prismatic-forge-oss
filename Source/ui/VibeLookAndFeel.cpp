#include "VibeLookAndFeel.h"

namespace vf::ui
{

VibeLookAndFeel::~VibeLookAndFeel()
{
    if (&juce::LookAndFeel::getDefaultLookAndFeel() == this)
        juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
}

juce::Typeface::Ptr VibeLookAndFeel::getTypefaceForFont (const juce::Font& f)
{
    if (f.getTypefaceName() == juce::Font::getDefaultSansSerifFontName())
        if (auto t = type::sans (f.isBold()))
            return t;
    return LookAndFeel_V4::getTypefaceForFont (f);
}

VibeLookAndFeel::VibeLookAndFeel()
{
    juce::LookAndFeel::setDefaultLookAndFeel (this);
    using namespace colours;
    setColour (juce::ResizableWindow::backgroundColourId, background);
    setColour (juce::Label::textColourId, text);
    setColour (juce::Slider::textBoxTextColourId, text);
    setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour (juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    setColour (juce::TextButton::buttonColourId, panelRaised);
    setColour (juce::TextButton::buttonOnColourId, cyan.withAlpha (0.25f));
    setColour (juce::TextButton::textColourOffId, text);
    setColour (juce::TextButton::textColourOnId, cyan);
    setColour (juce::ComboBox::backgroundColourId, inset);
    setColour (juce::ComboBox::textColourId, text);
    setColour (juce::ComboBox::outlineColourId, outline);
    setColour (juce::ComboBox::arrowColourId, textDim);
    setColour (juce::PopupMenu::backgroundColourId, panel);
    setColour (juce::PopupMenu::textColourId, text);
    setColour (juce::PopupMenu::highlightedBackgroundColourId, cyan.withAlpha (0.22f));
    setColour (juce::PopupMenu::highlightedTextColourId, colours::white);
    setColour (juce::PopupMenu::headerTextColourId, textDim);
    setColour (juce::TextEditor::backgroundColourId, inset);
    setColour (juce::TextEditor::textColourId, text);
    setColour (juce::TextEditor::highlightColourId, cyan.withAlpha (0.3f));
    setColour (juce::TextEditor::outlineColourId, outline);
    setColour (juce::TextEditor::focusedOutlineColourId, cyan.withAlpha (0.6f));
    setColour (juce::CaretComponent::caretColourId, cyan);
    setColour (juce::ToggleButton::textColourId, text);
    setColour (juce::ScrollBar::thumbColourId, outline);
    setColour (juce::ListBox::backgroundColourId, panel);
    setColour (juce::TooltipWindow::backgroundColourId, panelRaised);
    setColour (juce::TooltipWindow::textColourId, text);
    setColour (juce::TooltipWindow::outlineColourId, outline);
}

void VibeLookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos,
                                        float start, float end, juce::Slider& s)
{
    const auto bounds = juce::Rectangle<int> (x, y, w, h).toFloat().reduced (2.0f);
    const float radius = juce::jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
    const auto centre = bounds.getCentre();
    const float thickness = juce::jmax (2.5f, radius * 0.14f);
    const float arcR = radius - thickness * 0.5f;
    const bool enabled = s.isEnabled();

    // Track
    juce::Path track;
    track.addCentredArc (centre.x, centre.y, arcR, arcR, 0.0f, start, end, true);
    g.setColour (colours::track);
    g.strokePath (track, juce::PathStrokeType (thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Value arc (bipolar sliders grow from the centre)
    const bool bipolar = s.getMinimum() < 0.0 && s.getMaximum() > 0.0;
    const float zeroPos = bipolar ? (float) s.valueToProportionOfLength (0.0) : 0.0f;
    const float a0 = start + zeroPos * (end - start);
    const float a1 = start + pos * (end - start);
    if (std::abs (a1 - a0) > 0.001f)
    {
        juce::Path value;
        value.addCentredArc (centre.x, centre.y, arcR, arcR, 0.0f, juce::jmin (a0, a1), juce::jmax (a0, a1), true);
        const auto accentVar = s.getProperties()["accent"];
        if (accentVar.isVoid())
            g.setGradientFill (juce::ColourGradient (colours::cyan, bounds.getX(), bounds.getBottom(),
                                                     colours::magenta, bounds.getRight(), bounds.getY(), false));
        else
            g.setColour (juce::Colour ((juce::uint32) (juce::int64) accentVar));
        if (! enabled) g.setOpacity (0.35f);
        g.strokePath (value, juce::PathStrokeType (thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // Cap + pointer
    const float capR = arcR - thickness * 1.1f;
    g.setColour (colours::panelRaised.brighter (0.08f));
    g.fillEllipse (centre.x - capR, centre.y - capR, capR * 2.0f, capR * 2.0f);
    g.setColour (colours::outline);
    g.drawEllipse (centre.x - capR, centre.y - capR, capR * 2.0f, capR * 2.0f, 1.0f);

    const auto tip = centre.getPointOnCircumference (capR * 0.82f, a1);
    const auto base = centre.getPointOnCircumference (capR * 0.25f, a1);
    g.setColour (enabled ? colours::text : colours::textFaint);
    g.drawLine ({ base, tip }, juce::jmax (1.5f, thickness * 0.55f));
}

void VibeLookAndFeel::drawLinearSlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float, float,
                                        juce::Slider::SliderStyle style, juce::Slider& s)
{
    if (style != juce::Slider::LinearHorizontal)
    {
        LookAndFeel_V4::drawLinearSlider (g, x, y, w, h, pos, 0, 0, style, s);
        return;
    }
    const auto r = juce::Rectangle<float> ((float) x, (float) y + (float) h * 0.5f - 1.5f, (float) w, 3.0f);
    g.setColour (colours::track);
    g.fillRoundedRectangle (r, 1.5f);
    auto filled = r.withRight (pos);
    g.setGradientFill (accentGradient (r));
    g.fillRoundedRectangle (filled, 1.5f);
    g.setColour (colours::text);
    g.fillEllipse (pos - 5.0f, r.getCentreY() - 5.0f, 10.0f, 10.0f);
}

void VibeLookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool highlighted, bool down)
{
    const auto r = b.getLocalBounds().toFloat().reduced (0.5f);
    const auto& props = b.getProperties();
    const bool on = b.getToggleState();

    if ((bool) props["primary"])
    {
        chassis::drawPrimary (g, r, highlighted && b.isEnabled(), down);        // Generate: the one gradient button
        return;
    }
    if ((bool) props["flat"])
    {
        // Inside a well (preset browser): only a hover tint.
        if (highlighted || down)
        {
            g.setColour (colours::white.withAlpha (down ? 0.08f : 0.04f));
            g.fillRoundedRectangle (r, sizes::corner);
        }
        return;
    }
    if ((bool) props["tab"])
    {
        // Tab row: chamfered tabs; the active one is cyan outline + cyan text on bg.raised.
        const auto shape = chassis::tabShape (r);
        if (on)
        {
            g.setColour (colours::panelRaised);
            g.fillPath (shape);
            g.setColour (colours::cyan);
            g.strokePath (shape, juce::PathStrokeType (1.0f));
        }
        else if (highlighted)
        {
            g.setColour (colours::panelRaised.withAlpha (0.6f));
            g.fillPath (shape);
        }
        return;
    }
    chassis::drawTactile (g, r, on, highlighted && b.isEnabled(), down);
}

void VibeLookAndFeel::drawButtonText (juce::Graphics& g, juce::TextButton& b, bool highlighted, bool)
{
    const auto& props = b.getProperties();
    const bool primary = (bool) props["primary"];
    const bool chip = (bool) props["chip"];
    const bool tab = (bool) props["tab"];
    const bool flat = (bool) props["flat"];
    const bool on = b.getToggleState();

    if ((bool) props["preset"])
    {
        g.setFont (type::preset (14.0f));
        g.setColour (colours::text);
        g.drawFittedText (b.getButtonText(), b.getLocalBounds().reduced (6, 1), juce::Justification::centred, 1, 0.8f);
        return;
    }

    if (primary)        g.setFont (type::header (13.0f));
    else if (tab)       g.setFont (type::header (12.5f));
    else if (chip)      g.setFont (type::value (11.5f));
    else                g.setFont (getTextButtonFont (b, b.getHeight()));

    if (primary)        g.setColour (colours::background);
    else if (! b.isEnabled()) g.setColour (colours::textDisabled);
    else if (on)        g.setColour (colours::cyan);
    else if (tab || flat) g.setColour (highlighted ? colours::text : colours::textDim);
    else                g.setColour (colours::text);

    const auto text = primary || tab ? b.getButtonText().toUpperCase() : b.getButtonText();
    g.drawFittedText (text, b.getLocalBounds().reduced (chip ? 1 : 6, 1), juce::Justification::centred, 1, 0.8f);
}

void VibeLookAndFeel::drawToggleButton (juce::Graphics& g, juce::ToggleButton& b, bool highlighted, bool)
{
    // Pill switch (SPEC 8.4): an inset pill; on = a dot in the control's role colour on the right.
    const auto r = b.getLocalBounds().toFloat();
    const float h = juce::jmin (16.0f, r.getHeight() - 2.0f);
    const auto pill = juce::Rectangle<float> (r.getX() + 1.0f, r.getCentreY() - h * 0.5f, h * 1.9f, h);
    const bool on = b.getToggleState();
    const auto roleVar = b.getProperties()["role"];
    const auto role = roleVar.isVoid() ? colours::cyan : juce::Colour ((juce::uint32) (juce::int64) roleVar);

    chassis::drawInset (g, pill, h * 0.5f);
    if (highlighted)
    {
        g.setColour (colours::white.withAlpha (0.05f));
        g.fillRoundedRectangle (pill, h * 0.5f);
    }
    const float knob = h - 5.0f;
    const auto dot = juce::Rectangle<float> (knob, knob).withCentre ({ on ? pill.getRight() - h * 0.5f : pill.getX() + h * 0.5f, pill.getCentreY() });
    g.setColour (on && b.isEnabled() ? role : colours::textDisabled);
    g.fillEllipse (dot);

    if (b.getButtonText().isNotEmpty())
    {
        g.setColour (! b.isEnabled() ? colours::textDisabled : (on ? colours::text : colours::textDim));
        g.setFont (type::label (11.5f));
        g.drawFittedText (b.getButtonText(), r.withLeft (pill.getRight() + 6.0f).toNearestInt(), juce::Justification::centredLeft, 1);
    }
}

void VibeLookAndFeel::drawComboBox (juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& box)
{
    // A field: inset well with a line.field border (cyan while focused).
    const auto r = juce::Rectangle<float> (0, 0, (float) w, (float) h).reduced (0.5f);
    chassis::drawInset (g, r);
    g.setColour (box.hasKeyboardFocus (true) ? colours::cyan : colours::track);
    g.drawRoundedRectangle (r, sizes::corner, 1.0f);

    juce::Path arrow;
    const float ax = (float) w - 12.0f, ay = (float) h * 0.5f;
    arrow.addTriangle (ax - 4.0f, ay - 2.0f, ax + 4.0f, ay - 2.0f, ax, ay + 3.0f);
    g.setColour (colours::textDim);
    g.fillPath (arrow);
}

void VibeLookAndFeel::positionComboBoxText (juce::ComboBox& box, juce::Label& label)
{
    label.setBounds (6, 1, box.getWidth() - 22, box.getHeight() - 2);
    label.setFont (getComboBoxFont (box));
}

void VibeLookAndFeel::drawTextEditorOutline (juce::Graphics& g, int w, int h, juce::TextEditor& e)
{
    const auto r = juce::Rectangle<float> (0, 0, (float) w, (float) h).reduced (0.5f);
    g.setColour (e.hasKeyboardFocus (true) ? colours::cyan : colours::track);
    g.drawRoundedRectangle (r, sizes::corner, 1.0f);
}

void VibeLookAndFeel::fillTextEditorBackground (juce::Graphics& g, int w, int h, juce::TextEditor&)
{
    chassis::drawInset (g, juce::Rectangle<float> (0, 0, (float) w, (float) h).reduced (0.5f));
}

juce::Slider::SliderLayout VibeLookAndFeel::getSliderLayout (juce::Slider& s)
{
    juce::Slider::SliderLayout layout;
    layout.sliderBounds = s.getLocalBounds();
    return layout;   // value text is drawn by the Knob widget itself
}

} // namespace vf::ui
