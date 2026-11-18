#include "VibePage.h"
#include "../ai/PromptParser.h"
#include "../ai/StyleCatalog.h"
#include "../dsp/drums/Kits.h"
#include "../packs/Packs.h"
#include "Visualizers.h"
#include "../theory/DrumEdit.h"
#include "../theory/LaneLocks.h"

namespace vf::ui
{

using theory::Scale;

namespace
{
    float value (UiContext& ctx, P p) { return ctx.apvts.getRawParameterValue (spec (p).id)->load(); }
    int choiceOf (UiContext& ctx, P p) { return juce::roundToInt (value (ctx, p)); }
    int keyNow (UiContext& ctx) { return juce::jlimit (0, 11, choiceOf (ctx, P::VibeKey)); }
    Scale scaleNow (UiContext& ctx) { return (Scale) juce::jlimit (0, (int) Scale::Count - 1, choiceOf (ctx, P::VibeScale)); }

    const juce::String dot = juce::String::fromUTF8 (" \xc2\xb7 ");
    const juce::String downArrow = juce::String::fromUTF8 (" \xe2\x96\xbe");

    // A lane sound's quick controls as numbers (SEQ-3): level in dB, pan as L / C / R and a percentage.
    juce::String levelText (float level)
    {
        return level <= 1.0e-4f ? juce::String ("-inf dB") : juce::String (20.0f * std::log10 (level), 1) + " dB";
    }
    juce::String panText (float pan)
    {
        const int p = juce::roundToInt (pan * 100.0f);
        return p == 0 ? juce::String ("C") : (p < 0 ? "L" + juce::String (-p) : "R" + juce::String (p));
    }

    // A combo box with a small label above it (for settings that are not parameters).
    class LabelledCombo final : public juce::Component
    {
    public:
        LabelledCombo (juce::String l, const juce::StringArray& items, juce::String topic) : label (std::move (l))
        {
            combo.addItemList (items, 1);
            combo.setSelectedId (1, juce::dontSendNotification);
            addAndMakeVisible (combo);
            getProperties().set ("helpTopic", topic);
        }
        void resized() override
        {
            auto r = getLocalBounds();
            r.removeFromTop (14);
            combo.setBounds (r.withSizeKeepingCentre (r.getWidth(), juce::jmin (24, r.getHeight())));
        }
        void paint (juce::Graphics& g) override
        {
            g.setFont (font (11.0f));
            g.setColour (colours::textDim);
            g.drawText (label, getLocalBounds().removeFromTop (14), juce::Justification::centredLeft);
        }
        juce::ComboBox combo;

    private:
        juce::String label;
    };
}

//==============================================================================
DragMidiButton::DragMidiButton (UiContext& c, juce::String l, std::function<juce::File()> make, juce::String empty)
    : ctx (c), label (std::move (l)), emptyMessage (std::move (empty)), makeFile (std::move (make))
{
    setMouseCursor (juce::MouseCursor::DraggingHandCursor);
}

void DragMidiButton::paint (juce::Graphics& g)
{
    // Drag handle (SPEC 8.4): a tactile face with a grip and its label; cyan while dragging.
    auto r = getLocalBounds().toFloat().reduced (1.0f);
    chassis::drawTactile (g, r, dragging, hover, false);
    g.setColour (dragging || hover ? colours::cyan : colours::textDim);
    for (int i = 0; i < 3; ++i)
        for (int k = 0; k < 2; ++k)
            g.fillEllipse (r.getX() + 8.0f + (float) k * 4.0f, r.getCentreY() - 5.0f + (float) i * 4.0f, 2.2f, 2.2f);
    g.setColour (colours::text);
    g.setFont (type::label (11.0f));
    g.drawText (label, r.withTrimmedLeft (22.0f), juce::Justification::centredLeft, true);
}

void DragMidiButton::mouseDown (const juce::MouseEvent&)
{
    dragging = false;
}

void DragMidiButton::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging || e.getDistanceFromDragStart() < 6)
        return;
    dragging = true;
    repaint();
    const auto file = makeFile ? makeFile() : juce::File();
    if (file.existsAsFile())
        juce::DragAndDropContainer::performExternalDragDropOfFiles ({ file.getFullPathName() }, false, this,
            [safe = juce::Component::SafePointer<DragMidiButton> (this)] { if (safe != nullptr) { safe->dragging = false; safe->repaint(); } });
    else
    {
        ctx.toast (emptyMessage);
        dragging = false;
    }
}

void DragMidiButton::mouseUp (const juce::MouseEvent& e)
{
    if (dragging || e.getDistanceFromDragStart() >= 6)
        return;
    const auto file = makeFile ? makeFile() : juce::File();
    if (file.existsAsFile())
    {
        ctx.toast ("Saved " + file.getFileName() + " - drag this button into Live to drop it on a track");
        file.revealToUser();
    }
    else
        ctx.toast (emptyMessage);
}

//==============================================================================
ChordTrackView::ChordTrackView (UiContext& c) : ctx (c)
{
    setTooltip ("Chord track: the chords the sequencer plays when Source = Chord Track (one per bar). "
                "Click a slot to pick its chord; the glowing slot is playing.");
    setWantsKeyboardFocus (true);                      // Cmd+Z reaches the VIBE page from here
    startTimerHz (15);
}

juce::Rectangle<float> ChordTrackView::slotBounds (int i) const
{
    const auto r = getLocalBounds().toFloat();
    const float w = r.getWidth() / (float) vibe::kMaxSlots;
    return { r.getX() + w * (float) i + 2.0f, r.getY() + 2.0f, w - 4.0f, r.getHeight() - 4.0f };
}

void ChordTrackView::timerCallback()
{
    const int slot = ctx.processor.getVibe().currentSlot.load();
    const auto& p = ctx.processor.getSequencer();
    if (slot != lastSlot || ! (p == lastSeq) || keyNow (ctx) != lastKey || (int) scaleNow (ctx) != lastScale)
    {
        lastSlot = slot;
        lastSeq = p;
        lastKey = keyNow (ctx);
        lastScale = (int) scaleNow (ctx);
        repaint();
    }
}

void ChordTrackView::paint (juce::Graphics& g)
{
    const auto& p = ctx.processor.getSequencer();
    const int key = keyNow (ctx);
    const auto scale = scaleNow (ctx);
    for (int i = 0; i < vibe::kMaxSlots; ++i)
    {
        const auto r = slotBounds (i);
        const bool used = i < p.numSlots;
        const bool playing = i == lastSlot;
        const int degree = p.slots[(size_t) i];
        g.setColour (! used ? colours::background.withAlpha (0.5f) : (playing ? colours::cyan.withAlpha (0.25f) : colours::panelRaised));
        g.fillRoundedRectangle (r, 5.0f);
        g.setColour (playing ? colours::cyan : colours::outline);
        g.drawRoundedRectangle (r, 5.0f, playing ? 1.5f : 1.0f);
        if (! used)
        {
            g.setColour (colours::textFaint);
            g.setFont (font (16.0f));
            if (i == p.numSlots) g.drawText ("+", r, juce::Justification::centred);
            continue;
        }
        if (degree == vibe::kEmptySlot)
        {
            g.setColour (colours::textFaint);
            g.setFont (font (11.0f));
            g.drawText ("rest", r, juce::Justification::centred);
            continue;
        }
        const auto chord = theory::slotChord (key, scale, degree);
        g.setColour (degree >= theory::kChromaticSlot ? colours::amber : colours::text);   // borrowed chords stand out
        g.setFont (font (14.0f, true));
        g.drawText (chord.nameIn (key, scale), r.withTrimmedBottom (r.getHeight() * 0.38f), juce::Justification::centredBottom);
        g.setColour (colours::textDim);
        g.setFont (font (10.5f));
        g.drawText (chord.roman (key, scale), r.withTrimmedTop (r.getHeight() * 0.62f), juce::Justification::centredTop);
    }
}

void ChordTrackView::mouseDown (const juce::MouseEvent& e)
{
    for (int i = 0; i < vibe::kMaxSlots; ++i)
        if (slotBounds (i).contains (e.position))
        {
            auto p = ctx.processor.getSequencer();
            if (i >= p.numSlots)
            {
                // Grow the track up to the clicked slot, filling new slots with the tonic.
                for (int k = p.numSlots; k <= i; ++k) p.slots[(size_t) k] = 0;
                p.numSlots = i + 1;
                ctx.processor.editSequencer (p, "Add chord slot");
                return;
            }
            showSlotMenu (i);
            return;
        }
}

void ChordTrackView::showSlotMenu (int slot)
{
    const int key = keyNow (ctx);
    const auto scale = scaleNow (ctx);
    juce::PopupMenu m;
    const int current = ctx.processor.getSequencer().slots[(size_t) slot];
    for (int d = 0; d < 7; ++d)
    {
        const auto c = theory::diatonicChord (key, scale, d);
        m.addItem (d + 1, c.nameIn (key, scale) + "   (" + c.roman (key, scale) + ")", true, d == current);
    }
    // Borrowed chords (the ones the black keys play in White Keys mode), and any major / minor chord.
    juce::PopupMenu borrowed, any;
    for (int b = 0; b < 5; ++b)
    {
        const auto c = theory::blackKeyChord (key, scale, b);
        const int v = theory::slotFor (c, key, scale);
        borrowed.addItem (100 + v, c.nameIn (key, scale) + "   (" + c.roman (key, scale) + ", black key " + theory::blackKeyName (b) + ")", true, v == current);
    }
    for (int root = 0; root < 12; ++root)
    {
        juce::PopupMenu quality;
        for (bool minor : { false, true })
        {
            const auto c = theory::makeChord (key + root, minor);
            const int v = theory::slotFor (c, key, scale);
            quality.addItem (100 + v, c.nameIn (key, scale) + "   (" + c.roman (key, scale) + ")", true, v == current);
        }
        any.addSubMenu (theory::noteName ((key + root) % 12), quality);
    }
    m.addSubMenu ("Borrowed chords", borrowed);
    m.addSubMenu ("Any chord", any);
    m.addSeparator();
    m.addItem (20, "Rest (no chord)", true, current == vibe::kEmptySlot);
    m.addItem (21, "Remove this slot", ctx.processor.getSequencer().numSlots > 1);
    m.addSeparator();
    const float beats = ctx.processor.getSequencer().slotBeats;
    m.addItem (30, "One chord per bar", true, beats >= 3.9f);
    m.addItem (31, "Two chords per bar", true, beats < 3.9f);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
                     [safe = juce::Component::SafePointer<ChordTrackView> (this), slot] (int r)
    {
        if (safe == nullptr || r == 0) return;
        auto p = safe->ctx.processor.getSequencer();
        juce::String step = "Change chord " + juce::String (slot + 1);
        if (r >= 1 && r <= 7) p.slots[(size_t) slot] = (int8_t) (r - 1);
        else if (r >= 100) p.slots[(size_t) slot] = vibe::sanitiseSlot (r - 100);
        else if (r == 20) p.slots[(size_t) slot] = vibe::kEmptySlot;
        else if (r == 21)
        {
            for (int k = slot; k < vibe::kMaxSlots - 1; ++k) p.slots[(size_t) k] = p.slots[(size_t) k + 1];
            p.slots[vibe::kMaxSlots - 1] = vibe::kEmptySlot;
            p.numSlots = std::max (1, p.numSlots - 1);
            step = "Remove chord slot";
        }
        else if (r == 30 || r == 31)
        {
            p.slotBeats = r == 30 ? 4.0f : 2.0f;
            step = "Chord length";
        }
        safe->ctx.processor.editSequencer (p, step);
    });
}

//==============================================================================
StepGridView::StepGridView (UiContext& c) : ctx (c)
{
    setTooltip ("Step sequencer: click a step to turn it on / off, drag up or down for velocity, right-click for "
                "note, octave, accent, slide, chord hit, length and probability.");
    setWantsKeyboardFocus (true);                      // Cmd+Z reaches the VIBE page from here
    startTimerHz (30);
}

juce::Rectangle<float> StepGridView::stepBounds (int i) const
{
    const int length = ctx.processor.getPattern (lane).length;
    const int n = pages.count (length), j = i - pages.first (length);    // the step's place on its page
    const auto r = getLocalBounds().toFloat().withTrimmedTop (pages.paged (length) ? 12.0f : 0.0f);
    const float gapEvery4 = 4.0f;
    const float w = (r.getWidth() - gapEvery4 * (float) (n / 4)) / (float) n;
    const float x = r.getX() + (float) j * w + gapEvery4 * (float) (j / 4);
    return { x + 1.0f, r.getY(), w - 2.0f, r.getHeight() };
}

int StepGridView::stepAt (juce::Point<int> pt) const
{
    const int length = ctx.processor.getPattern (lane).length;
    for (int i = pages.first (length); i < pages.first (length) + pages.count (length); ++i)
        if (stepBounds (i).expanded (1.5f, 0.0f).contains (pt.toFloat())) return i;
    return -1;
}

void StepGridView::mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&)
{
    pages.turn (ctx.processor.getPattern (lane).length);
    repaint();
}

void StepPages::drawLabel (juce::Graphics& g, juce::Rectangle<float> area, int length) const
{
    if (! paged (length))
        return;
    const int pagesTotal = (length + kPerPage - 1) / kPerPage;
    g.setFont (type::label (9.5f));
    for (int k = 0; k < pagesTotal; ++k)
    {
        const auto text = juce::String (k * kPerPage + 1) + "-" + juce::String (std::min (length, (k + 1) * kPerPage));
        g.setColour (k == page ? colours::cyan : colours::textDim);
        g.drawText (text, area.removeFromLeft (54.0f), juce::Justification::centredLeft, false);
    }
    g.setColour (colours::textDim);
    g.drawText (follow ? "follows playhead" : "wheel: page", area, juce::Justification::centredRight, false);
}

void StepGridView::timerCallback()
{
    const int step = ctx.processor.getVibe().currentStep[(size_t) lane].load();
    const auto& p = ctx.processor.getPattern (lane);
    const bool enabled = ctx.processor.getSequencer().settings[(size_t) lane].enabled;
    const bool turned = pages.followPlayhead (step, p.length);
    if (turned || step != lastPlayhead || ! (p == lastPattern) || enabled != lastEnabled)
    {
        lastPlayhead = step;
        lastPattern = p;
        lastEnabled = enabled;
        repaint();
    }
}

void StepGridView::paint (juce::Graphics& g)
{
    const auto& p = ctx.processor.getPattern (lane);
    const bool laneOn = ctx.processor.getSequencer().settings[(size_t) lane].enabled;
    const bool on = value (ctx, P::PatOn) >= 0.5f && value (ctx, P::VibeOn) >= 0.5f && laneOn;
    pages.drawLabel (g, getLocalBounds().toFloat().removeFromTop (12.0f), p.length);
    for (int i = pages.first (p.length); i < pages.first (p.length) + pages.count (p.length); ++i)
    {
        const auto r = stepBounds (i);
        const auto& st = p.steps[(size_t) i];
        const bool beat = i % 4 == 0;
        const bool playing = on && i == lastPlayhead;
        chassis::drawInset (g, r, 3.0f);
        if (beat)
        {
            g.setColour (colours::white.withAlpha (0.03f));
            g.fillRoundedRectangle (r, 3.0f);
        }
        if (st.on)
        {
            // Velocity bars in magenta (sequencer triggers, SPEC 8.4); probability fades them.
            const float vel = st.accent ? 1.0f : (float) st.velocity / 127.0f;
            auto bar = r.reduced (2.0f, 3.0f);
            bar = bar.withTop (bar.getBottom() - bar.getHeight() * (0.25f + 0.75f * vel));
            g.setColour (colours::magenta.withAlpha ((0.35f + 0.65f * st.probability) * (laneOn ? 1.0f : 0.45f)));
            g.fillRoundedRectangle (bar, 2.5f);
            g.setColour (colours::background);
            g.setFont (type::value (10.0f));
            const juce::String label = st.chord ? "C" : (st.note == vibe::kArpNext ? juce::String::fromUTF8 ("\xe2\x86\x91") : juce::String (st.note + 1));
            g.drawText (label + (st.octave > 0 ? "+" : (st.octave < 0 ? "-" : "")), bar.removeFromBottom (14.0f), juce::Justification::centred);
            if (st.accent)
            {
                g.setColour (colours::amber);
                g.fillEllipse (r.getCentreX() - 3.0f, r.getY() + 3.0f, 6.0f, 6.0f);
            }
            if (st.slide)
            {
                g.setColour (colours::amber);
                juce::Path arc;
                arc.startNewSubPath (r.getCentreX(), r.getY() + 12.0f);
                arc.quadraticTo (r.getRight() + 3.0f, r.getY() + 6.0f, r.getRight() + 6.0f, r.getY() + 14.0f);
                g.strokePath (arc, juce::PathStrokeType (1.5f));
            }
        }
        if (playing)
        {
            // Playhead: a white line on the playing step.
            g.setColour (colours::white);
            g.fillRect (juce::Rectangle<float> (r.getX() - 1.0f, r.getY() - 2.0f, 2.0f, r.getHeight() + 4.0f));
        }
    }
}

void StepGridView::edit (const std::function<void (vibe::Pattern&)>& change)
{
    auto s = ctx.processor.getSequencer();
    auto& p = s.lanes[(size_t) juce::jlimit (0, vibe::kLanes - 1, lane)];
    change (p);
    p.edited = true;
    ctx.processor.editSequencer (s, "Edit " + juce::String (vibe::laneName (lane)) + " steps");
    repaint();
}

void StepGridView::mouseDown (const juce::MouseEvent& e)
{
    const int i = stepAt (e.getPosition());
    if (i < 0) return;
    if (e.mods.isPopupMenu()) { showStepMenu (i); return; }
    ctx.processor.beginVibeGesture();                    // a click or a velocity drag: one undo step
    dragStep = i;
    dragStartY = e.y;
    dragMoved = false;
    const auto& st = ctx.processor.getPattern (lane).steps[(size_t) i];
    dragStartVel = st.on ? (float) st.velocity : 100.0f;
}

void StepGridView::mouseDrag (const juce::MouseEvent& e)
{
    if (dragStep < 0 || std::abs (e.y - dragStartY) < 3) return;
    dragMoved = true;
    const float vel = juce::jlimit (1.0f, 127.0f, dragStartVel + (float) (dragStartY - e.y) * 1.2f);
    const int i = dragStep;
    edit ([i, vel] (vibe::Pattern& p)
    {
        auto& st = p.steps[(size_t) i];
        if (! st.on) { st.on = true; st.note = p.steps[0].on ? p.steps[0].note : 0; }
        st.velocity = (uint8_t) vel;
    });
}

void StepGridView::mouseUp (const juce::MouseEvent&)
{
    if (dragStep >= 0 && ! dragMoved)
    {
        const int i = dragStep;
        edit ([i] (vibe::Pattern& p)
        {
            auto& st = p.steps[(size_t) i];
            if (st.on) { st.on = false; return; }
            // A new step copies the pattern's typical note (arp / chord / root).
            vibe::Step proto;
            for (const auto& s : p.steps) if (s.on) { proto = s; break; }
            proto.on = true;
            proto.accent = false;
            proto.slide = false;
            proto.probability = 1.0f;
            if (proto.velocity < 1) proto.velocity = 100;
            st = proto;
        });
    }
    if (dragStep >= 0)
        ctx.processor.endVibeGesture();
    dragStep = -1;
}

void StepGridView::showStepMenu (int i)
{
    const auto st = ctx.processor.getPattern (lane).steps[(size_t) i];
    juce::PopupMenu note, octave, gate, prob;
    note.addItem (100, "Next arpeggio note", true, st.on && ! st.chord && st.note == vibe::kArpNext);
    note.addItem (101, "Whole chord", true, st.on && st.chord);
    note.addSeparator();
    for (int n = 0; n < 8; ++n)
        note.addItem (110 + n, "Chord note " + juce::String (n + 1) + (n == 0 ? " (lowest)" : ""), true, st.on && ! st.chord && st.note == n);
    for (int o = -2; o <= 2; ++o)
        octave.addItem (200 + o + 2, o == 0 ? juce::String ("Same octave") : (o > 0 ? "+" : "") + juce::String (o) + " octave", true, st.octave == o);
    const std::pair<float, const char*> gates[] { { 0.25f, "Very short" }, { 0.5f, "Short" }, { 1.0f, "Normal" }, { 1.6f, "Long" }, { 3.0f, "Very long" } };
    for (int k = 0; k < 5; ++k)
        gate.addItem (300 + k, gates[k].second, true, std::abs (st.gate - gates[k].first) < 0.01f);
    const float probs[] { 1.0f, 0.75f, 0.5f, 0.25f };
    for (int k = 0; k < 4; ++k)
        prob.addItem (400 + k, juce::String (juce::roundToInt (probs[k] * 100.0f)) + "% chance", true, std::abs (st.probability - probs[k]) < 0.01f);

    juce::PopupMenu m;
    m.addItem (1, st.on ? "Turn step off" : "Turn step on");
    m.addSubMenu ("Note", note);
    m.addSubMenu ("Octave", octave);
    m.addItem (2, "Accent", true, st.accent);
    m.addItem (3, "Slide into next", true, st.slide);
    m.addSubMenu ("Length", gate);
    m.addSubMenu ("Probability", prob);
    m.addSeparator();
    const int len = ctx.processor.getPattern (lane).length;
    m.addItem (4, "16 steps", true, len == 16);
    m.addItem (5, "32 steps", true, len == 32);
    m.addItem (7, "64 steps", true, len == 64);
    if (pages.paged (len))
    {
        m.addItem (8, "Show the next 32 steps");
        m.addItem (9, "Page follows the playhead", true, pages.follow);
    }
    m.addItem (6, "Clear all steps");

    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
                     [safe = juce::Component::SafePointer<StepGridView> (this), i] (int r)
    {
        if (safe == nullptr || r == 0) return;
        if (r == 8 || r == 9)
        {
            if (r == 8) safe->pages.turn (safe->ctx.processor.getPattern (safe->lane).length);
            else safe->pages.follow = ! safe->pages.follow;
            safe->repaint();
            return;
        }
        safe->edit ([i, r] (vibe::Pattern& p)
        {
            auto& s = p.steps[(size_t) i];
            auto ensureOn = [&] { if (! s.on) { s.on = true; if (s.velocity < 1) s.velocity = 100; } };
            if (r == 1) { s.on = ! s.on; if (s.on && s.velocity < 1) s.velocity = 100; }
            else if (r == 2) { ensureOn(); s.accent = ! s.accent; }
            else if (r == 3) { ensureOn(); s.slide = ! s.slide; }
            else if (r == 4 || r == 5 || r == 7)
            {
                const int newLen = r == 4 ? 16 : (r == 5 ? 32 : 64);
                for (int k = p.length; k < newLen; ++k)
                    p.steps[(size_t) k] = p.steps[(size_t) (k % p.length)];       // extend by repeating
                p.length = newLen;
            }
            else if (r == 6) { for (auto& x : p.steps) x = {}; }
            else if (r == 100) { ensureOn(); s.chord = false; s.note = vibe::kArpNext; }
            else if (r == 101) { ensureOn(); s.chord = true; s.note = 0; }
            else if (r >= 110 && r < 118) { ensureOn(); s.chord = false; s.note = (int8_t) (r - 110); }
            else if (r >= 200 && r <= 204) { ensureOn(); s.octave = (int8_t) (r - 202); }
            else if (r >= 300 && r <= 304) { static const float g[] { 0.25f, 0.5f, 1.0f, 1.6f, 3.0f }; ensureOn(); s.gate = g[r - 300]; }
            else if (r >= 400 && r <= 403) { static const float pr[] { 1.0f, 0.75f, 0.5f, 0.25f }; ensureOn(); s.probability = pr[r - 400]; }
        });
    });
}

//==============================================================================
juce::Colour laneColour (int lane)
{
    const juce::Colour c[] { colours::violet, colours::magenta, colours::cyan, colours::green, colours::amber };
    return c[juce::jlimit (0, kLaneCount - 1, lane)];
}

juce::String laneUpperName (int lane)
{
    return vibe::laneSlotName (lane).toUpperCase();
}

juce::String laneSoundLabel (const vibe::Sequencer& s, const vibe::LaneSounds& sounds, int lane)
{
    if (lane == kDrumsLane)
    {
        const auto& d = s.drums;
        if (d.output == vibe::DrumOutput::MidiOut)
            return "MIDI out" + dot + "ch " + juce::String ((int) d.channel);
        juce::String kitName = d.missingKit.isNotEmpty() ? d.missingKit + " (not installed)" : juce::String();
        if (kitName.isEmpty())
        {
            const auto& kits = packs::current().kits;
            const int k = d.kit >= 0 && d.kit < (int) kits.size() ? d.kit : drums::autoKitFor (d.style);
            kitName = k >= 0 && k < (int) kits.size() ? kits[(size_t) k].name : juce::String ("Classic");
        }
        return "Kit: " + kitName + (d.output == vibe::DrumOutput::Both ? dot + "MIDI ch " + juce::String ((int) d.channel) : juce::String());
    }
    const auto& ls = s.settings[(size_t) juce::jlimit (0, vibe::kLanes - 1, lane)];
    if (ls.output == vibe::LaneOutput::MidiOut)
        return "MIDI out" + dot + "ch " + juce::String ((int) ls.channel);
    const auto& own = sounds.lanes[(size_t) juce::jlimit (0, vibe::kLanes - 1, lane)];
    const auto sound = own.own ? (own.name.isNotEmpty() ? own.name : juce::String ("Own sound")) : juce::String ("Main sound");
    return sound + (ls.output == vibe::LaneOutput::Both ? dot + "MIDI ch " + juce::String ((int) ls.channel) : juce::String());
}

LaneSettingsRow::LaneSettingsRow (UiContext& c) : ctx (c)
{
    fillStyles();
    for (int ch = 1; ch <= 16; ++ch)
        channel.addItem (juce::String (ch), ch);
    for (int o = -2; o <= 2; ++o)
        octave.addItem (juce::String (o > 0 ? "+" : "") + juce::String (o), o + 3);

    style.setTooltip ("Style: the pattern this lane plays. Pick one, then edit its steps below; picking a style again resets an edited grid.");
    output.setTooltip ("Plays through: Sound plays it with Prismatic Forge; MIDI out only sends the notes out of the plug-in (to another "
                       "track); both does both.");
    channel.setTooltip ("MIDI channel: the channel this lane's MIDI out uses (for multi-timbral synths and hardware).");
    octave.setTooltip ("Octave: moves this lane up or down, on top of the steps' own octaves.");
    rate.setTooltip ("Rate: step length for this lane; 'Global' follows the Rate in More feel (1/8 on a lane = half-time against 1/16).");
    kit.setTooltip ("Drum kit: the sound of the built-in drums. Auto follows the drum style (Trap plays Trap 808...); pick a kit to keep it.");
    level.setTooltip ("Level: the volume of the built-in drum kit.");
    fxSend.setTooltip ("FX send: how much of the drums goes through the synth's effects (drive, reverb, delay...). 0 = the drums stay dry.");
    longNotes.setTooltip ("Long notes: every note of this lane lasts almost the whole step, so leads, pads and slow-attack sounds "
                          "can be heard. Jam turns it on for them.");
    getProperties().set ("helpTopic", "lanes");
    style.getProperties().set ("helpParam", idx (P::PatStyle));
    output.getProperties().set ("helpTopic", "plays_through");
    channel.getProperties().set ("helpTopic", "lane_output");
    octave.getProperties().set ("helpTopic", "lanes");
    rate.getProperties().set ("helpTopic", "lanes");
    kit.getProperties().set ("helpTopic", "drum_kit");
    level.getProperties().set ("helpTopic", "drum_mix");
    fxSend.getProperties().set ("helpTopic", "drum_mix");
    longNotes.getProperties().set ("helpTopic", "lane_length");
    longNotes.setClickingTogglesState (true);

    for (auto* cb : { &style, &output, &channel, &octave, &rate })
        addAndMakeVisible (*cb);
    addAndMakeVisible (longNotes);
    fillKits();
    addChildComponent (kit);
    for (auto* s : { &level, &fxSend })
    {
        s->setSliderStyle (juce::Slider::LinearHorizontal);
        s->setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        s->setRange (0.0, 1.0, 0.01);
        s->onDragStart = [this] { ctx.processor.beginVibeGesture(); };   // a drag is one undo step
        s->onDragEnd = [this] { ctx.processor.endVibeGesture(); };
        addChildComponent (*s);
    }

    style.onChange = [this]
    {
        const int st = style.getSelectedId() - 1;
        if (drumsSelected())
        {
            if (st >= 0 && st < vibe::drumStyleNames().size())
                change ("style", [st] (vibe::Sequencer& s) { s.drums = vibe::makeDrumStyle (st, s.drums); });
            return;
        }
        if (st < 0 || st >= spec (P::PatStyle).choices.size())
            return;
        if (selected == 0)
            ctx.processor.setChordsStyle (st);        // the Chords lane's style is the (automatable) Pattern Style parameter
        else
            change ("style", [this, st] (vibe::Sequencer& s) { s.lanes[(size_t) selected] = vibe::makeStyle (st); });
        refresh();
    };
    output.onChange = [this]
    {
        const int o = output.getSelectedId() - 1;
        if (drumsSelected())
            change ("output", [o] (vibe::Sequencer& s) { s.drums.output = (vibe::DrumOutput) juce::jlimit (0, (int) vibe::DrumOutput::Count - 1, o); });
        else
            change ("output", [this, o] (vibe::Sequencer& s) { s.settings[(size_t) selected].output = (vibe::LaneOutput) juce::jlimit (0, (int) vibe::LaneOutput::Count - 1, o); });
    };
    channel.onChange = [this]
    {
        const auto ch = (uint8_t) juce::jlimit (1, 16, channel.getSelectedId());
        if (drumsSelected()) change ("MIDI channel", [ch] (vibe::Sequencer& s) { s.drums.channel = ch; });
        else change ("MIDI channel", [this, ch] (vibe::Sequencer& s) { s.settings[(size_t) selected].channel = ch; });
    };
    octave.onChange = [this]
    {
        const auto o = (int8_t) juce::jlimit (-2, 2, octave.getSelectedId() - 3);
        change ("octave", [this, o] (vibe::Sequencer& s) { s.settings[(size_t) selected].octave = o; });
    };
    rate.onChange = [this]
    {
        const auto r = (int8_t) juce::jlimit (-1, 5, rate.getSelectedId() - 2);
        if (drumsSelected()) change ("rate", [r] (vibe::Sequencer& s) { s.drums.rate = r; });
        else change ("rate", [this, r] (vibe::Sequencer& s) { s.settings[(size_t) selected].rate = r; });
    };
    longNotes.onClick = [this]
    {
        const bool on = longNotes.getToggleState();
        change ("long notes", [this, on] (vibe::Sequencer& s) { s.settings[(size_t) selected].minGate = on ? 0.9f : 0.0f; });
    };
    kit.onChange = [this]
    {
        const int id = kit.getSelectedId();
        if (id > 0 && drumsSelected())
            change ("kit", [id] (vibe::Sequencer& s) { s.drums.kit = (int16_t) (id - 2); s.drums.missingKit = {}; });
    };
    level.onValueChange = [this] { const auto v = (float) level.getValue(); change ("level", [v] (vibe::Sequencer& s) { s.drums.level = v; }); };
    fxSend.onValueChange = [this] { const auto v = (float) fxSend.getValue(); change ("FX send", [v] (vibe::Sequencer& s) { s.drums.fxSend = v; }); };
    refresh();
    startTimerHz (10);
}

void LaneSettingsRow::setLane (int lane)
{
    selected = juce::jlimit (0, kLaneCount - 1, lane);
    refresh();
    resized();
    repaint();
}

void LaneSettingsRow::change (const juce::String& what, const std::function<void (vibe::Sequencer&)>& edit)
{
    auto s = ctx.processor.getSequencer();
    edit (s);
    ctx.processor.editSequencer (s, vibe::laneSlotName (selected) + " " + what);
    refresh();
}

void LaneSettingsRow::fillStyles()
{
    const int mode = drumsSelected() ? 1 : 0;
    if (mode == stylesFor)
        return;
    stylesFor = mode;
    style.clear (juce::dontSendNotification);
    style.addItemList (mode == 1 ? vibe::drumStyleNames() : spec (P::PatStyle).choices, 1);
    style.addItem ("Custom (edited)", 100);
    style.setItemEnabled (100, false);
    output.clear (juce::dontSendNotification);
    output.addItemList (mode == 1 ? juce::StringArray { "Kit", "MIDI out", "Kit + MIDI out" }
                                  : juce::StringArray { "Sound", "MIDI out", "Sound + MIDI out" }, 1);
    rate.clear (juce::dontSendNotification);
    rate.addItem (mode == 1 ? "1/16" : "Global", 1);
    const auto& rates = spec (P::PatRate).choices;
    for (int i = 0; i < rates.size(); ++i)
        rate.addItem (rates[i], i + 2);
}

void LaneSettingsRow::fillKits()
{
    const auto& snap = packs::current();
    kitsGeneration = snap.generation;
    kit.clear (juce::dontSendNotification);
    kit.addItem ("Auto", 1);
    for (size_t i = 0; i < snap.kits.size(); ++i)
        kit.addItem (snap.kits[i].name + (snap.kitSource[i].isNotEmpty() ? "  (" + snap.kitSource[i] + ")" : juce::String()),
                     (int) i + 2);
}

void LaneSettingsRow::refresh()
{
    fillStyles();
    const auto& s = ctx.processor.getSequencer();
    lastSeq = s;
    const bool drumLane = drumsSelected();
    octave.setVisible (! drumLane);
    longNotes.setVisible (! drumLane);
    level.setVisible (drumLane);
    fxSend.setVisible (drumLane);
    kit.setVisible (drumLane);
    if (drumLane)
    {
        const auto& d = s.drums;
        const auto& kits = drums::kits();
        const int autoKit = drums::autoKitFor (d.style);
        kit.changeItemText (1, "Auto: " + (autoKit >= 0 && autoKit < (int) kits.size() ? kits[(size_t) autoKit].name : juce::String()));
        if (d.missingKit.isNotEmpty())
            kit.setText ("Not installed: " + d.missingKit, juce::dontSendNotification);   // a pack kit (F-02); Classic plays
        else
            kit.setSelectedId (d.kit < 0 ? 1 : d.kit + 2, juce::dontSendNotification);
        style.setSelectedId (d.edited ? 100 : d.style + 1, juce::dontSendNotification);
        output.setSelectedId ((int) d.output + 1, juce::dontSendNotification);
        channel.setSelectedId (d.channel, juce::dontSendNotification);
        channel.setEnabled (d.output != vibe::DrumOutput::Kit);
        rate.setSelectedId (d.rate + 2, juce::dontSendNotification);
        level.setValue (d.level, juce::dontSendNotification);
        fxSend.setValue (d.fxSend, juce::dontSendNotification);
        repaint();
        return;
    }
    const auto& p = s.lanes[(size_t) selected];
    const auto& ls = s.settings[(size_t) selected];
    style.setSelectedId (p.edited ? 100 : p.style + 1, juce::dontSendNotification);
    output.setSelectedId ((int) ls.output + 1, juce::dontSendNotification);
    channel.setSelectedId (ls.channel, juce::dontSendNotification);
    channel.setEnabled (ls.output != vibe::LaneOutput::Synth);
    octave.setSelectedId (ls.octave + 3, juce::dontSendNotification);
    rate.setSelectedId (ls.rate + 2, juce::dontSendNotification);
    longNotes.setToggleState (ls.minGate > 0.0f, juce::dontSendNotification);
    longNotes.setButtonText (ls.minGate > 0.0f ? "On" : "Off");
    repaint();
}

void LaneSettingsRow::timerCallback()
{
    if (packs::current().generation != kitsGeneration)
    {
        fillKits();
        refresh();
    }
    else if (! (ctx.processor.getSequencer() == lastSeq))
        refresh();
}

std::vector<LaneSettingsRow::Field> LaneSettingsRow::fields()
{
    if (drumsSelected())
        return { { &style, "Style", 2.3f }, { &kit, "Kit", 2.3f }, { &output, "Plays through", 1.9f }, { &channel, "MIDI ch", 0.9f },
                 { &rate, "Rate", 1.1f }, { &level, "Level", 1.6f }, { &fxSend, "FX send", 1.6f } };
    return { { &style, "Style", 3.0f }, { &output, "Plays through", 2.2f }, { &channel, "MIDI ch", 1.0f }, { &octave, "Octave", 1.0f },
             { &rate, "Rate", 1.3f }, { &longNotes, "Long notes", 1.2f } };
}

void LaneSettingsRow::resized()
{
    const auto list = fields();
    float total = 0.0f;
    for (const auto& f : list) total += f.weight;
    auto r = getLocalBounds();
    const int gap = sizes::gap;
    const int available = r.getWidth() - gap * ((int) list.size() - 1);
    for (size_t i = 0; i < list.size(); ++i)
    {
        const int w = i + 1 == list.size() ? r.getWidth() : (int) ((float) available * list[i].weight / total);
        auto cell = r.removeFromLeft (w).withTrimmedTop (sizes::vibeFieldLabelH);
        r.removeFromLeft (gap);
        const bool slider = list[i].control == &level || list[i].control == &fxSend;
        list[i].control->setBounds (cell.withSizeKeepingCentre (cell.getWidth(), juce::jmin (slider ? sizes::vibeSliderH : sizes::vibeControlH, cell.getHeight())));
    }
}

void LaneSettingsRow::paint (juce::Graphics& g)
{
    // Every control has its label above it; the sliders show their value (real numbers only).
    g.setFont (font (sizes::vibeFieldLabelFont));
    for (const auto& f : fields())
    {
        auto text = f.label;
        if (auto* s = dynamic_cast<juce::Slider*> (f.control))
            text << "  " << juce::String (juce::roundToInt (s->getValue() * 100.0)) << "%";
        const auto b = f.control->getBounds();
        g.setColour (colours::textDim);
        g.drawText (text, juce::Rectangle<int> (b.getX(), 0, b.getWidth(), sizes::vibeFieldLabelH), juce::Justification::centredLeft, true);
    }
}

//==============================================================================
GrooveBox::GrooveBox (UiContext& c) : ctx (c)
{
    fillGrooves();
    combo.setTooltip ("Groove: a feel over every lane and the drums - small pushes and drags, softer and louder steps, "
                      "and on some grooves steps that come and go. Picking one sets Swing to its own swing.");
    getProperties().set ("helpTopic", "groove");
    combo.onChange = [this]
    {
        const int index = combo.getSelectedId() == kFromLoopId ? vibe::kLoopGroove : combo.getSelectedId() - 2;
        auto s = ctx.processor.getSequencer();
        if ((index == s.grooveIndex && s.missingGroove.isEmpty()) || (index == vibe::kLoopGroove && ! s.loopGroove.active()))
            return;
        const auto before = ctx.processor.vibeState();     // the groove and its swing: one undo step
        s.grooveIndex = (int16_t) index;
        s.missingGroove = {};
        s.groove = index == vibe::kLoopGroove ? s.loopGroove
                 : index >= 0 && index < (int) vibe::grooves().size() ? vibe::grooves()[(size_t) index].groove : vibe::Groove {};
        ctx.processor.setSequencer (s);
        if (s.groove.swing >= 0.0f)
            setParamFromUi (ctx, P::PatSwing, s.groove.swing);
        ctx.processor.recordVibeStep ("Groove", before);
    };
    addAndMakeVisible (combo);
    timerCallback();
    startTimerHz (4);
}

void GrooveBox::fillGrooves()
{
    const auto& snap = packs::current();
    groovesGeneration = snap.generation;
    combo.clear (juce::dontSendNotification);
    combo.addItem ("None", 1);
    for (size_t i = 0; i < snap.grooves.size(); ++i)
        combo.addItem (snap.grooves[i].name + (snap.grooveSource[i].isNotEmpty() ? "  (" + snap.grooveSource[i] + ")" : juce::String()),
                       (int) i + 2);
    combo.addSeparator();
    combo.addItem ("From loop", kFromLoopId);                // SAMPLE > Extract groove and chords (AL-05)
}

void GrooveBox::timerCallback()
{
    if (packs::current().generation != groovesGeneration)
        fillGrooves();
    const auto& s = ctx.processor.getSequencer();
    combo.setItemEnabled (kFromLoopId, s.loopGroove.active());
    if (s.missingGroove.isNotEmpty() && s.grooveIndex == -1)
        combo.setText ("Not installed: " + s.missingGroove, juce::dontSendNotification);   // a pack groove (F-02)
    else
        combo.setSelectedId (s.grooveIndex == vibe::kLoopGroove ? kFromLoopId : s.grooveIndex + 2, juce::dontSendNotification);
}

void GrooveBox::resized()
{
    auto r = getLocalBounds();
    r.removeFromTop (sizes::vibeFieldLabelH);
    combo.setBounds (r.withSizeKeepingCentre (r.getWidth(), juce::jmin (sizes::vibeControlH, r.getHeight())));
}

void GrooveBox::paint (juce::Graphics& g)
{
    g.setFont (font (sizes::vibeFieldLabelFont));
    g.setColour (colours::textDim);
    g.drawText ("Groove", getLocalBounds().removeFromTop (sizes::vibeFieldLabelH), juce::Justification::centredLeft);
}

//==============================================================================
DrumGridView::DrumGridView (UiContext& c) : ctx (c)
{
    setTooltip ("Drum grid: click a cell to add / remove a hit, drag up or down for its velocity, right-click for ghost / normal / "
                "accent, rolls and chance. Pick a chip above to paint a drum across steps. A LINE row plays a pattern line: click it "
                "to put it on the grid or edit its text. Turn the lane on with its dot in Tracks.");
    getProperties().set ("helpTopic", "drum_editor");
    setWantsKeyboardFocus (true);                      // Cmd+Z reaches the VIBE page from here
    startTimerHz (30);
}

juce::Rectangle<float> DrumGridView::cellBounds (int row, int step) const
{
    const int length = juce::jlimit (1, vibe::kMaxSteps, ctx.processor.getSequencer().drums.length);
    const int n = pages.count (length), j = step - pages.first (length);
    const auto r = getLocalBounds().toFloat().withTrimmedLeft ((float) sizes::drumLabelW);   // SEQ-4: the step pages sit in the chip row
    const float gapEvery4 = 4.0f;
    const float w = (r.getWidth() - gapEvery4 * (float) (n / 4)) / (float) n;
    const float h = r.getHeight() / (float) vibe::kDrumVoices;
    const float x = r.getX() + (float) j * w + gapEvery4 * (float) (j / 4);
    return { x + 1.0f, r.getY() + (float) row * h + 1.0f, w - 2.0f, h - 2.0f };
}

juce::Rectangle<int> DrumGridView::labelBounds (int row) const
{
    const float h = (float) getHeight() / (float) vibe::kDrumVoices;
    return juce::Rectangle<float> (0.0f, (float) row * h, (float) (sizes::drumLabelW - sizes::drumLabelGap), h).toNearestInt();
}

std::pair<int, int> DrumGridView::cellAt (juce::Point<int> p) const
{
    const int length = juce::jlimit (1, vibe::kMaxSteps, ctx.processor.getSequencer().drums.length);
    for (int row = 0; row < vibe::kDrumVoices; ++row)
        for (int step = pages.first (length); step < pages.first (length) + pages.count (length); ++step)
            if (cellBounds (row, step).expanded (1.5f).contains (p.toFloat()))
                return { row, step };
    return { -1, -1 };
}

int DrumGridView::stepAtX (int x) const
{
    // The column whose cell centre is nearest (the gaps between beats belong to a column too).
    if (x < sizes::drumLabelW || x >= getWidth())
        return -1;
    const int length = juce::jlimit (1, vibe::kMaxSteps, ctx.processor.getSequencer().drums.length);
    int best = -1;
    float bestDist = 1.0e9f;
    for (int step = pages.first (length); step < pages.first (length) + pages.count (length); ++step)
        if (const float dist = std::abs (cellBounds (0, step).getCentreX() - (float) x); dist < bestDist)
        {
            bestDist = dist;
            best = step;
        }
    return best;
}

void DrumGridView::setDropHint (int step, int voice)
{
    if (step == dropStep && voice == dropVoice)
        return;
    dropStep = step;
    dropVoice = voice;
    repaint();
}

void DrumGridView::mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails&)
{
    pages.turn (juce::jlimit (1, vibe::kMaxSteps, ctx.processor.getSequencer().drums.length));
    repaint();
}

void DrumGridView::timerCallback()
{
    const int step = ctx.processor.getDrumStep();
    const auto& d = ctx.processor.getSequencer().drums;
    const bool turned = pages.followPlayhead (d.enabled ? step : -1, juce::jlimit (1, vibe::kMaxSteps, d.length));
    if (turned || step != lastStep || ! (d == lastLane))
    {
        lastStep = step;
        lastLane = d;
        repaint();
    }
}

void DrumGridView::paint (juce::Graphics& g)
{
    const auto& d = ctx.processor.getSequencer().drums;
    const int n = juce::jlimit (1, vibe::kMaxSteps, d.length);
    const int first = pages.first (n), count = pages.count (n);
    const float alpha = d.enabled ? 1.0f : 0.45f;
    for (int row = 0; row < vibe::kDrumVoices; ++row)
    {
        const bool lineRow = d.lines[(size_t) row].active();
        bool any = lineRow;
        for (int step = first; step < first + count; ++step)
        {
            const auto r = cellBounds (row, step);
            chassis::drawInset (g, r, 2.0f);
            if (step % 4 == 0)
            {
                g.setColour (colours::white.withAlpha (0.03f));
                g.fillRoundedRectangle (r, 2.0f);
            }
            if (lineRow)
            {
                g.setColour (colours::amber.withAlpha (0.05f));                // the line plays here, not these cells
                g.fillRoundedRectangle (r, 2.0f);
                continue;
            }
            const int vel = d.vel[(size_t) row][(size_t) step];
            if (vel <= 0)
                continue;
            any = true;
            // Velocity cells in amber (the drum lane's colour, SPEC 8.4): fuller = louder; a step below 100 % chance is paler
            // and says its chance.
            const float v = (float) vel / 127.0f;
            const int chance = d.chance[(size_t) row][(size_t) step];
            const float chanceFade = chance < 100 ? 0.4f + 0.6f * (float) chance / 100.0f : 1.0f;
            const auto cell = r.reduced (1.5f);
            g.setColour (colours::amber.withAlpha ((0.3f + 0.7f * v) * alpha * chanceFade));
            g.fillRoundedRectangle (cell.withTop (cell.getBottom() - cell.getHeight() * (0.35f + 0.65f * v)), 2.0f);
            // A roll (PF-062): one tick per extra hit along the top of the cell.
            if (const int roll = d.roll[(size_t) row][(size_t) step]; roll >= 2)
            {
                g.setColour (colours::white.withAlpha (0.85f * alpha));
                for (int k = 0; k < roll; ++k)
                    g.fillRect (juce::Rectangle<float> (cell.getX() + cell.getWidth() * ((float) k + 0.5f) / (float) roll - 0.75f,
                                                        cell.getY() + 1.0f, 1.5f, 4.0f));
            }
            if (chance < 100)
            {
                g.setColour (colours::text.withAlpha (alpha));
                g.setFont (type::value (sizes::drumBadgeFont));
                g.drawText (juce::String (chance) + "%", cell.withTrimmedTop (sizes::drumChanceTop), juce::Justification::centred, false);
            }
        }
        if (dropVoice == row && dropStep >= first && dropStep < first + count)
        {
            g.setColour (colours::cyan);                                     // a dragged chip lands here
            g.drawRoundedRectangle (cellBounds (row, dropStep), 2.0f, 1.5f);
        }

        // The row's label: its name; a line row's badge under it ("LINE · 3 bars").
        auto label = labelBounds (row).withWidth (sizes::drumNameW).toFloat();
        g.setFont (type::label (sizes::drumNameFont));
        g.setColour (any ? colours::text.withAlpha (alpha) : colours::textDim);
        const auto name = juce::String (vibe::drumVoiceName (row)).toUpperCase();
        if (! lineRow)
        {
            g.drawText (name, label, juce::Justification::centredLeft, true);
            continue;
        }
        g.drawText (name, label.removeFromTop (label.getHeight() * 0.5f), juce::Justification::bottomLeft, true);
        const int bars = d.lines[(size_t) row].cycles;
        const auto badgeText = "LINE" + dot + juce::String (bars) + (bars == 1 ? " bar" : " bars");
        const auto badgeFont = type::label (sizes::drumBadgeFont);
        const float badgeW = juce::GlyphArrangement::getStringWidth (badgeFont, badgeText) + sizes::drumBadgePadW;
        const auto badge = label.withHeight (juce::jmin (label.getHeight() - sizes::drumBadgeGap, sizes::drumBadgeFont + sizes::drumBadgePadH))
                               .withWidth (badgeW).translated (0.0f, sizes::drumBadgeGap);
        g.setColour (colours::amber.withAlpha (alpha));
        g.drawRoundedRectangle (badge, 3.0f, 1.0f);
        g.setFont (badgeFont);
        g.drawText (badgeText, badge, juce::Justification::centred, false);
    }

    // Pattern lines: each hit where it plays (its exact beat, no swing or groove: the line is the timing), on the row it plays,
    // as a bar as tall as its velocity; a hit below 100 % chance is paler. While the lane plays, the pass of the pattern playing
    // now (a 3-bar line over a 1-bar pattern shows the bar that plays); stopped, the first.
    const double sb = vibe::drumStepBeats (d);
    const double span = (double) n * sb;
    const double pass = d.enabled && lastStep >= 0 ? std::floor (ctx.processor.currentPpq() / span + 1.0e-9) * span : 0.0;
    const double from = pass + (double) first * sb, to = pass + (double) (first + count) * sb;
    for (int row = 0; row < vibe::kDrumVoices; ++row)
    {
        const auto& line = d.lines[(size_t) row];
        if (! line.active())
            continue;
        const double period = 4.0 * line.cycles;
        for (auto m = (int64_t) std::floor (from / period); (double) m * period < to; ++m)
            for (int i = 0; i < line.count; ++i)
            {
                const auto& h = line.hits[(size_t) i];
                const double beat = (double) m * period + h.beat;
                if (beat < from - 1.0e-9 || beat >= to - 1.0e-9)
                    continue;
                const int target = h.voice >= 0 ? juce::jlimit (0, vibe::kDrumVoices - 1, (int) h.voice) : row;
                const double pos = (beat - pass) / sb;
                const int step = juce::jlimit (first, first + count - 1, (int) std::floor (pos + 1.0e-6));
                const auto c = cellBounds (target, step).reduced (1.5f);
                const float x = c.getX() + (c.getWidth() - sizes::drumLineHitW) * (float) juce::jlimit (0.0, 1.0, pos - step);
                const float height = c.getHeight() * (0.35f + 0.65f * (float) h.velocity / 127.0f);
                g.setColour (colours::amber.withAlpha (alpha * (0.4f + 0.6f * h.probability)));
                g.fillRoundedRectangle (juce::Rectangle<float> (x, c.getBottom() - height, sizes::drumLineHitW, height), 1.0f);
            }
    }

    if (lastStep >= first && lastStep < first + count && d.enabled)
    {
        const auto top = cellBounds (0, lastStep), bottom = cellBounds (vibe::kDrumVoices - 1, lastStep);
        g.setColour (colours::white);
        g.fillRect (juce::Rectangle<float> (top.getX() - 1.0f, top.getY(), 2.0f, bottom.getBottom() - top.getY()));
    }
}

void DrumGridView::edit (const std::function<void (vibe::DrumLane&)>& change, const juce::String& what)
{
    auto s = ctx.processor.getSequencer();
    change (s.drums);
    s.drums.edited = true;
    ctx.processor.editSequencer (s, what);
    repaint();
}

float DrumGridView::rowHeight() const
{
    return cellBounds (0, pages.first (juce::jlimit (1, vibe::kMaxSteps, ctx.processor.getSequencer().drums.length))).getHeight() + 2.0f;
}

void DrumGridView::showMenu (int row, int step)
{
    const auto name = juce::String (vibe::drumVoiceName (row));
    juce::PopupMenu m;
    m.addSectionHeader (name + ", step " + juce::String (step + 1));
    m.addItem (1, "Ghost (50)");
    m.addItem (2, "Normal (100)");
    m.addItem (3, "Accent (127)");
    m.addItem (4, "Off");
    // Rolls (PF-062): the hit repeated inside its step - trap and drill hat rolls.
    const auto& lane = ctx.processor.getSequencer().drums;
    const int roll = std::max (1, (int) lane.roll[(size_t) row][(size_t) step]);
    juce::PopupMenu rolls;
    rolls.addItem (10, "No roll", true, roll < 2);
    rolls.addItem (12, "Roll x2", true, roll == 2);
    rolls.addItem (13, "Roll x3 (triplet)", true, roll == 3);
    rolls.addItem (14, "Roll x4", true, roll == 4);
    m.addSubMenu ("Roll", rolls);
    // Chance (SEQ-4): the step plays this often, the same way every time the pattern comes round.
    const int chance = lane.chance[(size_t) row][(size_t) step];
    juce::PopupMenu chances;
    for (int k = 0; k < 4; ++k)
    {
        static constexpr int values[] { 100, 75, 50, 25 };
        chances.addItem (40 + k, juce::String (values[k]) + "% chance", true, chance == values[k]);
    }
    m.addSubMenu ("Chance", chances);
    m.addSeparator();
    m.addItem (5, "Clear " + name.toLowerCase() + " row");
    const int len = juce::jlimit (1, vibe::kMaxSteps, lane.length);
    m.addItem (20, "16 steps", true, len == 16);
    m.addItem (21, "32 steps", true, len == 32);
    m.addItem (22, "64 steps", true, len == 64);
    if (pages.paged (len))
    {
        m.addItem (30, "Show the next 32 steps");
        m.addItem (31, "Page follows the playhead", true, pages.follow);
    }
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
                     [safe = juce::Component::SafePointer<DrumGridView> (this), row, step, name] (int r)
    {
        if (safe == nullptr || r == 0) return;
        if (r == 30 || r == 31)
        {
            if (r == 30) safe->pages.turn (juce::jlimit (1, vibe::kMaxSteps, safe->ctx.processor.getSequencer().drums.length));
            else safe->pages.follow = ! safe->pages.follow;
            safe->repaint();
            return;
        }
        const auto what = r >= 40 && r <= 43 ? "Drums " + name + " chance" : juce::String ("Edit drums");
        safe->edit ([r, row, step] (vibe::DrumLane& d)
        {
            static constexpr uint8_t vels[] { 0, 50, 100, 127, 0 };
            if (r <= 4) vibe::setCell (d, row, step, vels[r]);
            else if (r == 5) { d.vel[(size_t) row].fill (0); d.roll[(size_t) row].fill (0); d.chance[(size_t) row].fill (100); }
            else if (r >= 10 && r <= 14)
            {
                d.roll[(size_t) row][(size_t) step] = (uint8_t) (r == 10 ? 0 : r - 10);
                if (r > 10 && d.vel[(size_t) row][(size_t) step] == 0) d.vel[(size_t) row][(size_t) step] = 100;
            }
            else if (r >= 40 && r <= 43)
            {
                static constexpr uint8_t values[] { 100, 75, 50, 25 };
                if (d.vel[(size_t) row][(size_t) step] == 0) vibe::setCell (d, row, step, 100);
                d.chance[(size_t) row][(size_t) step] = values[r - 40];
            }
            else if (r >= 20 && r <= 22)
            {
                const int newLen = r == 20 ? 16 : (r == 21 ? 32 : 64);
                const int oldLen = juce::jlimit (1, vibe::kMaxSteps, d.length);
                for (int k = oldLen; k < newLen; ++k)                            // extend by repeating
                    for (int v = 0; v < vibe::kDrumVoices; ++v)
                    {
                        d.vel[(size_t) v][(size_t) k] = d.vel[(size_t) v][(size_t) (k % oldLen)];
                        d.roll[(size_t) v][(size_t) k] = d.roll[(size_t) v][(size_t) (k % oldLen)];
                        d.chance[(size_t) v][(size_t) k] = d.chance[(size_t) v][(size_t) (k % oldLen)];
                    }
                d.length = newLen;
            }
        }, what);
    });
}

void DrumGridView::showLineMenu (int row)
{
    const auto& d = ctx.processor.getSequencer().drums;
    const auto& line = d.lines[(size_t) row];
    const auto name = juce::String (vibe::drumVoiceName (row));
    const auto fit = vibe::lineFit (d, row, line);
    const juce::String stepWord = vibe::drumStepsPerBar (d) == 16 ? "16th" : "step";
    juce::PopupMenu m;
    m.addSectionHeader (name + " plays a pattern line" + dot + juce::String (line.cycles) + (line.cycles == 1 ? " bar" : " bars") + dot
                        + juce::String (line.count) + (line.count == 1 ? " hit" : " hits"));
    m.addItem (1, fit.fits ? juce::String ("Convert to grid") : "Convert to grid (rounds to the nearest " + stepWord + ")");
    m.addItem (2, "Edit text");
    m.addItem (3, "Remove the line (the row's grid plays again)");
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
                     [safe = juce::Component::SafePointer<DrumGridView> (this), row, name, stepWord] (int r)
    {
        if (safe == nullptr || r == 0) return;
        if (r == 2)
        {
            if (safe->onEditText) safe->onEditText (row);
            return;
        }
        auto s = safe->ctx.processor.getSequencer();
        if (r == 3)
        {
            s.drums.lineText[(size_t) row] = {};
            s.drums.lines[(size_t) row] = {};
            safe->ctx.processor.editSequencer (s, "Drums " + name + " line removed");
            safe->ctx.toast (name + " plays its grid row again - Undo brings the line back");
            return;
        }
        const auto playing = s.drums.lines[(size_t) row];
        const auto result = vibe::putLineOnGrid (s.drums, row, playing, true);
        if (! result.done)
            return;
        safe->ctx.processor.editSequencer (s, "Drums " + name + " line to grid");
        juce::String text = name + " is on the grid (" + juce::String (result.length) + " steps)";
        if (result.moved > 0)
            text << dot << result.moved << (result.moved == 1 ? " hit moved" : " hits moved") << " to the nearest " << stepWord;
        if (result.dropped > 0)
            text << dot << result.dropped << (result.dropped == 1 ? " hit" : " hits") << " dropped";
        if (result.shortened)
            text << dot << "the line took " << playing.cycles << " bars; the grid repeats after " << result.length / vibe::drumStepsPerBar (s.drums);
        safe->ctx.toast (text + " - Undo brings the line back");
    });
}

void DrumGridView::paintAt (juce::Point<int> p)
{
    const int voice = paintVoice ? paintVoice() : -1;
    const int step = stepAtX (p.x);
    if (voice < 0 || step < 0)
        return;
    const bool erase = voice >= vibe::kDrumVoices;
    const int row = erase ? cellAt (p).first : voice;     // the Eraser clears the cell under the pointer
    if (row < 0 || row * vibe::kMaxSteps + step == lastPainted)
        return;
    lastPainted = row * vibe::kMaxSteps + step;
    auto s = ctx.processor.getSequencer();
    if (! vibe::paintCell (s.drums, row, step, erase))  // a hit already there stays; a line row refuses
        return;
    ctx.processor.editSequencer (s, erase ? juce::String ("Erase drums") : "Paint " + juce::String (vibe::drumVoiceName (row)).toLowerCase());
    repaint();
}

void DrumGridView::mouseDown (const juce::MouseEvent& e)
{
    const auto [row, step] = cellAt (e.getPosition());
    const int voice = paintVoice ? paintVoice() : -1;
    if (voice >= 0 && ! e.mods.isPopupMenu())
    {
        // A picked chip paints (or erases) across steps: one undo step per drag.
        const auto& d = ctx.processor.getSequencer().drums;
        if (voice < vibe::kDrumVoices && d.lines[(size_t) voice].active())
        {
            ctx.toast (juce::String (vibe::drumVoiceName (voice)) + " plays a pattern line - click its row to put it on the grid first");
            return;
        }
        ctx.processor.beginVibeGesture();
        painting = true;
        lastPainted = -1;
        paintAt (e.getPosition());
        return;
    }
    if (row < 0) return;
    if (ctx.processor.getSequencer().drums.lines[(size_t) row].active()) { showLineMenu (row); return; }
    if (e.mods.isPopupMenu()) { showMenu (row, step); return; }
    ctx.processor.beginVibeGesture();                    // a click or a velocity drag: one undo step
    dragRow = row;
    dragStep = step;
    dragStartY = e.y;
    dragMoved = false;
    const int vel = ctx.processor.getSequencer().drums.vel[(size_t) row][(size_t) step];
    dragStartVel = vel > 0 ? (float) vel : 100.0f;
}

void DrumGridView::mouseDrag (const juce::MouseEvent& e)
{
    if (painting)
    {
        paintAt (e.getPosition());
        return;
    }
    if (dragRow < 0 || std::abs (e.y - dragStartY) < 3) return;
    dragMoved = true;
    const auto vel = (uint8_t) juce::jlimit (1.0f, 127.0f, dragStartVel + (float) (dragStartY - e.y) * 1.2f);
    const int row = dragRow, step = dragStep;
    edit ([row, step, vel] (vibe::DrumLane& d) { vibe::setCell (d, row, step, vel); });
}

void DrumGridView::mouseUp (const juce::MouseEvent&)
{
    if (painting)
    {
        painting = false;
        ctx.processor.endVibeGesture();
        return;
    }
    if (dragRow >= 0 && ! dragMoved)
    {
        const int row = dragRow, step = dragStep;
        edit ([row, step] (vibe::DrumLane& d) { vibe::setCell (d, row, step, d.vel[(size_t) row][(size_t) step] > 0 ? 0 : 100); });
    }
    if (dragRow >= 0)
        ctx.processor.endVibeGesture();
    dragRow = dragStep = -1;
}

bool DrumGridView::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey && paintVoice && paintVoice() >= 0)
    {
        if (onEscape) onEscape();
        return true;
    }
    return false;
}

//==============================================================================
DrumChip::DrumChip (int v, juce::String label) : juce::TextButton (std::move (label)), voice (v) {}

void DrumChip::mouseDrag (const juce::MouseEvent& e)
{
    juce::TextButton::mouseDrag (e);
    if (! dragged && e.getDistanceFromDragStart() < 5)
        return;
    dragged = true;
    setMouseCursor (juce::MouseCursor::DraggingHandCursor);
    if (onDragMove) onDragMove (voice, e.getScreenPosition());
}

void DrumChip::mouseUp (const juce::MouseEvent& e)
{
    const bool wasDragged = dragged;
    dragged = false;
    setMouseCursor (juce::MouseCursor::NormalCursor);
    juce::TextButton::mouseUp (e);                     // released off the chip: no click (a drag is not a pick)
    if (wasDragged && ! getLocalBounds().contains (e.getPosition()) && onDrop)
        onDrop (voice, e.getScreenPosition());
}

//==============================================================================
DrumTextView::DrumTextView (UiContext& c) : ctx (c)
{
    getProperties().set ("helpTopic", "drum_text");
    static const char* examples[vibe::kDrumVoices] { "e.g. kick ~ [~ kick] ~", "e.g. ~ snare ~ snare", "e.g. ~ clap",
                                                     "e.g. hat*8", "e.g. [~ ohat]*4", "e.g. rim(3,8)" };
    for (int row = 0; row < vibe::kDrumVoices; ++row)
    {
        auto& e = editors[(size_t) row];
        e.setFont (type::value (sizes::drumTextFont));
        e.setInputRestrictions (vibe::kLineMaxChars2);
        e.setTextToShowWhenEmpty (juce::String (examples[row]) + "   (empty: no hits)", colours::textDim);
        e.setTooltip (juce::String (vibe::drumVoiceName (row)) + " as a pattern line: one word per step, ~ a rest, :80 velocity, "
                      "[hat hat:88] a roll as the grid plays it, ? half the time, ?75% a chance. [ ] squeeze steps into one, < > take "
                      "turns per bar, (3,8) spreads 3 hits over 8. Return applies it: a line the grid holds goes on the grid, any other "
                      "plays as a line.");
        e.getProperties().set ("helpTopic", "drum_text");
        e.onReturnKey = [this, row] { commit (row); };
        e.onFocusLost = [this, row] { commit (row); };
        e.onEscapeKey = [this, row]
        {
            errors[(size_t) row] = {};
            show (row);
            repaint();
        };
        addAndMakeVisible (e);
    }
    lastLane = ctx.processor.getSequencer().drums;
    for (int row = 0; row < vibe::kDrumVoices; ++row)
        refresh (row);
    startTimerHz (4);
}

juce::String DrumTextView::modelText (int row) const
{
    const auto& d = ctx.processor.getSequencer().drums;
    return d.lines[(size_t) row].active() ? d.lineText[(size_t) row] : vibe::rowText (d, row);
}

void DrumTextView::show (int row)
{
    auto& e = editors[(size_t) row];
    const auto text = modelText (row);
    shown[(size_t) row] = text;
    // A row too dense to write out (longer than a line holds, or more hits than a line plays) is edited on the grid.
    dense[(size_t) row] = text.isNotEmpty() && ! ctx.processor.getSequencer().drums.lines[(size_t) row].active() && ! vibe::compileLine (text).ok;
    e.setReadOnly (dense[(size_t) row]);
    if (e.getText() != text)
    {
        e.setText (text, false);
        e.setCaretPosition (0);                          // a long line shows from its first step
    }
}

void DrumTextView::refresh (int row)
{
    // A field the user typed in (its text is not what it was given) keeps the draft, and so does one with an error; an
    // untouched field follows the lane even while it has the keyboard (a Jam re-plan, an undo, a restore).
    if (errors[(size_t) row].isNotEmpty() || editors[(size_t) row].getText() != shown[(size_t) row])
        return;
    show (row);
}

void DrumTextView::refreshAll()
{
    lastLane = ctx.processor.getSequencer().drums;
    for (int row = 0; row < vibe::kDrumVoices; ++row)
        refresh (row);
    repaint();
}

void DrumTextView::focusRow (int row)
{
    auto& e = editors[(size_t) juce::jlimit (0, vibe::kDrumVoices - 1, row)];
    e.grabKeyboardFocus();
    e.selectAll();
}

void DrumTextView::commit (int row)
{
    if (editors[(size_t) row].getText() == shown[(size_t) row])
        return;                                          // nothing typed: a stale field never writes over the lane
    auto s = ctx.processor.getSequencer();
    const auto name = juce::String (vibe::drumVoiceName (row));
    const int oldLength = s.drums.length;
    const auto r = vibe::applyRowText (s.drums, row, editors[(size_t) row].getText());
    if (! r.ok)
    {
        errors[(size_t) row] = "col " + juce::String (r.column) + ": " + r.error;
        repaint();
        return;
    }
    errors[(size_t) row] = {};
    if (r.changed)
    {
        ctx.processor.editSequencer (s, "Drums " + name + " text");
        const auto& d = s.drums;
        juce::String toast;
        if (r.converted)
        {
            toast = name + " is on the grid";
            if (r.grid.length != oldLength)
                toast << " (" << r.grid.length << " steps: the other rows repeat)";
            if (r.grid.dropped > 0)
                toast << dot << r.grid.dropped << (r.grid.dropped == 1 ? " hit was" : " hits were") << " there already";
        }
        else if (d.lines[(size_t) row].active())
            toast = name + " plays this as a line (" + juce::String (d.lines[(size_t) row].cycles) + (d.lines[(size_t) row].cycles == 1 ? " bar" : " bars")
                  + "): " + r.why;
        else
            toast = name + " row cleared";
        if (! d.enabled && (r.converted || d.lines[(size_t) row].active()))
            toast << " - turn the drum lane on (its dot in Tracks) to hear it";
        ctx.toast (toast);
    }
    show (row);                                          // a line on the grid reads as the grid's text now
    lastLane = ctx.processor.getSequencer().drums;
    repaint();
}

juce::String DrumTextView::status (int row) const
{
    if (errors[(size_t) row].isNotEmpty())
        return errors[(size_t) row];
    const auto& d = ctx.processor.getSequencer().drums;
    const auto& line = d.lines[(size_t) row];
    if (line.active())
        return "LINE" + dot + juce::String (line.cycles) + (line.cycles == 1 ? " bar" : " bars") + dot
             + juce::String (line.count) + (line.count == 1 ? " hit" : " hits");
    int hits = 0;
    for (int s = 0; s < juce::jlimit (1, vibe::kMaxSteps, d.length); ++s)
        if (d.vel[(size_t) row][(size_t) s] > 0) ++hits;
    auto text = "grid" + dot + (hits == 0 ? juce::String ("no hits") : juce::String (hits) + (hits == 1 ? " hit" : " hits"));
    if (dense[(size_t) row])
        text << dot << "too dense to write out: edit it on the grid";
    if (d.lineText[(size_t) row].isNotEmpty())           // a set's line that does not compile: the grid plays (AL-06)
        text << dot << "old line \"" << d.lineText[(size_t) row] << "\" has an error; typing here replaces it";
    return text;
}

void DrumTextView::timerCallback()
{
    const auto& d = ctx.processor.getSequencer().drums;
    if (d == lastLane)
        return;
    lastLane = d;
    for (int row = 0; row < vibe::kDrumVoices; ++row)
        refresh (row);
    repaint();
}

void DrumTextView::resized()
{
    const float h = (float) getHeight() / (float) vibe::kDrumVoices;
    for (int row = 0; row < vibe::kDrumVoices; ++row)
    {
        const auto area = juce::Rectangle<float> (0.0f, (float) row * h, (float) getWidth(), h).toNearestInt();
        editors[(size_t) row].setBounds (area.withTrimmedLeft (sizes::drumLabelW).withTrimmedRight (sizes::drumStatusW + sizes::gap)
                                             .reduced (0, sizes::drumTextPadV));
    }
}

void DrumTextView::paint (juce::Graphics& g)
{
    const float h = (float) getHeight() / (float) vibe::kDrumVoices;
    for (int row = 0; row < vibe::kDrumVoices; ++row)
    {
        auto area = juce::Rectangle<float> (0.0f, (float) row * h, (float) getWidth(), h).toNearestInt();
        g.setFont (type::label (sizes::drumNameFont));
        g.setColour (colours::textDim);
        g.drawText (juce::String (vibe::drumVoiceName (row)).toUpperCase(), area.withWidth (sizes::drumNameW), juce::Justification::centredLeft, true);
        const bool error = errors[(size_t) row].isNotEmpty();
        const bool line = ctx.processor.getSequencer().drums.lines[(size_t) row].active();
        g.setColour (error ? colours::red : (line ? colours::amber : colours::textDim));
        g.setFont (font (sizes::vibeFieldLabelFont));
        g.drawFittedText (status (row), area.removeFromRight (sizes::drumStatusW), juce::Justification::centredLeft, 2);
    }
}

//==============================================================================
DrumEditor::DrumEditor (UiContext& c) : ctx (c), grid (c), text (c)
{
    getProperties().set ("helpTopic", "drum_editor");
    addAndMakeVisible (grid);
    addChildComponent (text);
    static const char* labels[vibe::kDrumVoices + 1] { "Kick", "Snare", "Clap", "Closed hat", "Open hat", "Perc", "Eraser" };
    for (int v = 0; v <= vibe::kDrumVoices; ++v)
    {
        auto chip = std::make_unique<DrumChip> (v, labels[v]);
        const auto lower = juce::String (labels[v]).toLowerCase();
        chip->getProperties().set ("helpTopic", "drum_chips");
        chip->setTooltip (v < vibe::kDrumVoices
                              ? "Drag " + lower + " onto a step for a hit there, or click it and paint " + lower
                                    + " hits by clicking or dragging across steps (click it again or Esc to put it down)"
                              : juce::String ("Eraser: click it, then click or drag across hits to clear them (click it again or Esc to put it down)"));
        chip->onClick = [this, v] { pick (pickedVoice == v ? -1 : v); };
        chip->onDragMove = [this] (int voice, juce::Point<int> screen)
        {
            const auto p = grid.getLocalPoint (nullptr, screen);
            const bool over = grid.isVisible() && grid.getLocalBounds().contains (p);
            grid.setDropHint (over ? grid.stepAtX (p.x) : -1, voice < vibe::kDrumVoices ? voice : -1);
        };
        chip->onDrop = [this] (int voice, juce::Point<int> screen)
        {
            grid.setDropHint (-1, -1);
            dropChip (voice, screen);
        };
        addAndMakeVisible (*chip);
        chips.push_back (std::move (chip));
    }
    for (int row = 0; row < vibe::kDrumVoices; ++row)
    {
        auto& b = fills[(size_t) row];
        b.setButtonText ("Fill" + downArrow);
        b.getProperties().set ("helpTopic", "drum_fill");
        b.setTooltip ("Fill the " + juce::String (vibe::drumVoiceName (row)).toLowerCase() + " row: every beat, backbeat, off-beats, "
                      "every 8th or 16th, k hits spread over n steps, bar 1 copied to every bar, or clear it (one Undo step)");
        b.onClick = [this, row] { showFillMenu (row); };
        addAndMakeVisible (b);
    }
    grid.paintVoice = [this] { return pickedVoice; };
    grid.onEscape = [this] { pick (-1); };
    grid.onEditText = [this] (int row) { editText (row); };
    startTimerHz (10);
}

void DrumEditor::pick (int voice)
{
    pickedVoice = textView() ? -1 : juce::jlimit (-1, vibe::kDrumVoices, voice);
    for (auto& chip : chips)
        chip->setToggleState (chip->voice == pickedVoice, juce::dontSendNotification);
    grid.setMouseCursor (pickedVoice >= 0 ? juce::MouseCursor::CrosshairCursor : juce::MouseCursor::NormalCursor);
    if (pickedVoice >= 0)
        grid.grabKeyboardFocus();                        // Esc puts the chip down
    repaint();
}

void DrumEditor::setTextView (bool on)
{
    if (on == textView())
        return;
    pick (-1);
    if (on)
        text.refreshAll();
    text.setVisible (on);
    grid.setVisible (! on);
    for (auto& chip : chips)
        chip->setEnabled (! on);                         // chips paint the grid
    repaint();
    if (onViewChanged) onViewChanged (on);
}

void DrumEditor::editText (int row)
{
    setTextView (true);
    text.focusRow (row);
}

void DrumEditor::dropChip (int voice, juce::Point<int> screen)
{
    const auto p = grid.getLocalPoint (nullptr, screen);
    const int step = grid.isVisible() && grid.getLocalBounds().contains (p) ? grid.stepAtX (p.x) : -1;
    if (step < 0)
        return;
    auto s = ctx.processor.getSequencer();
    if (voice >= vibe::kDrumVoices)                       // the Eraser dropped on a hit clears it
    {
        const int row = juce::jlimit (0, vibe::kDrumVoices - 1, (int) ((float) p.y / ((float) grid.getHeight() / (float) vibe::kDrumVoices)));
        if (vibe::paintCell (s.drums, row, step, true))
            ctx.processor.editSequencer (s, "Erase drums");
        return;
    }
    const auto name = juce::String (vibe::drumVoiceName (voice));
    if (s.drums.lines[(size_t) voice].active())
    {
        ctx.toast (name + " plays a pattern line - click its row to put it on the grid first");
        return;
    }
    if (! vibe::paintCell (s.drums, voice, step, false))
        return;                                          // a hit is there already
    ctx.processor.editSequencer (s, "Drums: " + name.toLowerCase() + " on step " + juce::String (step + 1));
    if (! s.drums.enabled)
        ctx.toast (name + " on step " + juce::String (step + 1) + " - turn the drum lane on (its dot in Tracks) to hear it");
}

void DrumEditor::showFillMenu (int row)
{
    const auto& d = ctx.processor.getSequencer().drums;
    const auto name = juce::String (vibe::drumVoiceName (row));
    const int perBar = vibe::drumStepsPerBar (d);
    juce::PopupMenu m, spread;
    m.addSectionHeader ("Fill " + name.toLowerCase());
    // A fill the lane's rate has no steps for (off-beats on 1/8T) would only clear the row: it is greyed out.
    auto lands = [&d, row] (vibe::DrumFill f)
    {
        auto trial = d;
        vibe::fillRow (trial, row, f);
        for (int k = 0; k < juce::jlimit (1, vibe::kMaxSteps, trial.length); ++k)
            if (trial.vel[(size_t) row][(size_t) k] > 0) return true;
        return false;
    };
    m.addItem (1, "Every beat", lands (vibe::DrumFill::EveryBeat));
    m.addItem (2, "Backbeat (2 and 4)", lands (vibe::DrumFill::Backbeat));
    m.addItem (3, "Off-beats", lands (vibe::DrumFill::OffBeats));
    m.addItem (4, "Every 8th", lands (vibe::DrumFill::Every8th));
    m.addItem (5, "Every 16th", lands (vibe::DrumFill::Every16th));
    // Spread k in n (Euclid): n picks the span, k the hits in it; the pattern repeats every n steps.
    for (int n = 2; n <= 16; ++n)
    {
        juce::PopupMenu in;
        for (int k = 1; k <= n; ++k)
            in.addItem (10000 + n * 100 + k, juce::String (k) + (k == 1 ? " hit" : " hits"));
        spread.addSubMenu ("in " + juce::String (n) + " steps", in);
    }
    m.addSubMenu ("Spread k hits in n steps", spread);
    m.addItem (7, "Copy bar 1 to every bar", juce::jlimit (1, vibe::kMaxSteps, d.length) > perBar && ! d.lines[(size_t) row].active());
    m.addSeparator();
    m.addItem (8, "Clear");
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&fills[(size_t) row]),
                     [safe = juce::Component::SafePointer<DrumEditor> (this), row, name] (int r)
    {
        if (safe == nullptr || r == 0) return;
        using F = vibe::DrumFill;
        static const std::pair<F, const char*> plain[] { { F::EveryBeat, "every beat" }, { F::Backbeat, "backbeat" },
                                                         { F::OffBeats, "off-beats" }, { F::Every8th, "every 8th" },
                                                         { F::Every16th, "every 16th" } };
        auto s = safe->ctx.processor.getSequencer();
        juce::String what;
        bool done = false;
        if (r >= 1 && r <= 5) { done = vibe::fillRow (s.drums, row, plain[r - 1].first); what = plain[r - 1].second; }
        else if (r == 7) { done = vibe::fillRow (s.drums, row, F::CopyBar1); what = "copy bar 1"; }
        else if (r == 8) { done = vibe::fillRow (s.drums, row, F::Clear); what = "clear"; }
        else if (r >= 10000)
        {
            const int n = (r - 10000) / 100, k = (r - 10000) % 100;
            done = vibe::fillRow (s.drums, row, F::Spread, k, n);
            what = juce::String (k) + " in " + juce::String (n);
        }
        if (! done)
            return;
        safe->ctx.processor.editSequencer (s, "Drums " + name.toLowerCase() + " fill: " + what);   // one undo step ("Undo Fill")
        if (! s.drums.enabled)
            safe->ctx.toast (name + " filled - turn the drum lane on (its dot in Tracks) to hear it");
    });
}

void DrumEditor::timerCallback()
{
    const auto& d = ctx.processor.getSequencer().drums;
    const int page = grid.stepPages().page * 1000 + juce::jlimit (1, vibe::kMaxSteps, d.length);
    if (page != lastPage)
    {
        lastPage = page;
        repaint (getLocalBounds().removeFromTop (sizes::drumChipsH));
    }
}

void DrumEditor::resized()
{
    auto r = getLocalBounds();
    auto top = r.removeFromTop (sizes::drumChipsH);
    r.removeFromTop (sizes::drumChipGap);
    for (auto& chip : chips)
    {
        chip->setBounds (top.removeFromLeft (sizes::drumChipW));
        top.removeFromLeft (sizes::drumChipGap);
    }
    grid.setBounds (r);
    text.setBounds (r);
    for (int row = 0; row < vibe::kDrumVoices; ++row)
    {
        const auto label = grid.labelBounds (row) + grid.getPosition();
        fills[(size_t) row].setBounds (label.withLeft (label.getRight() - sizes::drumFillW)
                                            .withSizeKeepingCentre (sizes::drumFillW, juce::jmin (sizes::drumFillH, label.getHeight() - 2)));
    }
}

void DrumEditor::paint (juce::Graphics& g)
{
    // Right of the chips: the step pages of a 64-step pattern, else what the chips do (or which one paints).
    const auto& d = ctx.processor.getSequencer().drums;
    const int n = juce::jlimit (1, vibe::kMaxSteps, d.length);
    auto area = getLocalBounds().removeFromTop (sizes::drumChipsH).toFloat();
    if (! chips.empty())
        area = area.withLeft ((float) chips.back()->getRight() + (float) sizes::gap);
    if (grid.stepPages().paged (n) && ! textView())
    {
        grid.stepPages().drawLabel (g, area.removeFromRight (juce::jmin (area.getWidth(), sizes::drumPagesW)), n);
        area.removeFromRight ((float) sizes::gap);
    }
    g.setFont (font (sizes::vibeFieldLabelFont));
    if (pickedVoice >= 0)
    {
        g.setColour (colours::amber);
        g.drawText (pickedVoice < vibe::kDrumVoices ? "Painting " + juce::String (vibe::drumVoiceName (pickedVoice)).toLowerCase()
                                                       + ": click or drag across steps" + dot + "Esc stops"
                                                    : "Erasing: click or drag across hits" + dot + "Esc stops",
                    area, juce::Justification::centredLeft, true);
    }
    else if (! grid.stepPages().paged (n) || textView())  // the step pages need the room
    {
        g.setColour (colours::textDim);
        g.drawText (textView() ? juce::String ("Chips paint the grid: Text view off to use them")
                               : juce::String ("Drag a chip onto a step, or click it and paint"),
                    area, juce::Justification::centredLeft, true);
    }
}

//==============================================================================
ChordGuide::ChordGuide (UiContext& c) : Panel (c, "Next chord", std::nullopt, colours::green)
{
    lastSerial = ctx.processor.playedChordSerial();
    refresh();
    startTimerHz (10);
}

int ChordGuide::keyFor (const theory::Chord& c) const
{
    const int key = keyNow (ctx);
    const auto scale = scaleNow (ctx);
    const int mode = choiceOf (ctx, P::VibeChords);
    const int degree = theory::degreeOf (c.root, key, scale);
    if (mode == 2)
    {
        // White keys = degrees: C = I, D = ii ... in the C4 octave; black keys = borrowed chords.
        static const int whiteKeys[] { 60, 62, 64, 65, 67, 69, 71 };
        static const int blackKeys[] { 61, 63, 66, 68, 70 };
        const auto diatonic = theory::diatonicChord (key, scale, std::max (0, degree));
        if (degree >= 0 && diatonic.isMinor() == c.isMinor())
            return whiteKeys[degree];
        for (int b = 0; b < 5; ++b)
        {
            const auto bc = theory::blackKeyChord (key, scale, b);
            if (bc.root == c.root && bc.isMinor() == c.isMinor())
                return blackKeys[b];
        }
        return -1;
    }
    // Any key / off: the chord's root near middle C.
    return 60 + ((c.root - 60) % 12 + 12) % 12;
}

void ChordGuide::timerCallback()
{
    const int serial = ctx.processor.playedChordSerial();
    const int key = keyNow (ctx), scale = (int) scaleNow (ctx), mode = choiceOf (ctx, P::VibeChords);
    if (serial != lastSerial)
    {
        lastSerial = serial;
        const auto played = ctx.processor.lastPlayedChord();
        theory::Chord c;
        if (played.mask != 0 && theory::identifyChord (played.mask, played.lowest, c))
        {
            if (history.empty() || ! (history.back().root == c.root && history.back().isMinor() == c.isMinor()))
                history.push_back (c);
            if (history.size() > 8) history.erase (history.begin());
        }
        refresh();
    }
    else if (key != lastKey || scale != lastScale || mode != lastMode)
        refresh();

    if (! auditionNotes.empty() && juce::Time::getMillisecondCounterHiRes() > auditionOffAt)
    {
        for (int n : auditionNotes) ctx.processor.getUiNotes().push (n, 0, false);
        auditionNotes.clear();
    }
}

void ChordGuide::refresh()
{
    lastKey = keyNow (ctx);
    lastScale = (int) scaleNow (ctx);
    lastMode = choiceOf (ctx, P::VibeChords);
    suggestions = theory::suggestNext (lastKey, (Scale) lastScale, history, genre, 6);

    // Light up the keys for the top three ideas.
    const juce::Colour colours3[] { colours::green, colours::cyan, colours::violet };
    std::vector<std::pair<int, juce::Colour>> keys;
    if (value (ctx, P::VibeOn) >= 0.5f)
        for (size_t i = 0; i < suggestions.size() && i < 3; ++i)
            if (const int k = keyFor (suggestions[i].chord); k >= 0)
                keys.push_back ({ k, colours3[i] });
    ctx.highlightKeys (keys);
    resized();
    repaint();
}

void ChordGuide::audition (const theory::Chord& c)
{
    for (int n : auditionNotes) ctx.processor.getUiNotes().push (n, 0, false);
    auditionNotes.clear();
    // With one-finger chords on, press the one key that plays this chord (as the user would);
    // otherwise play the triad itself.
    int notes[8];
    int n = 0;
    const int single = keyFor (c);
    if (value (ctx, P::VibeOn) >= 0.5f && choiceOf (ctx, P::VibeChords) != 0 && single >= 0)
        notes[n++] = single;
    else
        n = theory::voice (c, theory::Voicing::Triad, 60, nullptr, 0, notes, 8);
    for (int i = 0; i < n; ++i)
    {
        ctx.processor.getUiNotes().push (notes[i], 90, true);
        auditionNotes.push_back (notes[i]);
    }
    auditionOffAt = juce::Time::getMillisecondCounterHiRes() + 650.0;
}

void ChordGuide::resized()
{
    chips.clear();
    plusButtons.clear();
    auto area = getContentArea().withTrimmedBottom (18);
    const int n = (int) suggestions.size();
    if (n == 0) return;
    const int cols = 3, rows = (n + cols - 1) / cols;
    const int w = (area.getWidth() - (cols - 1) * 6) / cols, h = std::min (54, (area.getHeight() - (rows - 1) * 6) / std::max (1, rows));
    for (int i = 0; i < n; ++i)
    {
        juce::Rectangle<int> r (area.getX() + (i % cols) * (w + 6), area.getY() + (i / cols) * (h + 6), w, h);
        chips.push_back (r);
        plusButtons.push_back (r.withLeft (r.getRight() - 22).withHeight (22).translated (-3, 3));
    }
}

void ChordGuide::paint (juce::Graphics& g)
{
    Panel::paint (g);
    const int key = keyNow (ctx);
    const auto scale = scaleNow (ctx);
    // Chord cards (SPEC 8.4): numeral + function, the chord name large, its notes in mono, the
    // emotional tag, click = audition, "+" = add to the chord track. Tonic cards have a cyan
    // outline, dominant cards a magenta one; the top idea is marked.
    for (size_t i = 0; i < chips.size() && i < suggestions.size(); ++i)
    {
        const auto& s = suggestions[i];
        const auto r = chips[i].toFloat();
        const int interval = ((s.chord.root - key) % 12 + 12) % 12;
        const bool tonic = interval == 0, dominant = interval == 7 || interval == 11;
        const juce::String function = s.chord.borrowed ? "borrowed" : tonic ? "tonic" : dominant ? "dominant"
                                    : (interval == 5 || interval == 2) ? "subdominant" : (interval == 10 ? "subtonic" : "colour");
        chassis::drawTactile (g, r, false, false, false);
        if (tonic || dominant)
        {
            g.setColour (tonic ? colours::cyan : colours::magenta);
            g.drawRoundedRectangle (r.reduced (0.5f), sizes::corner, 1.5f);
        }

        auto text = chips[i].reduced (8, 4).withTrimmedRight (22);
        auto top = text.removeFromTop (text.getHeight() / 2);
        g.setColour (colours::text);
        g.setFont (type::preset (15.0f));
        const float nameW = juce::GlyphArrangement::getStringWidth (type::preset (15.0f), s.name) + 8.0f;
        g.drawText (s.name, top.removeFromLeft ((int) nameW), juce::Justification::centredLeft);
        g.setFont (type::value (10.0f));
        g.setColour (s.chord.borrowed ? colours::amber : colours::textDim);
        g.drawText (s.roman + dot + function, top, juce::Justification::centredLeft, true);

        // Notes of the chord (mono), spelled from the root's letter (a third is two letters up...),
        // so E major reads E G# B, not E Ab B.
        juce::StringArray notes;
        {
            static const char letters[] { 'C', 'D', 'E', 'F', 'G', 'A', 'B' };
            static constexpr int letterPc[] { 0, 2, 4, 5, 7, 9, 11 };
            const auto rootName = s.chord.nameIn (key, scale);
            int rootLetter = 0;
            for (int l = 0; l < 7; ++l)
                if (rootName.startsWithChar (letters[l])) rootLetter = l;
            for (int t = 0; t < 4; ++t)
            {
                if (t == 3 && s.chord.seventh() == 0) break;
                const int semis = t == 0 ? 0 : s.chord.tones[(size_t) t];
                const int pc = (s.chord.root + semis) % 12;
                const int letter = (rootLetter + 2 * t) % 7;
                const int diff = ((pc - letterPc[letter]) % 12 + 12) % 12;
                static const char* const accidentals[] { "", "#", "##", "", "", "", "", "", "", "", "bb", "b" };
                notes.add (juce::String::charToString ((juce::juce_wchar) letters[letter]) + accidentals[diff]);
            }
        }
        g.setFont (type::value (10.0f));
        g.setColour (colours::text.withAlpha (0.85f));
        const auto notesText = notes.joinIntoString (" ");
        const float notesW = juce::GlyphArrangement::getStringWidth (type::value (10.0f), notesText) + 10.0f;
        g.drawText (notesText, text.removeFromLeft ((int) notesW), juce::Justification::centredLeft);
        g.setFont (type::label (10.0f));
        g.setColour (colours::violet);
        g.drawText (s.tags.joinIntoString (dot), text, juce::Justification::centredLeft, true);
        if (i == 0)
        {
            g.setColour (colours::amber);
            g.fillEllipse (r.getRight() - 30.0f, r.getY() + 5.0f, 4.0f, 4.0f);        // top idea
        }

        // "+" adds to the chord track
        const auto plus = plusButtons[i].toFloat();
        chassis::drawInset (g, plus, plus.getHeight() * 0.5f);
        g.setColour (colours::cyan);
        g.setFont (type::value (12.0f));
        g.drawText ("+", plus, juce::Justification::centred);
    }

    auto footer = getContentArea().removeFromBottom (16);
    g.setFont (type::label (10.5f));
    g.setColour (colours::textDim);
    juce::String hint;
    if (value (ctx, P::VibeOn) < 0.5f)
        hint = "Turn Vibe on to light up the keys to press";
    else if (history.empty())
        hint = "Play a chord - suggestions follow what you play";
    else
        hint = "Last: " + history.back().nameIn (key, scale) + " (" + history.back().roman (key, scale) + ")   -   glowing keys = top ideas, click to hear";
    g.drawText (hint, footer, juce::Justification::centredLeft, true);
}

void ChordGuide::mouseDown (const juce::MouseEvent& e)
{
    for (size_t i = 0; i < chips.size() && i < suggestions.size(); ++i)
    {
        if (plusButtons[i].contains (e.getPosition()))
        {
            // Add to the chord track (next slot).
            auto p = ctx.processor.getSequencer();
            const auto value = (int8_t) theory::slotFor (suggestions[i].chord, keyNow (ctx), scaleNow (ctx));   // borrowed too
            if (p.numSlots < vibe::kMaxSlots) { p.slots[(size_t) p.numSlots] = value; ++p.numSlots; }
            else { for (int k = 0; k < vibe::kMaxSlots - 1; ++k) p.slots[(size_t) k] = p.slots[(size_t) k + 1]; p.slots[vibe::kMaxSlots - 1] = value; }
            ctx.processor.editSequencer (p, "Add " + suggestions[i].name);
            ctx.toast ("Added " + suggestions[i].name + " to the chord track");
            return;
        }
        if (chips[i].contains (e.getPosition()))
        {
            audition (suggestions[i].chord);
            history.push_back (suggestions[i].chord);
            if (history.size() > 8) history.erase (history.begin());
            refresh();
            return;
        }
    }
}

void ChordGuide::mouseUp (const juce::MouseEvent&) {}

//==============================================================================
TrackList::TrackList (UiContext& c, std::function<juce::File (int)> makeClip) : ctx (c)
{
    setTooltip ("Tracks: click a lane to edit it - the keys then play its sound. The dot switches it on / off, S solos it, the "
                "lock keeps it when Set vibe, Jam, Extract or a loaded vibe rewrite lanes, and the grip drags its 4-bar MIDI clip into Live.");
    getProperties().set ("helpTopic", "tracks");
    setWantsKeyboardFocus (true);
    for (int lane = 0; lane < kLaneCount; ++lane)
    {
        auto grip = std::make_unique<DragMidiButton> (ctx, juce::String(), [makeClip, lane] { return makeClip (lane); });
        grip->setTooltip ("Drag the " + vibe::laneSlotName (lane) + " lane's 4-bar MIDI clip into Live (click saves it)");
        grip->getProperties().set ("helpTopic", "lane_clip");
        addAndMakeVisible (*grip);
        grips.push_back (std::move (grip));

        // SEQ-4: level and pan (spec §4.1). A lane's own sound: 0 dB as made, up to +6 dB (as its sound row's Level); the kit:
        // its level (as the drum lane's Level setting).
        const auto name = vibe::laneSlotName (lane);
        auto& level = levels[(size_t) lane];
        auto& pan = pans[(size_t) lane];
        if (lane == kDrumsLane)
        {
            level.setRange (0.0, 1.0, 0.01);
            level.setDoubleClickReturnValue (true, 0.8);
            level.setTooltip ("Drums level: the volume of the built-in drum kit (the drum lane's Level). Double-click: 80%.");
        }
        else
        {
            level.setRange (0.0, 2.0);
            level.setSkewFactorFromMidPoint (1.0);
            level.setDoubleClickReturnValue (true, 1.0);
            level.setTooltip (name + " level: the volume of this lane's own sound (0 dB as it was made, up to +6 dB). Double-click: 0 dB.");
        }
        pan.setRange (-1.0, 1.0);
        pan.setDoubleClickReturnValue (true, 0.0);
        pan.setTooltip (name + " pan: where this lane's own sound sits, left to right. Double-click: centre.");
        level.onValueChange = [this, lane] { changeLevel (lane, (float) levels[(size_t) lane].getValue()); };
        pan.onValueChange = [this, lane] { changePan (lane, (float) pans[(size_t) lane].getValue()); };
        for (auto* s : { &level, &pan })
        {
            s->setSliderStyle (juce::Slider::LinearHorizontal);
            s->setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
            s->getProperties().set ("helpTopic", "track_mix");
            s->setScrollWheelEnabled (false);                // a wheel tick would be an undo step each
            s->onDragStart = [this] { ctx.processor.beginVibeGesture(); };   // a drag is one undo step
            s->onDragEnd = [this] { ctx.processor.endVibeGesture(); };
            addChildComponent (*s);
        }
    }
    lastSeq = ctx.processor.getSequencer();
    lastSounds = ctx.processor.getLaneSounds();
    updateMix();
    startTimerHz (10);
}

void TrackList::changeLevel (int lane, float value)
{
    if (lane == kDrumsLane)
    {
        auto s = ctx.processor.getSequencer();
        if (std::abs (s.drums.level - value) < 1.0e-6f)
            return;
        s.drums.level = value;
        ctx.processor.editSequencer (s, "Drums level");
        lastSeq = s;
    }
    else
    {
        auto sound = ctx.processor.getLaneSounds().lanes[(size_t) lane];
        if (! sound.own || std::abs (sound.level - value) < 1.0e-6f)
            return;
        sound.level = value;
        ctx.processor.setLaneSound (lane, sound, vibe::laneSlotName (lane) + " level");
        lastSounds = ctx.processor.getLaneSounds();
    }
    repaint (mixBounds (lane));
}

void TrackList::changePan (int lane, float value)
{
    if (lane == kDrumsLane)
        return;
    auto sound = ctx.processor.getLaneSounds().lanes[(size_t) lane];
    if (! sound.own || std::abs (sound.pan - value) < 1.0e-6f)
        return;
    sound.pan = value;
    ctx.processor.setLaneSound (lane, sound, vibe::laneSlotName (lane) + " pan");
    lastSounds = ctx.processor.getLaneSounds();
    repaint (mixBounds (lane));
}

void TrackList::updateMix()
{
    const auto& s = ctx.processor.getSequencer();
    const auto& sounds = ctx.processor.getLaneSounds();
    for (int lane = 0; lane < kLaneCount; ++lane)
    {
        auto& level = levels[(size_t) lane];
        auto& pan = pans[(size_t) lane];
        if (lane == kDrumsLane)
        {
            level.setVisible (s.drums.output != vibe::DrumOutput::MidiOut);
            pan.setVisible (false);                       // the kit has no pan
            level.setValue (s.drums.level, juce::dontSendNotification);
            continue;
        }
        const auto& sound = sounds.lanes[(size_t) lane];
        const bool show = sound.own && s.settings[(size_t) lane].output != vibe::LaneOutput::MidiOut;
        level.setVisible (show);
        pan.setVisible (show);
        level.setValue (sound.level, juce::dontSendNotification);
        pan.setValue (sound.pan, juce::dontSendNotification);
    }
}

juce::Rectangle<int> TrackList::rowBounds (int lane) const
{
    const int h = (getHeight() - sizes::vibeTrackRowGap * (kLaneCount - 1)) / kLaneCount;
    return { 0, lane * (h + sizes::vibeTrackRowGap), getWidth(), h };
}

namespace
{
    // A track row without its level / pan line (SEQ-4): the name, what it plays, and the dot and icons beside them.
    juce::Rectangle<int> trackTop (juce::Rectangle<int> row) { return row.withTrimmedBottom (sizes::vibeTrackMixH + sizes::vibeTrackRowGap); }
}

juce::Rectangle<int> TrackList::dotBounds (int lane) const
{
    const auto r = trackTop (rowBounds (lane));
    return { r.getX() + sizes::vibeTrackInset, r.getCentreY() - sizes::vibeTrackDot / 2, sizes::vibeTrackDot, sizes::vibeTrackDot };
}

juce::Rectangle<int> TrackList::gripBounds (int lane) const
{
    const auto r = trackTop (rowBounds (lane));
    return { r.getRight() - sizes::vibeTrackInset - sizes::vibeIconW, r.getCentreY() - sizes::vibeIconW / 2, sizes::vibeIconW, sizes::vibeIconW };
}

juce::Rectangle<int> TrackList::mixBounds (int lane) const
{
    const auto r = rowBounds (lane);
    const int left = dotBounds (lane).getRight() + sizes::vibeTrackTextGap;
    return { left, r.getBottom() - sizes::vibeTrackMixH - sizes::vibeTrackRowGap, r.getRight() - sizes::vibeTrackInset - left, sizes::vibeTrackMixH };
}

juce::Rectangle<int> TrackList::lockBounds (int lane) const
{
    return gripBounds (lane).translated (-(sizes::vibeIconW + sizes::vibeTrackRowGap), 0);
}

juce::Rectangle<int> TrackList::soloBounds (int lane) const
{
    const auto lock = lockBounds (lane);
    return { lock.getX() - sizes::vibeTrackRowGap - sizes::vibeSoloW, lock.getCentreY() - sizes::vibeSoloW / 2, sizes::vibeSoloW, sizes::vibeSoloW };
}

void TrackList::resized()
{
    for (int lane = 0; lane < kLaneCount; ++lane)
    {
        grips[(size_t) lane]->setBounds (gripBounds (lane));
        // The level line: [level slider][-2.1 dB] [pan slider][L20]; the drums have no pan.
        auto mix = mixBounds (lane);
        auto panArea = mix.removeFromRight (sizes::vibeTrackPanW + sizes::vibeTrackPanValueW);
        pans[(size_t) lane].setBounds (panArea.removeFromLeft (sizes::vibeTrackPanW));
        mix.removeFromRight (sizes::vibeTrackValueW);
        levels[(size_t) lane].setBounds (mix);
    }
}

void TrackList::select (int lane, bool moveKeys)
{
    selected = juce::jlimit (0, kLaneCount - 1, lane);
    updateMix();
    repaint();
    if (onSelect)
        onSelect (selected);
    if (moveKeys && onKeys)
        onKeys (selected);
}

void TrackList::timerCallback()
{
    const auto& s = ctx.processor.getSequencer();
    const auto& sounds = ctx.processor.getLaneSounds();
    if (! (s == lastSeq) || ! (sounds == lastSounds) || ctx.processor.currentDrumKit() != lastKit)
    {
        lastSeq = s;
        lastSounds = sounds;
        lastKit = ctx.processor.currentDrumKit();
        updateMix();
        repaint();
    }
}

namespace
{
    // A padlock: closed and amber when locked, open and dim when not.
    void drawLock (juce::Graphics& g, juce::Rectangle<float> r, bool locked)
    {
        const auto body = r.withSizeKeepingCentre (10.0f, 8.0f).translated (0.0f, 2.5f);
        const float cx = body.getCentreX(), rx = 3.0f, legTop = body.getY() - 3.0f;
        juce::Path shackle;
        shackle.startNewSubPath (cx - rx, body.getY());
        shackle.lineTo (cx - rx, legTop);
        shackle.addCentredArc (cx, legTop, rx, rx, 0.0f, -juce::MathConstants<float>::halfPi, juce::MathConstants<float>::halfPi, false);
        shackle.lineTo (cx + rx, locked ? body.getY() : legTop + 1.0f);
        g.setColour (locked ? colours::amber : colours::textDim);
        g.strokePath (shackle, juce::PathStrokeType (1.4f));
        if (locked)
            g.fillRoundedRectangle (body, 1.5f);
        else
            g.drawRoundedRectangle (body, 1.5f, 1.2f);
    }

    // Solo (SEQ-2): an "S" key, amber when on.
    void drawSolo (juce::Graphics& g, juce::Rectangle<float> r, bool on)
    {
        const auto box = r.reduced (2.0f);
        g.setColour (on ? colours::amber : colours::outline);
        if (on) g.fillRoundedRectangle (box, 3.0f);
        else g.drawRoundedRectangle (box, 3.0f, 1.2f);
        g.setColour (on ? colours::background : colours::textDim);
        g.setFont (font (sizes::vibeTrackInfoFont, true));
        g.drawText ("S", box, juce::Justification::centred, false);
    }

    // The keys play this lane (SEQ-2): a small keyboard - three white keys and two black ones.
    void drawKeysMark (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour colour)
    {
        const auto kb = r.withSizeKeepingCentre (sizes::vibeKeysMarkW, sizes::vibeKeysMarkH);
        g.setColour (colour);
        g.drawRoundedRectangle (kb, 1.5f, 1.1f);
        const float w = kb.getWidth() / 3.0f;
        for (int k = 1; k < 3; ++k)
        {
            g.drawVerticalLine (juce::roundToInt (kb.getX() + w * (float) k), kb.getY(), kb.getBottom());
            g.fillRect (juce::Rectangle<float> (kb.getX() + w * (float) k - 1.5f, kb.getY(), 3.0f, kb.getHeight() * 0.55f));
        }
    }
}

void TrackList::paint (juce::Graphics& g)
{
    const auto& s = ctx.processor.getSequencer();
    const auto& sounds = ctx.processor.getLaneSounds();
    for (int lane = 0; lane < kLaneCount; ++lane)
    {
        const bool drumLane = lane == kDrumsLane;
        const auto r = rowBounds (lane).toFloat();
        const bool enabled = drumLane ? s.drums.enabled : s.settings[(size_t) lane].enabled;
        const bool sel = lane == selected;
        const auto accent = laneColour (lane);
        chassis::drawTactile (g, r, false, sel, false);
        if (sel)
        {
            g.setColour (accent);
            g.drawRoundedRectangle (r.reduced (0.75f), sizes::corner, 1.5f);
            g.fillRoundedRectangle (r.withWidth (3.0f).reduced (0.0f, 6.0f), 1.5f);
        }

        const auto d = dotBounds (lane).toFloat().reduced (3.0f);      // the lane's on / off switch
        g.setColour (enabled ? accent : colours::textDisabled);
        if (enabled) g.fillEllipse (d);
        else g.drawEllipse (d, 1.2f);

        auto text = trackTop (rowBounds (lane)).toFloat().withLeft ((float) (dotBounds (lane).getRight() + sizes::vibeTrackTextGap))
                        .withRight ((float) soloBounds (lane).getX() - 4.0f).reduced (0.0f, 3.0f);
        g.setColour (enabled ? colours::text : colours::textDim);
        const auto nameFont = font (sizes::vibeTrackNameFont, true);
        g.setFont (nameFont);
        const auto nameLine = text.removeFromTop (text.getHeight() * 0.5f);
        const auto name = vibe::laneSlotName (lane);
        g.drawText (name, nameLine, juce::Justification::centredLeft, true);
        if (sounds.keys == lane)                          // the keys play this lane's sound
        {
            const float nameW = juce::GlyphArrangement::getStringWidth (nameFont, name);
            drawKeysMark (g, nameLine.withLeft (nameLine.getX() + nameW + sizes::vibeKeysMarkGap).withWidth (sizes::vibeKeysMarkSlot), accent);
        }
        const bool midiOnly = drumLane ? s.drums.output == vibe::DrumOutput::MidiOut : s.settings[(size_t) lane].output == vibe::LaneOutput::MidiOut;
        g.setColour (midiOnly ? colours::amber.withAlpha (enabled ? 0.9f : 0.5f) : colours::textDim);
        g.setFont (font (sizes::vibeTrackInfoFont));
        g.drawText (laneSoundLabel (s, sounds, lane), text, juce::Justification::centredLeft, true);

        drawSolo (g, soloBounds (lane).toFloat(), sounds.solo[(size_t) lane]);
        drawLock (g, lockBounds (lane).toFloat(), s.locked[(size_t) lane]);

        // SEQ-4: the level line - its values beside the sliders, "Main" for a lane on the main sound (real values only).
        auto mix = mixBounds (lane);
        g.setFont (font (sizes::vibeTrackMixFont));
        g.setColour (colours::textDim);
        const auto& level = levels[(size_t) lane];
        if (level.isVisible())
        {
            const auto value = juce::Rectangle<int> (level.getRight(), mix.getY(), sizes::vibeTrackValueW, mix.getHeight());
            g.drawText (drumLane ? juce::String (juce::roundToInt (s.drums.level * 100.0f)) + "%" : levelText (sounds.lanes[(size_t) lane].level),
                        value.reduced (sizes::vibeTrackValuePad, 0), juce::Justification::centredLeft, false);
            if (pans[(size_t) lane].isVisible())
                g.drawText (panText (sounds.lanes[(size_t) lane].pan),
                            juce::Rectangle<int> (pans[(size_t) lane].getRight(), mix.getY(), sizes::vibeTrackPanValueW, mix.getHeight()).reduced (sizes::vibeTrackValuePad, 0),
                            juce::Justification::centredLeft, false);
        }
        else if (! midiOnly)
            g.drawText ("Level: Main", mix, juce::Justification::centredLeft, true);   // spec §4.1: a lane on the main sound
    }
}

void TrackList::mouseMove (const juce::MouseEvent& e)
{
    for (int lane = 0; lane < kLaneCount; ++lane)
    {
        if (! rowBounds (lane).contains (e.getPosition()))
            continue;
        const auto name = vibe::laneSlotName (lane);
        const bool locked = ctx.processor.getSequencer().locked[(size_t) lane];
        if (soloBounds (lane).contains (e.getPosition()))
        {
            setTooltip (ctx.processor.getLaneSounds().solo[(size_t) lane] ? "Unsolo " + name
                                                                          : "Solo " + name + ": only the soloed lanes play (their sound and their MIDI)");
            getProperties().set ("helpTopic", "lane_solo");
        }
        else if (lockBounds (lane).contains (e.getPosition()))
        {
            setTooltip (locked ? "Unlock " + name + ": actions that rewrite lanes may change it again"
                               : "Lock " + name + ": Set vibe, Jam, Extract and a loaded vibe keep this lane (your own edits still work)");
            getProperties().set ("helpTopic", "lane_lock");
        }
        else if (dotBounds (lane).expanded (4).contains (e.getPosition()))
        {
            setTooltip ("Switch the " + name + " lane on / off");
            getProperties().set ("helpTopic", "tracks");
        }
        else
        {
            setTooltip ("Edit the " + name + " lane (the keys play its sound)");
            getProperties().set ("helpTopic", "tracks");
        }
        return;
    }
}

void TrackList::mouseDown (const juce::MouseEvent& e)
{
    for (int lane = 0; lane < kLaneCount; ++lane)
    {
        if (! rowBounds (lane).contains (e.getPosition()))
            continue;
        const auto name = vibe::laneSlotName (lane);
        if (soloBounds (lane).expanded (1).contains (e.getPosition()))
        {
            ctx.processor.setLaneSolo (lane, ! ctx.processor.getLaneSounds().solo[(size_t) lane]);
            repaint();
            return;                                       // a solo does not change the lane you edit
        }
        bool onRow = false;                               // the row itself, not its dot or lock: the keys follow (I5)
        if (lockBounds (lane).expanded (2).contains (e.getPosition()))
        {
            auto s = ctx.processor.getSequencer();
            const bool lock = ! s.locked[(size_t) lane];
            s.locked[(size_t) lane] = lock;
            ctx.processor.editSequencer (s, (lock ? "Lock " : "Unlock ") + name);
            ctx.toast (lock ? name + " locked - Set vibe, Jam, Extract and loaded vibes keep it; your own edits still work"
                            : name + " unlocked");
        }
        else if (dotBounds (lane).expanded (4).contains (e.getPosition()))
        {
            auto s = ctx.processor.getSequencer();
            bool& on = lane == kDrumsLane ? s.drums.enabled : s.settings[(size_t) lane].enabled;
            on = ! on;
            ctx.processor.editSequencer (s, name + (on ? " on" : " off"));
            ctx.toast (name + (on ? " on" : " off"));
        }
        else
            onRow = true;
        select (lane, onRow);
        repaint();
        return;
    }
}

//==============================================================================
LaneEditor::LaneEditor (UiContext& c) : ctx (c), settings (c), steps (c), drums (c)
{
    getProperties().set ("card", true);                  // the page draws its shadow
    getProperties().set ("helpTopic", "lane_editor");
    addAndMakeVisible (settings);
    addAndMakeVisible (steps);
    addChildComponent (drums);
    // SEQ-4: the drum grid as pattern lines, under the grid (in the drum lane's sound row).
    textView.setClickingTogglesState (true);
    textView.getProperties().set ("helpTopic", "drum_text");
    textView.setTooltip ("Text view: each drum row as a pattern line you can type (kick ~ snare ~, hat*8, rim(3,8)...); a line the grid "
                         "holds goes on the grid, any other plays as a line row. Click again for the grid.");
    textView.onClick = [this] { drums.setTextView (textView.getToggleState()); };
    drums.onViewChanged = [this] (bool on) { textView.setToggleState (on, juce::dontSendNotification); repaint (soundArea()); };
    addChildComponent (textView);
    for (auto* b : { &undo, &redo })
    {
        b->getProperties().set ("helpTopic", "vibe_undo");
        addAndMakeVisible (*b);
    }
    undo.onClick = [this]
    {
        if (! ctx.processor.undoVibe() && ctx.processor.editingLane() >= 0)
            ctx.toast ("A lane sound is open in SOUND - Done or Cancel first, then Undo");
        updateUndo();
    };
    redo.onClick = [this] { ctx.processor.redoVibe(); updateUndo(); };

    // SEQ-3: the sound row.
    soundButton.getProperties().set ("helpTopic", "lane_sound");
    soundButton.onClick = [this] { if (onSoundMenu) onSoundMenu (soundButton); };
    editButton.getProperties().set ("helpTopic", "lane_edit");
    editButton.onClick = [this]
    {
        const int l = lane();
        if (ctx.processor.editingLane() == l)
        {
            ctx.selectPage (0);                          // already open: show it
            return;
        }
        juce::String why;
        if (! ctx.processor.beginLaneEdit (l, &why))
        {
            ctx.toast (why);
            return;
        }
        ctx.selectPage (0);
        ctx.toast ("Editing the " + vibe::laneSlotName (l) + " sound: SOUND, MOD and FX show it - Done keeps it, Cancel puts it back");
    };
    for (auto* b : { &soundButton, &editButton })
        addChildComponent (*b);

    level.setRange (0.0, 2.0);
    level.setSkewFactorFromMidPoint (1.0);               // 0 dB in the middle
    level.setDoubleClickReturnValue (true, 1.0);
    level.setTooltip ("Level: the volume of this lane's own sound (0 dB as it was made, up to +6 dB). Double-click: 0 dB.");
    level.onValueChange = [this] { const auto v = (float) level.getValue(); changeSound ("level", [v] (vibe::LaneSound& s) { s.level = v; }); };
    pan.setRange (-1.0, 1.0);
    pan.setDoubleClickReturnValue (true, 0.0);
    pan.setTooltip ("Pan: where this lane's own sound sits, left to right. Double-click: centre.");
    pan.onValueChange = [this] { const auto v = (float) pan.getValue(); changeSound ("pan", [v] (vibe::LaneSound& s) { s.pan = v; }); };
    for (auto* s : { &level, &pan })
        s->setSliderStyle (juce::Slider::LinearHorizontal);
    for (int m = 0; m < kNumMacros; ++m)
    {
        auto& k = macros[(size_t) m];
        const auto macro = P::MacroEnergy + m;
        k.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
        k.setRange (0.0, 1.0);
        k.setDoubleClickReturnValue (true, 0.5);
        k.setTooltip (spec (macro).name + ": this macro of the lane's own sound (the MACROS strip below moves the main sound's). "
                      "Double-click: the middle.");
        k.onValueChange = [this, &k, macro]
        {
            const auto v = (float) k.getValue();
            changeSound (spec (macro).name.toLowerCase(), [macro, v] (vibe::LaneSound& s) { s.patch[macro] = v; });
        };
    }
    for (auto* s : { &level, &pan })
    {
        s->setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        s->getProperties().set ("helpTopic", "lane_quick");
        s->onDragStart = [this] { ctx.processor.beginVibeGesture(); };   // a drag is one undo step
        s->onDragEnd = [this] { ctx.processor.endVibeGesture(); };
        addChildComponent (*s);
    }
    for (auto& k : macros)
    {
        k.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        k.getProperties().set ("helpTopic", "lane_quick");
        k.onDragStart = [this] { ctx.processor.beginVibeGesture(); };
        k.onDragEnd = [this] { ctx.processor.endVibeGesture(); };
        addChildComponent (k);
    }

    lastSeq = ctx.processor.getSequencer();
    lastSounds = ctx.processor.getLaneSounds();
    updateUndo();
    updateSoundRow();
    startTimerHz (10);
}

void giveLaneSound (UiContext& ctx, int lane, vibe::LaneSound sound)
{
    lane = juce::jlimit (0, vibe::kLanes - 1, lane);
    const auto name = vibe::laneSlotName (lane);
    if (ctx.processor.editingLane() == lane)
    {
        ctx.toast (name + "'s sound is open in SOUND - Done or Cancel first");
        return;
    }
    const auto& now = ctx.processor.getLaneSounds().lanes[(size_t) lane];
    sound.level = now.level;                               // the lane keeps its level and pan
    sound.pan = now.pan;
    const auto soundName = sound.name.isNotEmpty() ? sound.name : juce::String ("its own sound");
    ctx.processor.setLaneSound (lane, sound, name + " sound: " + soundName);
    ctx.toast (name + " plays " + soundName + " now - Undo on VIBE takes it back");
}

void LaneEditor::changeSound (const juce::String& what, const std::function<void (vibe::LaneSound&)>& edit)
{
    const int l = lane();
    if (l < 0 || l >= vibe::kLanes)
        return;
    auto s = ctx.processor.getLaneSounds().lanes[(size_t) l];
    if (! s.own)
        return;
    edit (s);
    ctx.processor.setLaneSound (l, s, vibe::laneSlotName (l) + " " + what);
    lastSounds = ctx.processor.getLaneSounds();
    repaint (soundArea());
}

void LaneEditor::updateSoundRow()
{
    const int l = lane();
    const auto& s = ctx.processor.getSequencer();
    const bool melodic = l >= 0 && l < vibe::kLanes;
    const bool midiOnly = melodic && s.settings[(size_t) l].output == vibe::LaneOutput::MidiOut;
    const bool editing = melodic && ctx.processor.editingLane() == l;
    const auto sound = melodic ? ctx.processor.getLaneSounds().lanes[(size_t) l] : vibe::LaneSound {};
    soundButton.setVisible (melodic && ! midiOnly);
    editButton.setVisible (melodic && ! midiOnly);
    quickVisible = melodic && ! midiOnly && sound.own;
    level.setVisible (quickVisible);
    pan.setVisible (quickVisible);
    for (auto& k : macros)
        k.setVisible (quickVisible);
    lastEditing = ctx.processor.editingLane();
    if (! melodic)
        return;
    const auto name = vibe::laneSlotName (l);
    soundButton.setButtonText ((sound.own ? (sound.name.isNotEmpty() ? sound.name : juce::String ("Own sound")) : juce::String ("Main sound"))
                               + downArrow);
    soundButton.setTooltip ("Sound: what the " + name + " lane plays - Main sound, Browse, Generate, Copy main sound or a recent sound");
    soundButton.setEnabled (! editing);
    editButton.setButtonText (editing ? "Open in SOUND" : "Edit in SOUND");
    editButton.setEnabled (sound.own);
    editButton.setTooltip (! sound.own ? "Edit in SOUND: give the " + name + " lane its own sound first (Sound: Copy main sound, Browse or "
                                         "Generate) - on Main sound it plays the SOUND page as it is"
                           : editing ? "Show the " + name + " sound on the SOUND page (Done / Cancel in the banner at the top)"
                                     : "Edit in SOUND: the " + name + " lane's own sound on SOUND, MOD and FX with every control; Done "
                                       "keeps the changes, Cancel puts it back");
    level.setValue (sound.level, juce::dontSendNotification);
    pan.setValue (sound.pan, juce::dontSendNotification);
    for (int m = 0; m < kNumMacros; ++m)
    {
        macros[(size_t) m].setValue (sound.patch[P::MacroEnergy + m], juce::dontSendNotification);
        macros[(size_t) m].setEnabled (! editing);       // while it is open in SOUND the MACROS strip moves them
    }
}

void LaneEditor::setLane (int lane)
{
    settings.setLane (lane);
    const bool drumLane = lane == kDrumsLane;
    drums.setVisible (drumLane);
    textView.setVisible (drumLane);
    if (! drumLane)
        drums.pick (-1);                                  // a picked chip does not wait for the drums to come back
    steps.setVisible (! drumLane);
    if (! drumLane)
        steps.setLane (lane);
    updateSoundRow();
    repaint();
}

void LaneEditor::updateUndo()
{
    const auto& h = ctx.processor.vibeHistory();
    undo.setEnabled (h.canUndo());
    redo.setEnabled (h.canRedo());
    undo.setTooltip (h.canUndo() ? "Undo " + h.undoName() + " (Cmd+Z)" : juce::String ("Nothing to undo on the VIBE page"));
    redo.setTooltip (h.canRedo() ? "Redo " + h.redoName() + " (Shift+Cmd+Z)" : juce::String ("Nothing to redo"));
}

void LaneEditor::timerCallback()
{
    updateUndo();
    const auto w = soundWarning ? soundWarning() : juce::String();
    const auto& s = ctx.processor.getSequencer();
    const auto& sounds = ctx.processor.getLaneSounds();
    if (w != warning || ! (s == lastSeq) || ! (sounds == lastSounds) || ctx.processor.editingLane() != lastEditing)
    {
        warning = w;
        lastSeq = s;
        lastSounds = sounds;
        updateSoundRow();
        resized();
        repaint();
    }
}

juce::Rectangle<int> LaneEditor::headerArea() const
{
    return getLocalBounds().reduced (sizes::vibePad).removeFromTop (sizes::vibeEditorHeadH);
}

juce::Rectangle<int> LaneEditor::soundArea() const
{
    return getLocalBounds().reduced (sizes::vibePad).removeFromBottom (sizes::vibeSoundRowH);
}

juce::Rectangle<int> LaneEditor::gridBounds() const
{
    return settings.drumsSelected() ? drums.gridArea() + drums.getPosition() : steps.getBounds();
}

void LaneEditor::resized()
{
    auto r = getLocalBounds().reduced (sizes::vibePad);
    auto head = r.removeFromTop (sizes::vibeEditorHeadH);
    redo.setBounds (head.removeFromRight (sizes::vibeUndoW));
    head.removeFromRight (sizes::vibeTrackRowGap);
    undo.setBounds (head.removeFromRight (sizes::vibeUndoW));
    r.removeFromTop (sizes::vibeTrackRowGap);
    settings.setBounds (r.removeFromTop (sizes::vibeSettingsH));
    r.removeFromTop (sizes::vibeRowGap);
    r.removeFromBottom (sizes::vibeSoundRowH + sizes::vibeRowGap);
    steps.setBounds (r);
    drums.setBounds (r);

    // The sound row (SEQ-3): each control under its label; the macros share what is left (at most vibeMacroKnobW each).
    auto row = soundArea().reduced (sizes::vibePad, 1);
    auto cell = [&row] (int w)
    {
        auto c = row.removeFromLeft (juce::jmin (w, row.getWidth()));
        row.removeFromLeft (sizes::gap);
        return c.withTrimmedTop (sizes::vibeFieldLabelH);
    };
    textView.setBounds (soundArea().reduced (sizes::vibePad, 0).removeFromLeft (sizes::drumTextToggleW)
                                   .withSizeKeepingCentre (sizes::drumTextToggleW, sizes::vibeControlH));
    soundButton.setBounds (cell (sizes::vibeSoundMenuButtonW).removeFromTop (sizes::vibeControlH));
    editButton.setBounds (cell (sizes::vibeEditSoundW).removeFromTop (sizes::vibeControlH));
    for (auto [slider, w] : { std::pair<juce::Slider*, int> { &level, sizes::vibeLevelW }, { &pan, sizes::vibePanW } })
    {
        const auto c = cell (w);
        slider->setBounds (c.withSizeKeepingCentre (c.getWidth(), sizes::vibeSliderH));
    }
    macroCellW = juce::jmin (sizes::vibeMacroKnobW, row.getWidth() / kNumMacros);
    for (auto& k : macros)
    {
        const auto c = row.removeFromLeft (macroCellW).withTrimmedTop (sizes::vibeFieldLabelH);
        k.setBounds (c.withSizeKeepingCentre (juce::jmin (c.getWidth(), c.getHeight()), c.getHeight()));
    }
}

void LaneEditor::paint (juce::Graphics& g)
{
    chassis::drawCard (g, getLocalBounds().toFloat().reduced (0.5f));
    const auto& s = ctx.processor.getSequencer();
    const auto& sounds = ctx.processor.getLaneSounds();
    const int lane = settings.lane();
    const auto accent = laneColour (lane);

    // "EDITING: BASS · Main sound" in the lane's colour.
    auto head = headerArea().withTrimmedRight (2 * sizes::vibeUndoW + 12);
    g.setColour (accent);
    g.fillRoundedRectangle (juce::Rectangle<float> ((float) head.getX() + 2.0f, (float) head.getCentreY() - 5.0f, 3.0f, 10.0f), 1.5f);
    head.removeFromLeft (10);
    const auto title = "EDITING: " + laneUpperName (lane);
    g.setFont (type::header (sizes::vibeEditorTitleFont));
    const int titleW = juce::roundToInt (juce::GlyphArrangement::getStringWidth (type::header (sizes::vibeEditorTitleFont), title)) + 4;
    g.drawText (title, head.removeFromLeft (titleW), juce::Justification::centredLeft, false);
    g.setColour (colours::textDim);
    g.setFont (font (sizes::vibeEditorInfoFont));
    g.drawText (dot + laneSoundLabel (s, sounds, lane) + (s.locked[(size_t) lane] ? dot + "locked" : juce::String()), head,
                juce::Justification::centredLeft, true);

    // The sound row (SEQ-3): Sound, Edit in SOUND and the quick controls, each under its label; a line of text where the
    // lane has no controls (the drums, MIDI out) or plays the main sound.
    const auto row = soundArea();
    chassis::drawInset (g, row.toFloat(), 3.0f);
    const bool drumLane = lane == kDrumsLane;
    const bool midiOnly = drumLane ? s.drums.output == vibe::DrumOutput::MidiOut : s.settings[(size_t) lane].output == vibe::LaneOutput::MidiOut;
    auto labelOver = [&g, &row] (juce::Rectangle<int> control, const juce::String& text, juce::Justification j)
    {
        g.drawText (text, juce::Rectangle<int> (control.getX(), row.getY() + 1, control.getWidth(), sizes::vibeFieldLabelH), j, true);
    };
    juce::String text;
    auto colour = colours::text.withAlpha (0.85f);
    auto textArea = row.reduced (sizes::vibePad, 0);
    if (soundButton.isVisible())
    {
        g.setFont (font (sizes::vibeFieldLabelFont));
        g.setColour (colours::textDim);
        labelOver (soundButton.getBounds(), "Sound", juce::Justification::centredLeft);
        if (quickVisible)
        {
            const auto& own = sounds.lanes[(size_t) lane];
            labelOver (level.getBounds(), "Level  " + levelText (own.level), juce::Justification::centredLeft);
            labelOver (pan.getBounds(), "Pan  " + panText (own.pan), juce::Justification::centredLeft);
            g.setFont (font (sizes::vibeMacroLabelFont));
            for (int m = 0; m < kNumMacros; ++m)
            {
                const auto k = macros[(size_t) m].getBounds();
                labelOver ({ k.getCentreX() - macroCellW / 2, k.getY(), macroCellW, k.getHeight() }, spec (P::MacroEnergy + m).name,
                           juce::Justification::centred);
            }
            return;
        }
        textArea = textArea.withLeft (editButton.getRight() + sizes::gap);
        if (warning.isNotEmpty())
        {
            text = warning;                                // the main sound's attack against this lane's notes
            colour = colours::amber;
        }
        else
            text = "Plays the SOUND page's patch. A sound of its own (Sound) gets Level, Pan and macros here.";
    }
    else if (midiOnly)
    {
        text = "MIDI out - this lane sends notes, not sound";
        colour = colours::textDim;
    }
    else
        text = "Sound: " + laneSoundLabel (s, sounds, lane).fromFirstOccurrenceOf ("Kit: ", false, false) + " - the built-in drum kit";
    if (drumLane)
        textArea = textArea.withLeft (textView.getRight() + sizes::gap);      // SEQ-4: Text view comes first
    g.setColour (colour);
    g.setFont (font (sizes::vibeSoundRowFont));
    g.drawFittedText (text, textArea, juce::Justification::centredLeft, 2);
}

//==============================================================================
LaneSoundMenu::LaneSoundMenu (UiContext& c) : ctx (c)
{
    getProperties().set ("helpTopic", "lane_sound_menu");
    for (auto* b : { &mainButton, &browseButton, &copyButton, &generateButton })
    {
        b->getProperties().set ("helpTopic", "lane_sound_menu");
        addAndMakeVisible (*b);
    }
    generateButton.getProperties().set ("accent", true);
    prompt.getProperties().set ("helpTopic", "lane_sound_menu");
    prompt.setFont (font (sizes::vibeLaneMenuFont + 1.0f));
    prompt.onReturnKey = [this] { generate(); };
    addAndMakeVisible (prompt);

    mainButton.onClick = [this]
    {
        const auto name = vibe::laneSlotName (lane);
        if (ctx.processor.editingLane() == lane)
            ctx.toast (name + "'s sound is open in SOUND - Done or Cancel first");
        else if (ctx.processor.getLaneSounds().lanes[(size_t) lane].own)
        {
            ctx.processor.setLaneSound (lane, vibe::LaneSound {}, name + " back to the main sound");
            ctx.toast (name + " plays the main sound again - Undo brings its own sound back");
        }
        if (onDone) onDone();
    };
    browseButton.onClick = [this]
    {
        if (onDone) onDone();
        ctx.browseForLane (lane);
    };
    copyButton.onClick = [this]
    {
        giveLaneSound (ctx, lane, ctx.processor.laneSoundFromMain());
        if (onDone) onDone();
    };
    generateButton.onClick = [this] { generate(); };
    startTimerHz (4);
}

void LaneSoundMenu::setLane (int l)
{
    lane = juce::jlimit (0, vibe::kLanes - 1, l);
    prompt.setTextToShowWhenEmpty ("e.g. dark rolling (makes a " + vibe::laneRoleWord (lane) + ")", colours::textFaint);
    refresh();
}

void LaneSoundMenu::generate()
{
    const auto name = vibe::laneSlotName (lane);
    if (ctx.processor.laneJobRunning())
    {
        ctx.toast ("Still making a sound - " + ctx.processor.laneJobStatus());
        return;
    }
    if (ctx.processor.editingLane() == lane)
    {
        ctx.toast (name + "'s sound is open in SOUND: use the prompt bar there, or Done / Cancel first");
        return;
    }
    const auto text = prompt.getText().trim();
    const bool own = ctx.processor.getLaneSounds().lanes[(size_t) lane].own;
    ctx.processor.generateLaneSound (lane, text);
    ctx.toast ("Making a sound for " + name + ": \"" + prompt::withoutArtists (vibe::lanePrompt (lane, text, own)) + "\"");   // ML-4
    refresh();
}

void LaneSoundMenu::refresh()
{
    const auto name = vibe::laneSlotName (lane);
    const auto& sound = ctx.processor.getLaneSounds().lanes[(size_t) lane];
    static const char* browse[vibe::kLanes] { "Browse keys, pads and stabs...", "Browse basses...", "Browse plucks and arps...", "Browse leads..." };
    mainButton.setButtonText (sound.own ? juce::String ("Main sound") : juce::String::fromUTF8 ("Main sound  \xe2\x9c\x93"));
    mainButton.setTooltip ("Main sound: the " + name + " lane plays the SOUND page's patch (its own sound is dropped; Undo brings it back)");
    browseButton.setButtonText (browse[(size_t) lane]);
    browseButton.setTooltip ("Browse: the preset library with the " + name + " lane's kinds of sound; double-click one to give it to the lane");
    copyButton.setButtonText ("Copy main sound: " + ctx.processor.laneSoundFromMain().name);
    copyButton.setTooltip ("Copy main sound: the " + name + " lane gets a copy of the SOUND page's sound as it is now; then the SOUND "
                           "page can change without changing this lane");
    const bool sampleLayer = ctx.processor.getSample() != nullptr
                          && ctx.apvts.getRawParameterValue (spec (P::SmpLevel).id)->load() > 0.0f;
    copyNote = sampleLayer ? "Its sample layer stays on the main sound: lane sounds play the synth." : juce::String();
    const bool running = ctx.processor.laneJobRunning();
    generateButton.setButtonText (running ? ctx.processor.laneJobStatus() : juce::String ("Generate"));
    generateButton.setEnabled (! running);
    generateButton.setTooltip ("Generate: a new sound for the " + name + " lane from your words (\"" + vibe::laneRoleWord (lane)
                               + "\" is added when you name no kind of sound; \"darker\" changes its own sound)");

    const auto& list = ctx.processor.recentLaneSounds();
    recent.clear();
    for (const auto& r : list)
    {
        const int role = StyleCatalog::roleIndex (r.role);
        auto b = std::make_unique<juce::TextButton> (r.name + (role >= 0 ? juce::String (dot + roleInfo()[(size_t) role].display) : juce::String()));
        b->getProperties().set ("helpTopic", "lane_sound_menu");
        b->setTooltip ("Recent: give the " + name + " lane " + r.name + " again");
        b->onClick = [this, r]
        {
            giveLaneSound (ctx, lane, r);
            if (onDone) onDone();
        };
        addAndMakeVisible (*b);
        recent.push_back (std::move (b));
    }
    resized();
    repaint();
}

int LaneSoundMenu::preferredHeight() const
{
    const int row = sizes::vibeLaneMenuItemH + sizes::vibeTrackRowGap;
    return 2 * sizes::vibePad + sizes::vibeLaneMenuTitleH + 3 * row + (copyNote.isNotEmpty() ? sizes::vibeFieldLabelH + 2 : 0)
         + sizes::vibeLaneMenuTitleH + row + sizes::vibeLaneMenuTitleH + juce::jmax (1, (int) recent.size()) * row;
}

void LaneSoundMenu::resized()
{
    auto r = getLocalBounds().reduced (sizes::vibePad);
    r.removeFromTop (sizes::vibeLaneMenuTitleH);
    auto item = [&r] { auto b = r.removeFromTop (sizes::vibeLaneMenuItemH); r.removeFromTop (sizes::vibeTrackRowGap); return b; };
    mainButton.setBounds (item());
    browseButton.setBounds (item());
    copyButton.setBounds (item());
    if (copyNote.isNotEmpty())
        r.removeFromTop (sizes::vibeFieldLabelH + 2);
    r.removeFromTop (sizes::vibeLaneMenuTitleH);
    auto gen = item();
    generateButton.setBounds (gen.removeFromRight (sizes::vibeLaneMenuGenerateW));
    gen.removeFromRight (sizes::vibeTrackRowGap);
    prompt.setBounds (gen);
    r.removeFromTop (sizes::vibeLaneMenuTitleH);
    for (auto& b : recent)
        b->setBounds (item());
}

void LaneSoundMenu::paint (juce::Graphics& g)
{
    chassis::drawCard (g, getLocalBounds().toFloat().reduced (0.5f));
    auto r = getLocalBounds().reduced (sizes::vibePad);
    g.setColour (laneColour (lane));
    g.setFont (type::header (sizes::vibeEditorTitleFont));
    g.drawText (laneUpperName (lane) + " SOUND", r.removeFromTop (sizes::vibeLaneMenuTitleH), juce::Justification::centredLeft, true);
    g.setFont (font (sizes::vibeFieldLabelFont));
    g.setColour (colours::textDim);
    if (copyNote.isNotEmpty())
        g.drawText (copyNote, juce::Rectangle<int> (r.getX(), copyButton.getBottom() + 1, r.getWidth(), sizes::vibeFieldLabelH),
                    juce::Justification::centredLeft, true);
    g.setFont (type::header (sizes::vibeFieldLabelFont));
    auto section = [&g, &r] (int y, const juce::String& text)
    {
        g.drawText (text, juce::Rectangle<int> (r.getX(), y, r.getWidth(), sizes::vibeLaneMenuTitleH), juce::Justification::centredLeft, true);
    };
    section (prompt.getY() - sizes::vibeLaneMenuTitleH, "GENERATE");
    const int recentY = prompt.getBottom() + sizes::vibeTrackRowGap;
    section (recentY, "RECENT");
    if (recent.empty())
    {
        g.setFont (font (sizes::vibeLaneMenuFont));
        g.drawText ("Sounds you give lanes show up here", juce::Rectangle<int> (r.getX(), recentY + sizes::vibeLaneMenuTitleH, r.getWidth(),
                                                                                sizes::vibeLaneMenuItemH),
                    juce::Justification::centredLeft, true);
    }
}

void LaneSoundMenu::timerCallback()
{
    if (! isShowing())
        return;
    const bool running = ctx.processor.laneJobRunning();
    const auto text = running ? ctx.processor.laneJobStatus() : juce::String ("Generate");
    if (generateButton.getButtonText() != text || generateButton.isEnabled() == running
        || recent.size() != ctx.processor.recentLaneSounds().size())
        refresh();
}

//==============================================================================
LaneEditBanner::LaneEditBanner (UiContext& c) : ctx (c)
{
    getProperties().set ("helpTopic", "lane_edit_banner");
    setTooltip ("Editing a lane sound: SOUND, MOD and FX show a VIBE lane's own sound, and host automation of synth controls reaches it "
                "too. Done keeps it, Cancel puts it back; the main sound comes back as it was.");
    done.getProperties().set ("accent", true);
    done.setTooltip ("Done: the lane keeps its sound as it is now (one Undo step on VIBE); the main sound comes back as it was");
    cancel.setTooltip ("Cancel: the lane keeps the sound it had; the main sound comes back as it was");
    for (auto* b : { &done, &cancel })
    {
        b->getProperties().set ("helpTopic", "lane_edit_banner");
        addAndMakeVisible (*b);
    }
    auto finish = [this] (bool keep)
    {
        const int l = ctx.processor.editingLane();
        juce::String why;
        if (! ctx.processor.endLaneEdit (keep, &why))
        {
            ctx.toast (why);
            return;
        }
        const auto name = vibe::laneSlotName (l);
        ctx.toast (keep ? name + " keeps the edited sound - Undo on VIBE takes it back" : name + "'s sound is as it was");
        if (onFinished) onFinished();
    };
    done.onClick = [finish] { finish (true); };
    cancel.onClick = [finish] { finish (false); };
}

void LaneEditBanner::resized()
{
    auto r = getLocalBounds().reduced (sizes::editBannerPad);
    cancel.setBounds (r.removeFromRight (sizes::editBannerButtonW));
    r.removeFromRight (sizes::vibeTrackRowGap);
    done.setBounds (r.removeFromRight (sizes::editBannerButtonW));
}

void LaneEditBanner::paint (juce::Graphics& g)
{
    const int l = ctx.processor.editingLane();
    if (l < 0)
        return;
    const auto accent = laneColour (l);
    const auto r = getLocalBounds().toFloat().reduced (0.5f);
    g.setColour (accent.withAlpha (0.16f));
    g.fillRoundedRectangle (r, sizes::corner);
    g.setColour (accent);
    g.drawRoundedRectangle (r, sizes::corner, 1.2f);
    auto text = getLocalBounds().withRight (done.getX() - sizes::editBannerPad).withTrimmedLeft (sizes::editBannerTextInset);
    const auto title = "EDITING " + laneUpperName (l) + " SOUND";
    const auto titleFont = type::header (sizes::editBannerFont);
    g.setFont (titleFont);
    g.drawText (title, text, juce::Justification::centredLeft, false);
    text.removeFromLeft (juce::roundToInt (juce::GlyphArrangement::getStringWidth (titleFont, title)) + 4);
    g.setColour (colours::text.withAlpha (0.85f));
    g.setFont (font (sizes::editBannerFont));
    g.drawText (dot + "host automation reaches it", text, juce::Justification::centredLeft, true);
}

//==============================================================================
PopOver::PopOver()
{
    setWantsKeyboardFocus (true);
    getProperties().set ("overlay", true);               // the page draws no card shadows for it (it draws its own)
    setVisible (false);
}

void PopOver::open (juce::Component& content, juce::Rectangle<int> bounds)
{
    if (current != nullptr && current != &content)
        current->setVisible (false);
    current = &content;
    if (content.getParentComponent() != this)
        addChildComponent (content);
    content.setBounds (bounds);
    content.setVisible (true);
    setVisible (true);
    toFront (true);
    repaint();
}

void PopOver::close()
{
    if (current != nullptr)
        current->setVisible (false);
    current = nullptr;
    setVisible (false);
}

bool PopOver::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey)
    {
        close();
        return true;
    }
    return false;
}

void PopOver::paint (juce::Graphics& g)
{
    if (current == nullptr)
        return;
    g.setColour (colours::background.withAlpha (sizes::vibePopoverDim));        // the page dims behind the pop-over
    g.fillRect (getLocalBounds());
    chassis::drawCardShadow (g, current->getBounds().toFloat().reduced (0.5f));
}

//==============================================================================
namespace
{
    // A Feel value field: its label above a compact knob with the value beside it (drag, double-click resets,
    // right-click for MIDI Learn).
    class CompactField final : public juce::Component
    {
    public:
        CompactField (UiContext& ctx, P p, juce::String l) : label (std::move (l)), knob (ctx, p, {})
        {
            knob.setCompact (true);
            addAndMakeVisible (knob);
            getProperties().set ("helpParam", idx (p));
        }
        void resized() override { knob.setBounds (getLocalBounds().withTrimmedTop (sizes::vibeFieldLabelH)); }
        void paint (juce::Graphics& g) override
        {
            g.setFont (font (sizes::vibeFieldLabelFont));
            g.setColour (colours::textDim);
            g.drawText (label, getLocalBounds().removeFromTop (sizes::vibeFieldLabelH), juce::Justification::centredLeft);
        }

    private:
        juce::String label;
        Knob knob;
    };
}

VibePage::VibePage (UiContext& c) : Page (c)
{
    setWantsKeyboardFocus (true);                        // Cmd+Z / Shift+Cmd+Z (children pass keys up to the page)
    getProperties().set ("helpTopic", "sequencer");

    // ---- Describe bar
    describe.setTextToShowWhenEmpty ("Describe the vibe... e.g. \"dark reggaeton in F# minor\", \"happy house chords\", \"acid line\", \"dreamy ambient\"",
                                     colours::textFaint);
    describe.setFont (font (14.0f));
    describe.onReturnKey = [this] { applyDescription(); };
    describe.setText (ctx.processor.vibeText, false);
    addAndMakeVisible (describe);
    for (auto* b : { &setVibe, &soundForVibe, &saveVibe })
        addAndMakeVisible (*b);
    setVibe.getProperties().set ("accent", true);
    setVibe.onClick = [this] { applyDescription(); };
    setVibe.setTooltip ("Sets key, scale, chords, voicing, the Chords pattern and a chord progression from your description "
                        "(locked lanes stay; Undo takes it back)");
    soundForVibe.setTooltip ("Sounds for this vibe: the main sound (the Chords lane plays it), then a sound each for the Bass, Arp and Free "
                             "lanes when they are on, unlocked and play sound - the lanes' new sounds are one Undo step");
    soundForVibe.getProperties().set ("helpTopic", "sounds_for_vibe");
    soundForVibe.onClick = [this]
    {
        if (const int editing = ctx.processor.editingLane(); editing >= 0)
        {
            ctx.toast ("The " + vibe::laneSlotName (editing) + " sound is open in SOUND - Done or Cancel first");
            return;
        }
        if (ctx.processor.laneJobRunning())
        {
            ctx.toast ("Still making sounds - " + ctx.processor.laneJobStatus());
            return;
        }
        const auto d = theory::describeVibe (describe.getText());
        const int style = choiceOf (ctx, P::PatStyle);
        const char* role = "pluck";
        if (style <= 3 || style == 13) role = "arp";
        else if (style == 4 || style == 5 || style == 8 || style == 14 || style == 15) role = style == 14 ? "acid bass" : "bass";
        else if (style == 6 || style == 16 || style == 12) role = "chords";
        else if (style == 10 || style == 9 || style == 7) role = "stab";
        else if (style == 11) role = "keys";
        else if (style == 18) role = "pad";
        auto text = describe.getText().trim();
        if (text.isEmpty()) text = d.genre != Genre::Generic ? juce::String (genreInfo()[(size_t) d.genre].display) : juce::String ("warm");
        ctx.generateSound (text + " " + role);
        // SEQ-3: Bass, Arp and Free each get a sound for their role and the vibe, one after another (one undo step).
        ctx.processor.makeSoundsForVibe (text);
        soundJobShown.clear();
    };
    saveVibe.setTooltip ("Saves the current sound together with key, scale, chords and the sequencer");
    saveVibe.onClick = [this] { ctx.saveVibe(); };

    // ---- Vibe on, the key summary, Key & chords; the Feel fields and More feel
    auto own = [this] (std::unique_ptr<juce::Component> comp) -> juce::Component*
    {
        auto* raw = comp.get();
        addAndMakeVisible (*raw);
        panels.push_back (std::move (comp));
        return raw;
    };
    vibeOn = own (std::make_unique<Toggle> (ctx, P::VibeOn, "Vibe"));
    feel.push_back (own (std::make_unique<Toggle> (ctx, P::VibeJam, "Jam")));
    jamTip = static_cast<Toggle*> (feel.back())->getButton().getTooltip();
    feel.push_back (own (std::make_unique<ChoiceBox> (ctx, P::PatSource, "Plays")));
    feel.push_back (own (std::make_unique<CompactField> (ctx, P::PatSwing, "Swing")));
    feel.push_back (own (std::make_unique<GrooveBox> (ctx)));
    feel.push_back (own (std::make_unique<CompactField> (ctx, P::PatGate, "Gate")));

    keysButton.setButtonText ("Key & chords" + downArrow);
    keysButton.setTooltip ("Key & chords: key, scale, one-finger chords, voicing, scale lock, voice leading, octave and chord split");
    keysButton.getProperties().set ("helpTopic", "key_chords");
    feelButton.setButtonText ("More feel" + downArrow);
    feelButton.setTooltip ("More feel: strum, velocity and timing jitter, the global Rate, octaves and timing shift");
    feelButton.getProperties().set ("helpTopic", "more_feel");
    ideasButton.setButtonText ("Next chord ideas" + downArrow);
    ideasButton.setTooltip ("Next chord ideas: what could follow the chord you just played (click to hear, + adds to the chord track)");
    ideasButton.getProperties().set ("helpTopic", "next_chord");
    exportButton.setButtonText ("Export MIDI" + downArrow);
    exportButton.setTooltip ("Export: capture what you played (4 / 8 / 16 bars), generate a 4-bar clip of every lane, MIDI out");
    exportButton.getProperties().set ("helpTopic", "midi_clips");
    for (auto* b : { &keysButton, &feelButton, &ideasButton, &exportButton })
        addAndMakeVisible (*b);

    // ---- Pop-over panels (today's controls, unchanged)
    auto keys = std::make_unique<Panel> (ctx, "Key & chords", P::VibeOn, colours::green);
    keys->make<ChoiceBox> (ctx, P::VibeKey, "Key");
    keys->make<ChoiceBox> (ctx, P::VibeScale, "Scale");
    keys->make<ChoiceBox> (ctx, P::VibeChords, "One-finger chords");
    keys->make<ChoiceBox> (ctx, P::VibeVoicing, "Voicing");
    keys->make<Knob> (ctx, P::VibeOctave, "Octave");
    keys->make<Toggle> (ctx, P::VibeLock, "Scale lock");
    keys->make<Toggle> (ctx, P::VibeVoiceLead, "Voice leading");
    keys->make<Toggle> (ctx, P::VibeSplit, "Chord split");
    keys->make<Toggle> (ctx, P::VibeSplitSub, "Split sub");
    keys->setColumns (5);
    keysPanel = keys.get();
    panels.push_back (std::move (keys));

    auto more = std::make_unique<Panel> (ctx, "More feel", std::nullopt, colours::cyan);
    more->make<ChoiceBox> (ctx, P::PatRate, "Rate");
    more->make<Knob> (ctx, P::PatOctaves, "Octaves");
    more->make<Knob> (ctx, P::PatStrum, "Strum");
    more->make<Knob> (ctx, P::PatVelJitter, juce::String::fromUTF8 ("Vel \xc2\xb1"));
    more->make<Knob> (ctx, P::PatTimeJitter, juce::String::fromUTF8 ("Time \xc2\xb1"));
    more->make<Knob> (ctx, P::PatTimeShift, "Shift");
    more->setColumns (6);
    feelPanel = more.get();
    panels.push_back (std::move (more));

    auto guidePanel = std::make_unique<ChordGuide> (ctx);
    guide = guidePanel.get();
    panels.push_back (std::move (guidePanel));
    if (ctx.processor.vibeText.isNotEmpty())
        guide->genre = theory::describeVibe (ctx.processor.vibeText, (uint32_t) ctx.processor.vibeText.hashCode()).genre;

    auto clips = std::make_unique<Panel> (ctx, "Export MIDI clips", std::nullopt, colours::amber);
    auto* source = clips->make<LabelledCombo> ("Capture", juce::StringArray { "Result", "Keys played", "Selected lane" }, "capture_source");
    source->combo.setTooltip ("Capture source: Result = the finished chords and patterns (for another instrument); Keys played = exactly what you pressed "
                              "(to replay on this Prismatic Forge track); Selected lane = only the lane in the editor (Drums: its hits as General "
                              "MIDI drum notes).");
    captureSource = &source->combo;
    clips->make<ChoiceBox> (ctx, P::MidiOut, "MIDI out");
    auto* gen = clips->make<DragMidiButton> (ctx, "Generate", [this] { return clipFile (0, true); });
    gen->setTooltip ("Generate clip: 4 bars of the chord track played by every enabled lane, drums as their own track. Drag into Live, or click to save.");
    for (int bars : { 4, 8, 16 })
    {
        auto* b = clips->make<DragMidiButton> (ctx, "Capture " + juce::String (bars), [this, bars] { return captureFile (bars); });
        b->setTooltip ("Capture: the last " + juce::String (bars) + " bars you played (what is chosen in Capture). Drag into Live, or click to save.");
    }
    clips->setColumns (3);
    clipsPanel = clips.get();
    panels.push_back (std::move (clips));

    // ---- Chord track
    auto track = std::make_unique<ChordTrackView> (ctx);
    trackView = track.get();
    addAndMakeVisible (*track);
    panels.push_back (std::move (track));

    // ---- Tracks column (its power switch is Pattern On) and the lane editor
    tracksPanel = panel ("Tracks", P::PatOn, colours::cyan);
    auto list = std::make_unique<TrackList> (ctx, [this] (int lane) { return clipFile (lane, false); });
    tracks = list.get();
    addAndMakeVisible (*list);
    panels.push_back (std::move (list));
    auto laneEditor = std::make_unique<LaneEditor> (ctx);
    editor = laneEditor.get();
    addAndMakeVisible (*laneEditor);
    panels.push_back (std::move (laneEditor));
    editor->soundWarning = [this] { return slowWarning; };
    auto menu = std::make_unique<LaneSoundMenu> (ctx);
    soundMenu = menu.get();
    panels.push_back (std::move (menu));
    soundMenu->onDone = [this] { popOver.close(); };
    editor->onSoundMenu = [this] (juce::Component& anchor)        // SEQ-3: the lane's Sound menu, over the sound row
    {
        soundMenu->setLane (editor->lane());
        togglePopOver (*soundMenu, anchor, sizes::vibeLaneMenuW, soundMenu->preferredHeight(), false);
    };
    tracks->onSelect = [this] (int lane) { editor->setLane (lane); };
    tracks->onKeys = [this] (int lane)                   // a click on a lane's row: the keys play its sound (SEQ-2)
    {
        const bool toKit = lane == vibe::kDrumsLane && ctx.processor.getLaneSounds().keys != lane;
        ctx.processor.setKeysLane (lane);
        if (toKit)
            ctx.toast ("With Vibe on, the keys play the kit now (C1 kick, D1 snare, F#1 hat) - click a melodic lane to play its sound again");
    };
    if (const int keysLane = ctx.processor.getLaneSounds().keys; keysLane >= 0)
        tracks->select (keysLane);                       // a reopened set: the lane it was on

    keysButton.onClick = [this] { togglePopOver (*keysPanel, keysButton, sizes::vibePopoverW, sizes::vibePopoverH, false); };
    feelButton.onClick = [this] { togglePopOver (*feelPanel, feelButton, sizes::vibePopoverW, sizes::vibePopoverH - 40, true); };
    ideasButton.onClick = [this] { togglePopOver (*guide, ideasButton, sizes::vibeIdeasPopW, sizes::vibeIdeasPopH, true); };
    exportButton.onClick = [this] { togglePopOver (*clipsPanel, exportButton, sizes::vibePopoverW - 80, sizes::vibePopoverH - 20, false); };
    addChildComponent (popOver);
    for (auto* content : std::initializer_list<juce::Component*> { keysPanel, feelPanel, guide, clipsPanel, soundMenu })
        popOver.addChildComponent (*content);             // hidden until opened

    lastSummary = keySummary();
    slowWarning = slowSoundWarning();
    startTimerHz (4);
}

void VibePage::togglePopOver (juce::Component& content, juce::Component& anchor, int width, int height, bool alignRight)
{
    if (popOver.isOpenWith (content))
    {
        popOver.close();
        return;
    }
    const auto a = getLocalArea (anchor.getParentComponent(), anchor.getBounds());
    juce::Rectangle<int> b (alignRight ? a.getRight() - width : a.getX(), a.getBottom() + 4, width, height);
    if (&anchor == &exportButton)                         // at the bottom of the page: opens beside the button, upwards
        b = { a.getRight() + sizes::gap, a.getBottom() - height, width, height };
    else if (&anchor == &editor->soundMenuButton())       // the lane's sound row: opens above it
        b = { a.getX(), a.getY() - height - 4, width, height };
    popOver.open (content, b.constrainedWithin (getLocalBounds().reduced (2)));
}

void VibePage::showPopOver (const juce::String& which)
{
    popOver.close();
    if (which == "keys") keysButton.onClick();
    else if (which == "feel") feelButton.onClick();
    else if (which == "ideas") ideasButton.onClick();
    else if (which == "export") exportButton.onClick();
    else if (which == "sound") editor->onSoundMenu (editor->soundMenuButton());
}

void VibePage::selectLane (int lane)
{
    tracks->select (lane, true);
}

bool VibePage::keyPressed (const juce::KeyPress& key)
{
    // Undo / redo the VIBE page (the describe box keeps its own text undo while it has focus).
    if (key.getKeyCode() == 'Z' || key.getKeyCode() == 'z')
    {
        const auto mods = key.getModifiers();
        if (mods.isCommandDown() && ! mods.isAltDown())
        {
            const bool done = mods.isShiftDown() ? ctx.processor.redoVibe() : ctx.processor.undoVibe();
            if (! done && ctx.processor.editingLane() >= 0)
                ctx.toast ("A lane sound is open in SOUND - Done or Cancel first, then Undo");
            else if (! done)
                ctx.toast (mods.isShiftDown() ? "Nothing to redo" : "Nothing to undo on the VIBE page");
            return true;
        }
    }
    return false;
}

void VibePage::resized()
{
    auto r = getLocalBounds();
    popOver.setBounds (r);

    // Describe bar
    auto line = r.removeFromTop (sizes::vibeDescribeH);
    saveVibe.setBounds (line.removeFromRight (sizes::vibeButtonW));
    line.removeFromRight (sizes::gap);
    soundForVibe.setBounds (line.removeFromRight (sizes::vibeWideButtonW));
    line.removeFromRight (sizes::gap);
    setVibe.setBounds (line.removeFromRight (sizes::vibeButtonW));
    line.removeFromRight (sizes::gap);
    describe.setBounds (line);
    r.removeFromTop (sizes::vibeRowGap);

    // Vibe, the key summary and Key & chords on the left; the Feel fields and More feel on the right.
    auto strip = r.removeFromTop (sizes::vibeFeelH);
    auto controlRow = [] (juce::Rectangle<int> a) { return a.withTrimmedTop (sizes::vibeFieldLabelH); };
    vibeOn->setBounds (controlRow (strip.removeFromLeft (sizes::vibeOnW)));
    strip.removeFromLeft (sizes::gap);
    feelButton.setBounds (controlRow (strip.removeFromRight (sizes::vibeButtonW)));
    strip.removeFromRight (sizes::gap);
    const int feelW[] { sizes::vibeJamW, sizes::vibePlaysW, sizes::vibeValueFieldW, sizes::vibeGrooveW, sizes::vibeValueFieldW };
    for (int i = (int) feel.size() - 1; i >= 0; --i)
    {
        auto cell = strip.removeFromRight (feelW[i]);
        feel[(size_t) i]->setBounds (i == 0 ? controlRow (cell) : cell);   // a switch sits level with the boxes
        strip.removeFromRight (sizes::gap);
    }
    strip.removeFromRight (sizes::gap);
    keysButton.setBounds (controlRow (strip.removeFromRight (sizes::vibeKeysW)));
    strip.removeFromRight (sizes::gap);
    summaryArea = controlRow (strip);
    r.removeFromTop (sizes::vibeRowGap);

    // Chord track and Next chord ideas
    auto chordRow = r.removeFromTop (sizes::vibeChordTrackH);
    ideasButton.setBounds (chordRow.removeFromRight (sizes::vibeIdeasW).withSizeKeepingCentre (sizes::vibeIdeasW, sizes::vibeControlH + 2));
    chordRow.removeFromRight (sizes::gap);
    trackView->setBounds (chordRow);
    r.removeFromTop (sizes::gap);

    // Tracks column | lane editor
    tracksPanel->setBounds (r.removeFromLeft (sizes::vibeTracksW));
    r.removeFromLeft (sizes::gap);
    auto content = tracksPanel->getContentArea() + tracksPanel->getPosition();
    exportButton.setBounds (content.removeFromBottom (sizes::vibeExportH));
    content.removeFromBottom (sizes::vibeRowGap);
    tracks->setBounds (content);
    editor->setBounds (r);
    tracks->toFront (false);
    exportButton.toFront (false);
    popOver.toFront (false);
}

juce::String VibePage::keySummary() const
{
    // Real values only: the key and scale, how the keys play chords, the voicing and the host tempo.
    const int key = keyNow (ctx);
    const auto& scales = spec (P::VibeScale).choices;
    const int scale = (int) scaleNow (ctx);
    const int mode = choiceOf (ctx, P::VibeChords);
    const auto& voicings = spec (P::VibeVoicing).choices;
    const int voicing = juce::jlimit (0, voicings.size() - 1, choiceOf (ctx, P::VibeVoicing));
    const juce::String chords = mode == 2 ? "White keys" : (mode == 1 ? "Any key plays chords" : "Single notes");
    return theory::noteName (key) + " " + scales[juce::jlimit (0, scales.size() - 1, scale)].toLowerCase() + dot + chords + dot
         + voicings[voicing] + dot + juce::String (juce::roundToInt (ctx.processor.currentBpm())) + " BPM";
}

void VibePage::paint (juce::Graphics& g)
{
    Page::paint (g);
    const bool on = value (ctx, P::VibeOn) >= 0.5f;
    g.setFont (font (sizes::vibeSummaryFont));
    g.setColour (on ? colours::text : colours::textDim);
    g.drawText (keySummary() + (on ? juce::String() : "   (Vibe is off)"), summaryArea, juce::Justification::centredLeft, true);
}

juce::String VibePage::slowSoundWarning() const
{
    // A lane playing this synth whose notes end before the sound's attack has finished is near-silent.
    if (value (ctx, P::VibeOn) < 0.5f || value (ctx, P::PatOn) < 0.5f)
        return {};
    const float attack = value (ctx, P::AmpA);
    const double beatSec = 60.0 / std::max (20.0, ctx.processor.currentBpm());
    const auto& seq = ctx.processor.getSequencer();
    const int globalRate = choiceOf (ctx, P::PatRate);
    for (int lane = 0; lane < vibe::kLanes; ++lane)
    {
        const auto& ls = seq.settings[(size_t) lane];
        if (! ls.enabled || ls.output == vibe::LaneOutput::MidiOut || ls.minGate > 0.0f)
            continue;
        const auto& p = seq.lanes[(size_t) lane];
        double gate = 0.0;
        int count = 0;
        for (int i = 0; i < p.length; ++i)
            if (p.steps[(size_t) i].on && ! p.steps[(size_t) i].slide) { gate += p.steps[(size_t) i].gate; ++count; }
        if (count == 0)
            continue;
        const double stepSec = VibeEngine::rateToBeats (ls.rate >= 0 ? ls.rate : globalRate) * beatSec;
        const double noteSec = stepSec * (gate / count) * value (ctx, P::PatGate);
        if (attack > 0.6 * noteSec)
        {
            // Advice that can actually work: raise Gate if there is room, Long notes if a whole step is enough,
            // otherwise hold the chord (Sustain) or slow the lane down.
            juce::StringArray fixes;
            if (value (ctx, P::PatGate) < 0.95f && attack <= 0.6 * stepSec * (gate / count))
                fixes.add ("raise Gate");
            if (attack <= 0.6 * stepSec)
                fixes.add ("turn on Long notes for that lane");
            else
                fixes.add ("choose Sustain or a slower lane rate (1/4)");
            return "This sound's attack (" + juce::String (juce::roundToInt (attack * 1000.0f)) + " ms) is slower than the "
                 + vibe::laneName (lane) + " lane's notes (~" + juce::String (juce::roundToInt (noteSec * 1000.0)) + " ms): "
                 + fixes.joinIntoString (" or ");
        }
    }
    return {};
}

void VibePage::timerCallback()
{
    const bool on = value (ctx, P::VibeOn) >= 0.5f;
    if (on != lastOn)
    {
        lastOn = on;
        if (! on) ctx.highlightKeys ({});
        repaint (summaryArea);
    }
    if (const auto s = keySummary(); s != lastSummary)
    {
        lastSummary = s;
        repaint (summaryArea);
    }
    slowWarning = slowSoundWarning();                    // the lane editor's sound row shows it

    // A lane job (Sounds for this vibe, Generate) shows its progress on the button: "Making bass..." (SEQ-3).
    if (const auto status = ctx.processor.laneJobStatus(); status != soundJobShown)
    {
        soundJobShown = status;
        soundForVibe.setButtonText (status.isNotEmpty() ? status : juce::String ("Sounds for this vibe"));
    }

    // Jam's plan ("Jam · 124 BPM House · synth plays Arp ...") on its switch while it plays.
    if (auto* jam = dynamic_cast<Toggle*> (feel.front()))
    {
        const auto plan = value (ctx, P::VibeJam) >= 0.5f ? ctx.processor.jamSummary() : juce::String();
        const auto tip = plan.isNotEmpty() ? plan : jamTip;
        if (jam->getButton().getTooltip() != tip)
            jam->getButton().setTooltip (tip);
    }
}

void VibePage::applyDescription()
{
    const auto text = describe.getText().trim();
    if (text.isEmpty())
        return;
    // One undo step; locked lanes stay. The editor's toast says what changed, with Undo.
    guide->genre = ctx.processor.applyVibeDescription (text).genre;
    repaint();
}

juce::File VibePage::captureFile (int bars)
{
    uint32_t what = midiexport::kResult;
    juce::String suffix;
    const int lane = editor != nullptr ? editor->lane() : 0;
    if (captureSource != nullptr && captureSource->getSelectedId() == 2)
    {
        what = midiexport::kKeysPlayed;
        suffix = " keys";
    }
    else if (captureSource != nullptr && captureSource->getSelectedId() == 3)
    {
        what = midiexport::laneBit (lane);                // the drum lane's bit too: its hits are captured (SEQ-4)
        suffix = " " + vibe::laneSlotName (lane).toLowerCase();
    }
    const auto notes = midiexport::fromCaptured (ctx.processor.getCaptured(), bars, 4.0, what);
    if (notes.empty())
        return {};
    const auto name = "capture " + juce::String (bars) + " bars" + suffix;
    if (what == midiexport::laneBit (kDrumsLane))         // General MIDI drum notes on the lane's channel (10 unless changed)
        return midiexport::writeTracks ({ { "Drums", notes, (int) ctx.processor.getSequencer().drums.channel } }, ctx.processor.currentBpm(), name);
    return midiexport::write (notes, ctx.processor.currentBpm(), name);
}

juce::File VibePage::clipFile (int lane, bool all)
{
    const auto settings = VibeEngine::fromPatch (ctx.processor.getPatchFromParameters());
    const auto& drums = ctx.processor.getSequencer().drums;
    // The drum lane as it plays: swing, the groove and the feel only with Vibe on (review 2026-10-06 minor 6).
    const bool playsVibe = value (ctx, P::VibeOn) >= 0.5f;
    const float swing = playsVibe ? value (ctx, P::PatSwing) : 0.0f;
    const vibe::Groove drumGroove = playsVibe ? ctx.processor.getSequencer().groove : vibe::Groove {};
    const vibe::Feel drumFeel = playsVibe ? settings.feel : vibe::Feel {};
    if (! all && lane == kDrumsLane)
    {
        // The drum lane alone, General MIDI notes on its channel (10 unless changed).
        const auto& sq = ctx.processor.getSequencer();
        const auto notes = midiexport::renderDrumClip (drums, 4, swing, drumGroove, ctx.processor.currentBpm(), sq.seed, drumFeel);
        if (notes.empty())
            return {};
        const auto styleName = drums.edited ? juce::String ("custom") : vibe::drumStyleNames()[drums.style];
        return midiexport::writeTracks ({ { "Drums " + styleName, notes, drums.channel } }, ctx.processor.currentBpm(), "drums " + styleName);
    }
    const bool usePattern = value (ctx, P::PatOn) >= 0.5f;
    lane = juce::jlimit (0, vibe::kLanes - 1, lane);
    auto seq = ctx.processor.getSequencer();
    if (! all)
        seq.settings[(size_t) lane].enabled = true;       // a lane's own clip, even while the lane is off
    const auto notes = midiexport::renderClip (settings, seq, 4, usePattern, ctx.processor.currentBpm(),
                                               all ? midiexport::kAllLanes : midiexport::laneBit (lane));
    const auto& p = seq.lanes[(size_t) (all ? 0 : lane)];
    juce::String name = keySummary().upToFirstOccurrenceOf (dot, false, false);
    name << " " << (all ? juce::String() : juce::String (vibe::laneName (lane)) + " ")
         << (p.edited ? juce::String ("custom") : juce::String (spec (P::PatStyle).choices[juce::jlimit (0, vibe::numStyles() - 1, p.style)]));
    // Generate: the enabled drum lane joins as its own track (SPEC 9.5 / PF-041).
    std::vector<midiexport::Track> tracksOut { { name, notes, 1 } };
    if (all && drums.enabled)
        if (auto drumNotes = midiexport::renderDrumClip (drums, 4, swing, drumGroove, ctx.processor.currentBpm(), seq.seed, drumFeel); ! drumNotes.empty())
            tracksOut.push_back ({ "Drums", std::move (drumNotes), drums.channel });
    return midiexport::writeTracks (tracksOut, ctx.processor.currentBpm(), name);
}

} // namespace vf::ui
