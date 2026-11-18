#include "PromptBar.h"
#include "../ai/AiService.h"

namespace vf::ui
{

PromptBar::PromptBar()
{
    input.setTextToShowWhenEmpty ("Describe a sound... e.g. \"dark rolling techno bass with acid squelch\" or \"dreamy reggaeton pluck\"",
                                  colours::textFaint);
    input.setFont (font (14.5f));
    input.setIndents (32, 9);                       // room for the sparkle mark
    input.setReturnKeyStartsNewLine (false);
    input.onReturnKey = [this] { submit(); };
    input.onTextChange = [] { AiService::warmUpJudge(); };   // B3: CLAP loads while the user types (AI pack only)
    addAndMakeVisible (input);

    generate.getProperties().set ("primary", true);
    generate.onClick = [this] { submit(); };
    generate.setTooltip ("Generate 4 variations from your description (Enter)");
    addAndMakeVisible (generate);

    reroll.onClick = [this] { if (onReroll) onReroll(); };
    reroll.setTooltip ("New variations from the same description");
    addAndMakeVisible (reroll);

    static const char* names[] { "A", "B", "C", "D" };
    for (int i = 0; i < 4; ++i)
    {
        auto& c = chips[(size_t) i];
        c.setButtonText (names[i]);
        c.getProperties().set ("chip", true);
        c.setClickingTogglesState (false);
        c.onClick = [this, i] { if (onChooseVariant) onChooseVariant (i); };
        c.setEnabled (false);
        c.setTooltip ("Audition variation " + juce::String (names[i]));
        addAndMakeVisible (c);
    }

    locksButton.onClick = [this] { showLocksMenu(); };
    locksButton.setTooltip ("Keep sections (oscillators, filter, envelopes, modulation, FX) when generating or rerolling");
    addAndMakeVisible (locksButton);
    back.onClick = [this] { if (onBack) onBack(); };
    forward.onClick = [this] { if (onForward) onForward(); };
    back.setTooltip ("Previous generation");
    forward.setTooltip ("Next generation");
    back.setEnabled (false);
    forward.setEnabled (false);
    addAndMakeVisible (back);
    addAndMakeVisible (forward);

    mutate.setSliderStyle (juce::Slider::LinearHorizontal);
    mutate.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    mutate.setRange (0.0, 1.0, 0.01);
    mutate.setValue (0.35);
    mutate.setTooltip ("Mutate: how far rerolls stray from the description");
    addAndMakeVisible (mutate);
}

void PromptBar::submit()
{
    const auto text = input.getText().trim();
    if (text.isNotEmpty() && onGenerate && ! busy)
        onGenerate (text);
}

void PromptBar::setUnderstanding (const juce::String& text, juce::Colour colour)
{
    understanding = text;
    understandingColour = colour;
    repaint();
}

void PromptBar::setVariants (int count, int selected)
{
    for (int i = 0; i < 4; ++i)
    {
        chips[(size_t) i].setEnabled (i < count);
        chips[(size_t) i].setToggleState (i == selected, juce::dontSendNotification);
    }
}

void PromptBar::setVariantLabels (const juce::StringArray& labels, const juce::StringArray& tooltips, int selected)
{
    for (int i = 0; i < 4; ++i)
    {
        auto& c = chips[(size_t) i];
        const bool used = i < labels.size();
        c.setVisible (used || labels.isEmpty());
        c.setEnabled (used);
        c.setButtonText (used ? labels[i] : juce::String::charToString ((juce::juce_wchar) ('A' + i)));
        chipTips[(size_t) i] = i < tooltips.size() ? tooltips[i] : juce::String();
        c.setTooltip (chipTips[(size_t) i]);
        c.setToggleState (i == selected, juce::dontSendNotification);
        const int textW = juce::GlyphArrangement::getStringWidthInt (font (12.5f, true), c.getButtonText());
        chipWidths[(size_t) i] = juce::jlimit (30, 84, textW + 20);
    }
    resized();
}

void PromptBar::setVariantScores (const std::vector<float>& values)
{
    for (size_t i = 0; i < scores.size(); ++i)
    {
        scores[i] = i < values.size() ? values[i] : std::numeric_limits<float>::quiet_NaN();
        auto tip = chipTips[i];
        if (std::isfinite (scores[i]))
            tip << (tip.isEmpty() ? "" : "\n") << "Prompt match " << juce::String (scores[i], 2)
                << " (CLAP: how close it sounds to your prompt as understood, -1 to 1; higher is closer)";
        chips[i].setTooltip (tip);
    }
    repaint();
}

void PromptBar::setHistoryState (bool canBack, bool canForward)
{
    back.setEnabled (canBack);
    forward.setEnabled (canForward);
}

void PromptBar::showLocksMenu()
{
    static const std::pair<uint32_t, const char*> items[] { { 1, "Oscillators" }, { 2, "Filter" }, { 4, "Envelopes" }, { 8, "Modulation" }, { 16, "Effects" } };
    juce::PopupMenu m;
    m.addSectionHeader ("Keep these when generating");
    for (const auto& [bit, name] : items)
        m.addItem ((int) bit, name, true, (locks & bit) != 0);
    m.addSeparator();
    m.addItem (100, "Unlock all", locks != 0);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&locksButton),
                     [safe = juce::Component::SafePointer<PromptBar> (this)] (int r)
    {
        auto* self = safe.getComponent();
        if (self == nullptr || r == 0)
            return;
        if (r == 100) self->locks = 0;
        else self->locks ^= (uint32_t) r;
        self->locksButton.setButtonText (self->locks == 0 ? "Locks" : "Locks (" + juce::String (juce::countNumberOfBits (self->locks)) + ")");
        self->locksButton.setToggleState (self->locks != 0, juce::dontSendNotification);
    });
}

void PromptBar::setBusy (bool b)
{
    busy = b;
    generate.setEnabled (! b);
    generate.setButtonText (b ? "Working" : "Generate");
    reroll.setEnabled (! b);
}

void PromptBar::resized()
{
    auto r = getLocalBounds().reduced (sizes::gap, 4);
    auto top = r.removeFromTop (36);
    generate.setBounds (top.removeFromRight (104));
    top.removeFromRight (6);
    reroll.setBounds (top.removeFromRight (70));
    top.removeFromRight (4);
    locksButton.setBounds (top.removeFromRight (74));
    top.removeFromRight (8);
    forward.setBounds (top.removeFromRight (24).reduced (0, 4));
    top.removeFromRight (2);
    back.setBounds (top.removeFromRight (24).reduced (0, 4));
    top.removeFromRight (8);
    for (int i = 3; i >= 0; --i)
    {
        if (! chips[(size_t) i].isVisible()) continue;
        chips[(size_t) i].setBounds (top.removeFromRight (chipWidths[(size_t) i]).reduced (0, 3));
        top.removeFromRight (4);
    }
    top.removeFromRight (6);
    input.setBounds (top);

    auto bottom = r.withTrimmedTop (2);
    mutate.setBounds (bottom.removeFromRight (140).reduced (0, 2));
}

void PromptBar::paintOverChildren (juce::Graphics& g)
{
    // Sparkle mark inside the prompt field (cyan: a prompt is a selection / focus element).
    const auto c = input.getBounds().toFloat().removeFromLeft (30.0f).getCentre();
    juce::Path star;
    const float big = 6.0f, small = 1.6f;
    star.startNewSubPath (c.x, c.y - big);
    star.quadraticTo (c.x + small, c.y - small, c.x + big, c.y);
    star.quadraticTo (c.x + small, c.y + small, c.x, c.y + big);
    star.quadraticTo (c.x - small, c.y + small, c.x - big, c.y);
    star.quadraticTo (c.x - small, c.y - small, c.x, c.y - big);
    star.closeSubPath();
    g.setColour (colours::cyan);
    g.fillPath (star);
    g.fillEllipse (c.x + 5.0f, c.y - 8.0f, 3.0f, 3.0f);
}

juce::Rectangle<int> PromptBar::scoreRow() const
{
    auto r = getLocalBounds().reduced (sizes::gap, 4);
    r.removeFromTop (38);
    int left = r.getRight();
    for (size_t i = 0; i < chips.size(); ++i)
        if (chips[i].isVisible() && std::isfinite (scores[i]))
            left = std::min (left, chips[i].getX());
    return left < r.getRight() ? r.withLeft (left - 56).withRight (chips[3].getRight() + 4) : juce::Rectangle<int>();
}

void PromptBar::mouseMove (const juce::MouseEvent& e)
{
    // Help for the MATCH numbers while the mouse is on them (the editor's help bar reads this as it moves).
    getProperties().set ("helpTopic", scoreRow().contains (e.getPosition()) ? "prompt_match" : "prompt");
}

void PromptBar::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().reduced (sizes::gap, 4);
    r.removeFromTop (38);
    auto mut = r.removeFromRight (190);
    g.setFont (type::label (9.5f));
    g.setColour (colours::textDim);
    g.drawText ("MUTATE", mut.removeFromLeft (46), juce::Justification::centredRight);

    // B3: the prompt match under each chip that has one, "MATCH" before the first; the understanding ends before them.
    int firstScoreX = r.getRight();
    for (size_t i = 0; i < chips.size(); ++i)
        if (chips[i].isVisible() && std::isfinite (scores[i]))
            firstScoreX = std::min (firstScoreX, chips[i].getX());
    if (firstScoreX < r.getRight())
    {
        g.setFont (type::label (9.5f));
        for (size_t i = 0; i < chips.size(); ++i)
        {
            if (! chips[i].isVisible() || ! std::isfinite (scores[i])) continue;
            g.setColour (chips[i].getToggleState() ? colours::text : colours::textDim);
            g.drawText (juce::String (scores[i], 2), chips[i].getX() - 4, r.getY(), chips[i].getWidth() + 8, r.getHeight(),
                        juce::Justification::centred);
        }
        g.setColour (colours::textDim);
        g.drawText ("MATCH", firstScoreX - 50, r.getY(), 44, r.getHeight(), juce::Justification::centredRight);
        r.setRight (firstScoreX - 56);
    }

    g.setColour (understandingColour);
    g.setFont (font (12.0f));
    g.drawFittedText (understanding, r.withTrimmedLeft (4), juce::Justification::centredLeft, 1);
}

} // namespace vf::ui
