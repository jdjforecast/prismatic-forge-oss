#include "HelpView.h"

namespace vf::ui
{

namespace
{
    juce::AttributedString text (const help::Entry& e)
    {
        juce::AttributedString s;
        s.append (e.title + "\n", font (15.0f, true), colours::text);
        if (e.what.isNotEmpty()) s.append (e.what + "\n", font (13.0f), colours::text.withAlpha (0.9f));
        if (e.how.isNotEmpty()) s.append ("\n" + e.how, font (12.5f), colours::cyan.brighter (0.3f));
        s.setWordWrap (juce::AttributedString::byWord);
        return s;
    }
}

HelpCard::HelpCard (help::Entry e) : entry (std::move (e))
{
    layout.createLayout (text (entry), 380.0f);
    setSize (400, (int) std::ceil (layout.getHeight()) + 24);
}

void HelpCard::paint (juce::Graphics& g)
{
    layout.draw (g, getLocalBounds().reduced (10, 12).toFloat());
}

void HelpCard::show (const help::Entry& e, juce::Component& anchor)
{
    auto card = std::make_unique<HelpCard> (e);
    auto* top = anchor.getTopLevelComponent();
    const auto area = top->getLocalArea (&anchor, anchor.getLocalBounds());
    juce::CallOutBox::launchAsynchronously (std::move (card), area, top);
}

void HelpBar::setEntry (const help::Entry& e)
{
    if (e.title == entry.title && e.what == entry.what)
        return;
    entry = e;
    repaint();
}

void HelpBar::clear()
{
    entry = {};
    repaint();
}

void HelpBar::setStatus (juce::StringArray values, bool isOffline)
{
    values.removeEmptyStrings();
    if (values == status && isOffline == offline)
        return;
    status = values;
    offline = isOffline;
    repaint();
}

void HelpBar::paint (juce::Graphics& g)
{
    auto r = getLocalBounds();
    g.setColour (colours::panel);
    g.fillRect (r);
    g.setColour (colours::outline);
    g.drawHorizontalLine (0, 0.0f, (float) getWidth());
    r.reduce (10, 0);

    // Right: real values (mono), OFFLINE in amber.
    if (! status.isEmpty() || offline)
    {
        const auto mono = type::value (10.5f);
        auto text = status.joinIntoString (juce::String::fromUTF8 ("  \xc2\xb7  "));
        const int w = juce::GlyphArrangement::getStringWidthInt (mono, text) + (offline ? 80 : 8);
        auto right = r.removeFromRight (juce::jmin (w, r.getWidth() / 2));
        g.setFont (mono);
        if (offline)
        {
            g.setColour (colours::amber);
            g.drawText ("OFFLINE", right.removeFromRight (70), juce::Justification::centredRight);
        }
        g.setColour (colours::textDim);
        g.drawText (text, right, juce::Justification::centredRight, true);
    }
    auto badge = r.removeFromLeft (18).withSizeKeepingCentre (14, 14).toFloat();
    g.setColour (colours::cyan.withAlpha (0.8f));
    g.drawEllipse (badge, 1.2f);
    g.setFont (font (10.0f, true));
    g.drawText ("i", badge, juce::Justification::centred);
    r.removeFromLeft (8);
    if (entry.title.isEmpty())
    {
        g.setColour (colours::textDim);
        g.setFont (type::label (11.5f));
        g.drawText ("Hover over anything to see what it does. Click 'i' on a panel or Guide for tips.", r, juce::Justification::centredLeft, true);
        return;
    }
    g.setColour (colours::text);
    g.setFont (font (12.5f, true));
    const int titleW = juce::jmin (220, juce::GlyphArrangement::getStringWidthInt (font (12.5f, true), entry.title) + 14);
    g.drawText (entry.title, r.removeFromLeft (titleW), juce::Justification::centredLeft, true);
    juce::String body = entry.what;
    if (entry.how.isNotEmpty()) body << "   " << juce::String::fromUTF8 ("\xe2\x80\xa2") << "  " << entry.how;
    g.setColour (colours::textDim);
    g.setFont (font (12.0f));
    g.drawText (body, r, juce::Justification::centredLeft, true);
}

std::optional<help::Entry> helpFor (juce::Component* c, juce::Component* stopAt)
{
    // The nearest widget with parameter help wins (a knob's inner slider has a short tooltip);
    // a plain tooltip wins over the help of the panel around it.
    std::optional<help::Entry> tip;
    for (; c != nullptr && c != stopAt; c = c->getParentComponent())
    {
        const auto& props = c->getProperties();
        if (props.contains ("helpParam"))
            return help::forParam ((P) (int) props["helpParam"]);
        if (props.contains ("helpTopic"))
        {
            if (tip) return tip;
            if (auto e = help::forTopic (props["helpTopic"].toString()))
                return e;
        }
        if (! tip)
            if (auto* tc = dynamic_cast<juce::SettableTooltipClient*> (c))
                if (const auto t = tc->getTooltip(); t.isNotEmpty())
                {
                    help::Entry e;
                    if (t.containsChar (':') && t.indexOfChar (':') < 40)
                    {
                        e.title = t.upToFirstOccurrenceOf (":", false, false);
                        e.what = t.fromFirstOccurrenceOf (":", false, false).trim();
                    }
                    else
                    {
                        e.title = c->getName().isNotEmpty() ? c->getName() : juce::String ("Info");
                        e.what = t;
                    }
                    tip = e;
                }
    }
    return tip;
}

} // namespace vf::ui
