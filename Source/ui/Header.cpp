#include "Header.h"

namespace vf::ui
{

void Scope::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat().reduced (0.5f);
    chassis::drawGlass (g, r);                      // glass HUD panel (SPEC 8.3)

    // Find a rising zero crossing so the waveform stands still.
    const int end = buffer.writePos.load (std::memory_order_acquire);
    const int span = 1024;
    int start = (end - span - 512) & (ScopeBuffer::kSize - 1);
    for (int i = 0; i < 512; ++i)
    {
        const int a = (start + i) & (ScopeBuffer::kSize - 1);
        const int b = (a + 1) & (ScopeBuffer::kSize - 1);
        if (buffer.data[(size_t) a] <= 0.0f && buffer.data[(size_t) b] > 0.0f) { start = a; break; }
    }

    juce::Path path;
    const int points = (int) r.getWidth();
    for (int x = 0; x < points; ++x)
    {
        const int i = (start + x * span / juce::jmax (1, points)) & (ScopeBuffer::kSize - 1);
        const float y = r.getCentreY() - juce::jlimit (-1.0f, 1.0f, buffer.data[(size_t) i]) * r.getHeight() * 0.45f;
        if (x == 0) path.startNewSubPath (r.getX(), y);
        else path.lineTo (r.getX() + (float) x, y);
    }
    g.setGradientFill (accentGradient (r));
    g.strokePath (path, juce::PathStrokeType (1.4f));
}

//==============================================================================

Header::Header (UiContext& c) : scope (c.processor.getScope())
{
    for (auto* b : { &prev, &next, &presetButton, &save })
        addAndMakeVisible (b);
    for (auto* b : { &prev, &next, &presetButton })
        b->getProperties().set ("flat", true);          // drawn inside the browser well
    presetButton.getProperties().set ("preset", true);
    presetButton.setButtonText ("Init");
    prev.onClick = [this] { if (onPrev) onPrev(); };
    next.onClick = [this] { if (onNext) onNext(); };
    presetButton.onClick = [this] { if (onBrowse) onBrowse(); };
    save.onClick = [this] { if (onSave) onSave(); };
    prev.setTooltip ("Previous preset");
    next.setTooltip ("Next preset");
    presetButton.setTooltip ("Browse presets");
    save.setTooltip ("Save the current sound as a preset");
    addAndMakeVisible (scope);
}

void Header::setPresetName (const juce::String& name, bool modified)
{
    presetButton.setButtonText (name + (modified ? " *" : ""));
}

void Header::setAiStatus (const juce::String& text, bool working)
{
    aiText = text;
    aiWorking = working;
    if (working) startTimerHz (30);
    else stopTimer();
    repaint (aiArea);
}

void Header::resized()
{
    auto r = getLocalBounds().reduced (sizes::gap + 4, 7);
    logoArea = r.removeFromLeft (220);
    aiArea = r.removeFromRight (150);
    r.removeFromRight (sizes::gap);
    scope.setBounds (r.removeFromRight (150));
    r.removeFromRight (sizes::gap * 2);

    auto browser = r.withSizeKeepingCentre (juce::jmin (440, r.getWidth()), r.getHeight());
    save.setBounds (browser.removeFromRight (64));
    browser.removeFromRight (6);
    browserWell = browser;
    browser.reduce (2, 2);
    prev.setBounds (browser.removeFromLeft (28));
    next.setBounds (browser.removeFromRight (28));
    presetButton.setBounds (browser);
}

void Header::paint (juce::Graphics& g)
{
    // Emblem + wordmark: PRISMATIC (text.primary) FORGE (cyan).
    auto logo = logoArea.toFloat();
    chassis::drawEmblem (g, logo.removeFromLeft (logo.getHeight() * 1.1f));
    logo.removeFromLeft (8.0f);
    const auto word = type::preset (17.0f).withExtraKerningFactor (0.14f);
    g.setFont (word);
    g.setColour (colours::text);
    const juce::String first ("PRISMATIC");
    const float firstW = juce::GlyphArrangement::getStringWidth (word, first);
    g.drawText (first, logo, juce::Justification::centredLeft);
    g.setColour (colours::cyan);
    g.drawText ("FORGE", logo.withTrimmedLeft (firstW + 7.0f), juce::Justification::centredLeft);

    // Preset browser well.
    chassis::drawInset (g, browserWell.toFloat());

    // Local AI badge: Ready = green dot; Working = magenta dot, pulsing with a glow.
    const auto pill = aiArea.toFloat().reduced (0.0f, 3.0f);
    chassis::drawInset (g, pill, pill.getHeight() * 0.5f);
    const juce::Point<float> dot { pill.getX() + 14.0f, pill.getCentreY() };
    if (aiWorking)
    {
        const float phase = (float) std::fmod (juce::Time::getMillisecondCounterHiRes() * 0.004, juce::MathConstants<double>::twoPi);
        chassis::drawGlowDot (g, dot, 3.5f + 0.8f * std::sin (phase), colours::magenta, 0);
    }
    else
    {
        g.setColour (colours::green);
        g.fillEllipse (juce::Rectangle<float> (7.0f, 7.0f).withCentre (dot));
    }
    g.setColour (colours::text);
    g.setFont (type::label (11.5f));
    g.drawFittedText (aiText, pill.withTrimmedLeft (26.0f).toNearestInt(), juce::Justification::centredLeft, 1);
}

} // namespace vf::ui
