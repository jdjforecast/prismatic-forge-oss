#include "Keyboard.h"
#include "Widgets.h"

namespace vf::ui
{

//==============================================================================
MacroStrip::MacroStrip (UiContext& c) : ctx (c)
{
    static const char* names[] { "Energy", "Tone", "Space", "Movement", "Grit", "Length", "Pump", "Texture" };
    for (int m = 0; m < kNumMacros; ++m)
    {
        auto k = std::make_unique<Knob> (ctx, P::MacroEnergy + m, names[m], true);
        addAndMakeVisible (*k);
        knobs.push_back (std::move (k));
    }
}

void MacroStrip::resized()
{
    auto r = getLocalBounds().reduced (sizes::gap, 6);
    r.removeFromLeft (70);
    const int w = r.getWidth() / (int) knobs.size();
    for (auto& k : knobs)
        k->setBounds (r.removeFromLeft (w).reduced (6, 0));
}

void MacroStrip::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().reduced (sizes::gap, 4).toFloat();
    chassis::drawCardShadow (g, r);
    chassis::drawCard (g, r);
    g.setFont (type::header (11.0f));
    g.setColour (colours::textDim);
    auto label = r.removeFromLeft (70.0f).toNearestInt().reduced (10, 0);
    g.drawFittedText ("MACROS", label.removeFromTop (label.getHeight() / 2), juce::Justification::bottomLeft, 1);
    // Whose macros (SEQ-3, spec §4.3): the main sound's - or, while a lane's sound is open in SOUND, that lane's.
    const int editing = ctx.processor.editingLane();
    g.setFont (font (sizes::macroStripSubFont));
    g.setColour (editing >= 0 ? colours::amber : colours::textDim);
    g.drawFittedText (editing >= 0 ? juce::String (vibe::laneName (editing)) + " sound" : juce::String ("Main sound"), label,
                      juce::Justification::topLeft, 2);
}

//==============================================================================
HighlightKeyboard::HighlightKeyboard (UiContext& c)
    : juce::MidiKeyboardComponent (localState, juce::KeyboardComponentBase::horizontalKeyboard), ctx (c)
{
    localState.addListener (&userNotes);
    setAvailableRange (24, 108);
    setLowestVisibleKey (36);
    setKeyWidth (16.0f);
    setScrollButtonsVisible (false);
    setColour (juce::MidiKeyboardComponent::whiteNoteColourId, colours::keyWhite);
    setColour (juce::MidiKeyboardComponent::blackNoteColourId, colours::keyBlack);
    setColour (juce::MidiKeyboardComponent::keySeparatorLineColourId, colours::keySeparator);
    setColour (juce::MidiKeyboardComponent::keyDownOverlayColourId, colours::cyan.withAlpha (0.7f));
    setColour (juce::MidiKeyboardComponent::mouseOverKeyOverlayColourId, colours::cyan.withAlpha (0.2f));
    setOctaveForMiddleC (4);
    setWantsKeyboardFocus (false);
    poller.startTimerHz (30);
}

HighlightKeyboard::~HighlightKeyboard()
{
    poller.stopTimer();
    localState.removeListener (&userNotes);
}

void HighlightKeyboard::setHighlights (std::vector<std::pair<int, juce::Colour>> notes)
{
    highlight.fill (juce::Colour());
    for (const auto& [n, c] : notes)
        if (n >= 0 && n < 128)
            highlight[(size_t) n] = c;
    repaint();
}

void HighlightKeyboard::fitKeysToWidth()
{
    int whites = 0;
    for (int n = getRangeStart(); n <= getRangeEnd(); ++n)
        if (! juce::MidiMessage::isMidiNoteBlack (n))
            ++whites;
    if (whites > 0 && getWidth() > 0)
        setKeyWidth ((float) getWidth() / (float) whites);
    setLowestVisibleKey (getRangeStart());
}

juce::Colour HighlightKeyboard::highlightFor (int note) const
{
    return note >= 0 && note < 128 ? highlight[(size_t) note] : juce::Colour();
}

void HighlightKeyboard::UserNotes::handleNoteOn (juce::MidiKeyboardState*, int, int note, float velocity)
{
    owner.ctx.processor.getUiNotes().push (note, (int) (velocity * 127.0f), true);
}

void HighlightKeyboard::UserNotes::handleNoteOff (juce::MidiKeyboardState*, int, int note, float)
{
    owner.ctx.processor.getUiNotes().push (note, 0, false);
}

void HighlightKeyboard::setZone (int lo, int hi, const juce::String& label)
{
    if (lo == zoneLo && hi == zoneHi && label == zoneLabel)
        return;
    zoneLo = lo;
    zoneHi = hi;
    zoneLabel = label;
    repaint();
}

void HighlightKeyboard::paintOverChildren (juce::Graphics& g)
{
    if (zoneLo > zoneHi)
        return;
    const auto lo = getRectangleForKey (juce::jmax (zoneLo, getRangeStart()));
    const auto hi = getRectangleForKey (juce::jmin (zoneHi, getRangeEnd()));
    const auto zone = lo.getUnion (hi).withY (0.0f).withHeight ((float) getHeight()).reduced (0.5f, 0.5f);
    g.setColour (colours::cyan.withAlpha (0.08f));
    g.fillRect (zone);
    g.setColour (colours::cyan);
    g.drawRect (zone, 1.5f);
    const auto font = type::value (9.5f);
    const int w = juce::GlyphArrangement::getStringWidthInt (font, zoneLabel) + 10;
    const auto tag = juce::Rectangle<float> (zone.getX(), zone.getY(), (float) w, 13.0f);
    g.setColour (colours::background.withAlpha (0.85f));
    g.fillRect (tag);
    g.setColour (colours::cyan);
    g.setFont (font);
    g.drawText (zoneLabel, tag, juce::Justification::centred);
}

void HighlightKeyboard::pollSoundingNotes()
{
    // Scale tones and the chord being played (Vibe mode on): marks along the bottom of the keys.
    {
        uint16_t scale = 0, chord = 0;
        auto real = [this] (P p) { auto* prm = ctx.processor.getParam (p); return prm->convertFrom0to1 (prm->getValue()); };
        if (real (P::VibeOn) >= 0.5f)
        {
            const int key = juce::roundToInt (real (P::VibeKey));
            const auto sc = (theory::Scale) juce::roundToInt (real (P::VibeScale));
            for (int pcIndex = 0; pcIndex < 12; ++pcIndex)
                if (theory::snapToScale (60 + pcIndex, key, sc) == 60 + pcIndex)
                    scale |= (uint16_t) (1u << pcIndex);
            chord = ctx.processor.lastPlayedChord().mask;
        }
        if (scale != scaleMask || chord != chordMask)
        {
            scaleMask = scale;
            chordMask = chord;
            repaint();
        }
    }

    const auto& held = ctx.processor.getHeldNotes();
    bool changed = false;
    for (int n = 0; n < 128; ++n)
    {
        const bool on = held.isOn (n);
        if (on != sounding[(size_t) n]) { sounding[(size_t) n] = on; changed = true; }
    }
    if (changed)
        repaint();
}

void HighlightKeyboard::drawWhiteNote (int note, juce::Graphics& g, juce::Rectangle<float> area, bool isDown, bool isOver,
                                       juce::Colour lineColour, juce::Colour textColour)
{
    MidiKeyboardComponent::drawWhiteNote (note, g, area, isDown, isOver, lineColour, textColour);
    const int pcIndex = note % 12;
    if ((chordMask >> pcIndex) & 1u)                 // chord tones: amber
    {
        g.setColour (colours::amber);
        g.fillRect (area.withTrimmedTop (area.getHeight() - 5.0f).reduced (2.0f, 1.0f));
    }
    else if ((scaleMask >> pcIndex) & 1u)            // scale tones: violet
    {
        g.setColour (colours::violet);
        g.fillRect (area.withTrimmedTop (area.getHeight() - 4.0f).reduced (3.0f, 1.0f));
    }
    if (const auto h = highlightFor (note); ! h.isTransparent())
    {
        g.setColour (h.withAlpha (0.55f));
        g.fillRect (area.withTrimmedTop (area.getHeight() * 0.55f).reduced (2.0f, 2.0f));
    }
    if (sounding[(size_t) note])
    {
        g.setColour (colours::magenta.withAlpha (0.75f));
        g.fillRect (area.reduced (1.0f, 0.0f).withTrimmedTop (area.getHeight() * 0.3f));
    }
}

void HighlightKeyboard::drawBlackNote (int note, juce::Graphics& g, juce::Rectangle<float> area, bool isDown, bool isOver,
                                       juce::Colour noteFillColour)
{
    MidiKeyboardComponent::drawBlackNote (note, g, area, isDown, isOver, noteFillColour);
    const int pcIndex = note % 12;
    if ((chordMask >> pcIndex) & 1u)
    {
        g.setColour (colours::amber);
        g.fillRect (area.withTrimmedTop (area.getHeight() - 4.0f).reduced (2.0f, 1.0f));
    }
    else if ((scaleMask >> pcIndex) & 1u)
    {
        g.setColour (colours::violet);
        g.fillRect (area.withTrimmedTop (area.getHeight() - 3.0f).reduced (3.0f, 1.0f));
    }
    if (const auto h = highlightFor (note); ! h.isTransparent())
    {
        g.setColour (h.withAlpha (0.8f));
        g.fillRect (area.withTrimmedTop (area.getHeight() * 0.5f).reduced (2.0f, 2.0f));
    }
    if (sounding[(size_t) note])
    {
        g.setColour (colours::magenta.withAlpha (0.85f));
        g.fillRect (area.reduced (1.0f));
    }
}

} // namespace vf::ui
