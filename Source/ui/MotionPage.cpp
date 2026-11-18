#include "MotionPage.h"
#include "Visualizers.h"
#include "../theory/VibeDescriber.h"

namespace vf::ui
{

using namespace motion;

namespace
{
    float value (UiContext& ctx, P p) { return ctx.apvts.getRawParameterValue (spec (p).id)->load(); }

    // Genre / key the ear candy should fit: the Vibe settings when Vibe is on, else the description.
    Genre currentGenre (UiContext& ctx)
    {
        return ctx.processor.vibeText.isNotEmpty() ? theory::describeVibe (ctx.processor.vibeText).genre : Genre::Generic;
    }
}

//==============================================================================
ScenePad::ScenePad (UiContext& c, Scene s) : ctx (c), scene (s)
{
    setTooltip (juce::String (definition (s).name) + ": " + definition (s).description
                + ". Starts on the next bar. Right-click to map a pad on your controller (notes or CC, momentary or toggle).");
    setMouseCursor (juce::MouseCursor::PointingHandCursor);
    setRepaintsOnMouseActivity (true);
    startTimerHz (30);
}

void ScenePad::trigger()
{
    ctx.processor.triggerScene (scene);
}

void ScenePad::timerCallback()
{
    const auto& st = ctx.processor.getMotion().status[(size_t) scene];
    const int state = st.state.load();
    float progress = 0.0f;
    if (state == (int) MotionEngine::State::Running)
        progress = (float) juce::jlimit (0.0, 1.0, (ctx.processor.currentPpq() - st.startPpq.load()) / std::max (0.01, st.lengthBeats.load()));
    const auto& ml = ctx.processor.getMidiLearn();
    juce::String map;
    int channel = 0;
    if (const int note = ml.noteForParam (triggerParam (scene), &channel); note >= 0)
        map = juce::MidiMessage::getMidiNoteName (note, true, true, 3) + (channel > 0 ? " ch" + juce::String (channel) : juce::String());
    else if (const int cc = ml.ccForParam (triggerParam (scene)); cc >= 0)
        map = "CC" + juce::String (cc);
    if (state != lastState || std::abs (progress - lastProgress) > 0.005f || map != mapping)
    {
        lastState = state;
        lastProgress = progress;
        mapping = map;
        repaint();
    }
}

void ScenePad::paint (juce::Graphics& g)
{
    // A hardware pad: tactile face; armed = amber outline, running = cyan outline and a glowing
    // progress fill (glows only while the scene moves).
    const auto r = getLocalBounds().toFloat().reduced (2.0f);
    const bool armed = lastState == (int) MotionEngine::State::Armed;
    const bool running = lastState == (int) MotionEngine::State::Running;
    chassis::drawTactile (g, r, false, isMouseOver(), isMouseButtonDown());
    if (running)
    {
        const auto fill = r.withWidth (r.getWidth() * lastProgress);
        juce::Path shape;
        shape.addRoundedRectangle (fill, sizes::corner);
        chassis::drawGlow (g, shape, colours::cyan, 0, 1.0f);
        g.setColour (colours::cyan.withAlpha (0.28f));
        g.fillPath (shape);
    }
    if (running || armed)
    {
        g.setColour (running ? colours::cyan : colours::amber);
        g.drawRoundedRectangle (r, sizes::corner, 1.5f);
    }

    g.setColour (colours::text);
    g.setFont (type::preset (15.0f));
    g.drawText (definition (scene).name, r.reduced (10.0f, 6.0f).removeFromTop (22.0f), juce::Justification::centredLeft);
    g.setColour (armed ? colours::amber : colours::textDim);
    g.setFont (type::value (10.5f));
    const juce::String sub = armed ? juce::String ("starts on the next bar...")
                                   : running ? juce::String (juce::roundToInt (lastProgress * 100.0f)) + "%"
                                             : [this] {
                                                   const float beats = definition (scene).fixedBeats;
                                                   if (beats <= 0.0f) return juce::String ("uses Length");
                                                   return beats >= 4.0f ? juce::String ((int) (beats / 4.0f)) + " bar" : juce::String ((int) beats) + " beats";
                                               }();
    g.drawText (sub, r.reduced (10.0f, 6.0f).withTrimmedTop (22.0f), juce::Justification::topLeft);
    if (mapping.isNotEmpty())
    {
        const float w = (float) juce::GlyphArrangement::getStringWidthInt (type::value (10.0f), mapping) + 12.0f;
        auto badge = r.withHeight (18.0f).withLeft (r.getRight() - w).translated (-6.0f, 6.0f);
        g.setColour (colours::violetFill);
        g.fillRoundedRectangle (badge, sizes::corner);
        g.setColour (colours::text);
        g.setFont (type::value (10.0f));
        g.drawText (mapping, badge, juce::Justification::centred);
    }
}

void ScenePad::mouseDown (const juce::MouseEvent& e)
{
    if (! e.mods.isPopupMenu())
    {
        trigger();
        return;
    }
    juce::PopupMenu m;
    m.addItem (1, "MIDI Learn - press a pad (notes, or CC pads that send on / off)");
    m.addItem (3, "MIDI Learn - toggle pad (CC pads that switch on, then off, on alternate presses)");
    m.addItem (2, "Clear MIDI mapping", mapping.isNotEmpty());
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
                     [safe = juce::Component::SafePointer<ScenePad> (this)] (int r)
    {
        if (safe == nullptr || r == 0) return;
        auto& ml = safe->ctx.processor.getMidiLearn();
        if (r == 1) { ml.arm (triggerParam (safe->scene), CcMode::PadMomentary); safe->ctx.toast ("Press a pad on your controller..."); }
        if (r == 3) { ml.arm (triggerParam (safe->scene), CcMode::PadToggle); safe->ctx.toast ("Press a pad on your controller (toggle mode)..."); }
        if (r == 2) { ml.clearParam (triggerParam (safe->scene)); safe->ctx.toast ("Mapping cleared"); }
    });
}

//==============================================================================
void ClipView::setAudio (const juce::AudioBuffer<float>* audio)
{
    peaks.clear();
    if (audio != nullptr && audio->getNumSamples() > 0)
    {
        const int cols = std::max (1, getWidth());
        const int n = audio->getNumSamples();
        for (int c = 0; c < cols; ++c)
        {
            const int from = (int) ((juce::int64) n * c / cols), to = std::max (from + 1, (int) ((juce::int64) n * (c + 1) / cols));
            const auto range = juce::FloatVectorOperations::findMinAndMax (audio->getReadPointer (0, from), to - from);
            peaks.push_back ({ range.getStart(), range.getEnd() });
        }
    }
    repaint();
}

void ClipView::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    chassis::drawScopeWell (g, r, 8, 4);
    if (peaks.empty())
    {
        g.setColour (colours::textDim);
        g.setFont (type::label (11.0f));
        g.drawText ("Rendered ear candy appears here", r, juce::Justification::centred);
        return;
    }
    juce::Path wave;
    const float mid = r.getCentreY(), half = r.getHeight() * 0.45f;
    for (size_t c = 0; c < peaks.size(); ++c)
        wave.addRectangle (r.getX() + (float) c, mid - peaks[c].second * half, 1.0f, std::max (1.0f, (peaks[c].second - peaks[c].first) * half));
    g.setColour (colours::amber.withAlpha (0.85f));
    g.fillPath (wave);
}

//==============================================================================
EarCandyPanel::EarCandyPanel (UiContext& c) : Panel (c, "Ear candy", std::nullopt, colours::amber)
{
    for (int t = 0; t < earcandy::kNumTypes; ++t)
    {
        auto b = std::make_unique<juce::TextButton> (earcandy::name ((earcandy::Type) t));
        b->setClickingTogglesState (true);
        b->setRadioGroupId (4711);
        b->setTooltip (earcandy::description ((earcandy::Type) t));
        b->onClick = [this, t]
        {
            selected = (earcandy::Type) t;
            bars.setSelectedId (earcandy::defaultBars (selected), juce::dontSendNotification);
        };
        addAndMakeVisible (*b);
        typeButtons[(size_t) t] = std::move (b);
    }
    typeButtons[0]->setToggleState (true, juce::dontSendNotification);
    for (int b : { 1, 2, 4, 8, 16 })
        bars.addItem (juce::String (b) + (b == 1 ? " bar" : " bars"), b);
    bars.setSelectedId (earcandy::defaultBars (selected), juce::dontSendNotification);
    addAndMakeVisible (bars);
    renderButton.getProperties().set ("accent", true);
    renderButton.setTooltip ("Renders with your current sound, key and tempo, then plays it");
    renderButton.onClick = [this] { renderAndPreview (selected, bars.getSelectedId()); };
    previewButton.onClick = [this]
    {
        if (ctx.processor.isPreviewing()) ctx.processor.stopPreview();
        else if (lastAudio.getNumSamples() > 0) ctx.processor.previewAudio (lastAudio);
    };
    addAndMakeVisible (renderButton);
    addAndMakeVisible (previewButton);
    addAndMakeVisible (clipView);
    dragButton = std::make_unique<DragMidiButton> (ctx, "Drag WAV", [this]
    {
        if (lastAudio.getNumSamples() == 0) return juce::File();
        if (! lastFile.existsAsFile())
            lastFile = earcandy::writeWav (lastAudio, lastRate, lastName);
        return lastFile;
    }, "Render something first");
    dragButton->setTooltip ("Drag the render into an audio track in Live (or click to save it in Music/VibeForge/Renders)");
    addAndMakeVisible (*dragButton);
    startTimerHz (8);
}

earcandy::Request EarCandyPanel::makeRequest (earcandy::Type type, int numBars) const
{
    earcandy::Request rq;
    rq.type = type;
    rq.bars = std::max (1, numBars);
    rq.bpm = ctx.processor.currentBpm();
    rq.sampleRate = ctx.processor.getSampleRate() > 0.0 ? ctx.processor.getSampleRate() : 48000.0;
    auto heard = ctx.processor.soundAsHeard();              // macros, morph point and sample layer as you hear them
    rq.patch = heard.patch;
    rq.sample = std::move (heard.sample);
    rq.key = juce::roundToInt (value (ctx, P::VibeKey));
    rq.scale = (theory::Scale) juce::jlimit (0, (int) theory::Scale::Count - 1, juce::roundToInt (value (ctx, P::VibeScale)));
    rq.seed = (uint32_t) juce::Time::getMillisecondCounter();
    return rq;
}

void EarCandyPanel::renderAndPreview (earcandy::Type type, int numBars)
{
    if (rendering) return;
    rendering = true;
    status = "Rendering " + juce::String (earcandy::name (type)).toLowerCase() + "...";
    renderButton.setEnabled (false);
    repaint();
    auto rq = makeRequest (type, numBars);
    rq.cancel = renderCancel;
    // The shared pool is deleted (and joined) when the plugin module unloads, and the render stops
    // early once the panel is gone, so no render thread outlives the plugin code.
    AiService::pool().addJob ([rq, token = alive, safe = juce::Component::SafePointer<EarCandyPanel> (this)]
    {
        if (rq.cancel != nullptr && rq.cancel->load())
            return;
        auto audio = earcandy::render (rq);
        juce::MessageManager::callAsync ([rendered = std::move (audio), rq, token, safe]() mutable
        {
            if (! *token || safe == nullptr) return;
            auto& self = *safe;
            self.rendering = false;
            self.renderButton.setEnabled (true);
            self.lastAudio = std::move (rendered);
            self.lastRate = rq.sampleRate;
            self.lastName = juce::String (earcandy::name (rq.type)) + " " + juce::String (rq.bars) + " bars " + juce::String (juce::roundToInt (rq.bpm)) + " BPM";
            self.lastFile = juce::File();
            self.status = self.lastName + " - playing. Drag it into Live.";
            self.clipView.setAudio (&self.lastAudio);
            self.ctx.processor.previewAudio (self.lastAudio);
            self.repaint();
        });
    });
}

void EarCandyPanel::timerCallback()
{
    const auto text = ctx.processor.isPreviewing() ? "Stop" : "Play";
    if (previewButton.getButtonText() != text)
        previewButton.setButtonText (text);
    previewButton.setEnabled (lastAudio.getNumSamples() > 0);
}

void EarCandyPanel::resized()
{
    auto content = getContentArea();
    auto grid = content.removeFromTop (juce::jmin (68, content.getHeight() / 3));
    const int cols = 4, rowsN = 2;
    const int w = (grid.getWidth() - (cols - 1) * 4) / cols, h = (grid.getHeight() - (rowsN - 1) * 4) / rowsN;
    for (int i = 0; i < earcandy::kNumTypes; ++i)
        typeButtons[(size_t) i]->setBounds (grid.getX() + (i % cols) * (w + 4), grid.getY() + (i / cols) * (h + 4), w, h);
    content.removeFromTop (6);
    auto controls = content.removeFromTop (28);
    bars.setBounds (controls.removeFromLeft (90));
    controls.removeFromLeft (6);
    renderButton.setBounds (controls.removeFromLeft (90));
    controls.removeFromLeft (6);
    previewButton.setBounds (controls.removeFromLeft (64));
    controls.removeFromLeft (6);
    dragButton->setBounds (controls);
    content.removeFromTop (6);
    content.removeFromBottom (16);
    clipView.setBounds (content);
    clipView.setAudio (lastAudio.getNumSamples() > 0 ? &lastAudio : nullptr);
}

void EarCandyPanel::paint (juce::Graphics& g)
{
    Panel::paint (g);
    g.setColour (colours::textDim);
    g.setFont (font (11.0f));
    g.drawText (status.isNotEmpty() ? status : juce::String ("Uses your current sound, the Vibe key and the song tempo."),
                getContentArea().removeFromBottom (14), juce::Justification::centredLeft, true);
}

//==============================================================================
IdeasPanel::IdeasPanel (UiContext& c, EarCandyPanel& ec, std::array<ScenePad*, kNumScenes> p)
    : Panel (c, "Ideas", std::nullopt, colours::violet), candy (ec), pads (p)
{
    int id = 1;
    for (auto* s : { "Anywhere", "Intro", "Build-up", "Drop", "Breakdown", "Outro" })
        section.addItem (s, id++);
    section.setSelectedId (1, juce::dontSendNotification);
    section.onChange = [this] { refresh(); };
    addAndMakeVisible (section);
    refresh();
}

void IdeasPanel::refresh()
{
    static const earcandy::Section sections[] { earcandy::Section::Any, earcandy::Section::Intro, earcandy::Section::Build,
                                                earcandy::Section::Drop, earcandy::Section::Breakdown, earcandy::Section::Outro };
    ideas = earcandy::suggest (currentGenre (ctx), sections[juce::jlimit (0, 5, section.getSelectedId() - 1)], 5);
    tryButtons.clear();
    for (size_t i = 0; i < ideas.size(); ++i)
    {
        auto b = std::make_unique<juce::TextButton> ("Try");
        b->onClick = [this, i]
        {
            const auto& idea = ideas[i];
            if (idea.isScene) { pads[(size_t) idea.scene]->trigger(); ctx.toast (idea.title + " armed - it starts on the next bar"); }
            else candy.renderAndPreview (idea.type, idea.bars);
        };
        addAndMakeVisible (*b);
        tryButtons.push_back (std::move (b));
    }
    resized();
    repaint();
}

void IdeasPanel::resized()
{
    auto content = getContentArea();
    section.setBounds (content.removeFromTop (26).removeFromLeft (150));
    content.removeFromTop (6);
    rows.clear();
    // Each idea gets a whole row, its title over its reason; the ones that do not fit are left out instead of drawn over each
    // other (SEQ-4: they overlapped when the panel was short).
    const int fit = content.getHeight() / sizes::ideasRowH;
    for (size_t i = 0; i < ideas.size(); ++i)
    {
        const bool shown = (int) i < fit;
        if (i < tryButtons.size())
            tryButtons[i]->setVisible (shown);
        if (! shown)
            continue;
        auto row = content.removeFromTop (sizes::ideasRowH);
        rows.push_back (row);
        if (i < tryButtons.size())
            tryButtons[i]->setBounds (row.removeFromRight (sizes::ideasTryW).withSizeKeepingCentre (sizes::ideasTryW, sizes::ideasTryH));
    }
}

void IdeasPanel::paint (juce::Graphics& g)
{
    Panel::paint (g);
    for (size_t i = 0; i < rows.size() && i < ideas.size(); ++i)
    {
        auto r = rows[i].withTrimmedRight (sizes::ideasTryW + sizes::ideasTryGap);
        g.setColour (ideas[i].isScene ? colours::cyan : colours::amber);
        g.fillEllipse (juce::Rectangle<float> ((float) r.getX(), (float) r.getY() + 8.0f, 6.0f, 6.0f));
        r.removeFromLeft (12);
        g.setColour (colours::text);
        g.setFont (font (12.5f, true));
        g.drawText (ideas[i].title, r.removeFromTop (r.getHeight() / 2 + 2), juce::Justification::bottomLeft, true);
        g.setColour (colours::textDim);
        g.setFont (font (11.0f));
        g.drawText (ideas[i].why, r, juce::Justification::topLeft, true);
    }
}

//==============================================================================
//==============================================================================
MorphPad::MorphPad (UiContext& c) : ctx (c)
{
    setTooltip ("Morph: drag the dot to blend the four variations (A-D). Generate a sound or roll the dice first. "
                "Morph X / Y can be mapped to a controller or automated in Live; switching Morph off keeps the sound.");
    getProperties().set ("helpTopic", "morph");
    startTimerHz (30);
}

juce::Rectangle<float> MorphPad::padArea() const
{
    return getLocalBounds().toFloat().reduced (4.0f, 4.0f);
}

std::pair<float, float> MorphPad::positionFor (juce::Point<float> p) const
{
    const auto a = padArea().reduced (14.0f, 14.0f);
    return { juce::jlimit (0.0f, 1.0f, (p.x - a.getX()) / a.getWidth()), juce::jlimit (0.0f, 1.0f, (p.y - a.getY()) / a.getHeight()) };
}

void MorphPad::timerCallback()
{
    const auto p = ctx.processor.getPatchFromParameters();
    const bool on = p.on (P::MorphOn);
    const auto serial = ctx.processor.getAi().currentSerial();
    if (on != lastOn || std::abs (p[P::MorphX] - lastX) > 1.0e-4f || std::abs (p[P::MorphY] - lastY) > 1.0e-4f || serial != lastSerial)
    {
        lastOn = on;
        lastX = p[P::MorphX];
        lastY = p[P::MorphY];
        lastSerial = serial;
        repaint();
    }
}

void MorphPad::paint (juce::Graphics& g)
{
    const auto area = padArea();
    chassis::drawScopeWell (g, area, 4, 4);
    const auto a = area.reduced (14.0f, 14.0f);

    // Corners = the A-D variation slots (the same data as the top bar).
    const auto& variants = ctx.processor.getAi().variants();
    const juce::Colour cornerColours[4] { colours::cyan, colours::magenta, colours::amber, colours::violet };
    const auto w = morph::weights (lastX, lastY);
    for (int k = 0; k < 4; ++k)
    {
        const auto [cx, cy] = morph::cornerPosition (k);
        const juce::Point<float> pt { a.getX() + a.getWidth() * cx, a.getY() + a.getHeight() * cy };
        const float size = 10.0f + (lastOn ? 10.0f * w[(size_t) k] : 0.0f);
        g.setColour (cornerColours[k].withAlpha (lastOn ? 0.35f + 0.65f * w[(size_t) k] : 0.35f));
        g.fillEllipse (juce::Rectangle<float> (size, size).withCentre (pt));
        g.setColour (colours::text.withAlpha (lastOn ? 0.9f : 0.5f));
        g.setFont (type::value (10.5f));
        const juce::String letter = juce::String::charToString ((juce::juce_wchar) ('A' + k));
        const juce::String name = (size_t) k < variants.size() ? variants[(size_t) k].summary : juce::String();
        auto label = juce::Rectangle<float> (a.getWidth() * 0.45f, 16.0f);
        label = cx < 0.5f ? label.withX (pt.x + 10.0f) : label.withRightX (pt.x - 10.0f);
        label = cy < 0.5f ? label.withY (pt.y - 7.0f) : label.withBottomY (pt.y + 7.0f);
        g.drawText (letter + (name.isNotEmpty() ? "  " + name : juce::String()), label,
                    cx < 0.5f ? juce::Justification::centredLeft : juce::Justification::centredRight, true);
    }

    if (lastOn)
    {
        const juce::Point<float> dot { a.getX() + a.getWidth() * lastX, a.getY() + a.getHeight() * lastY };
        chassis::drawGlowDot (g, dot, 6.0f, colours::white, dragging ? 1 : 0);
    }
    else
    {
        g.setColour (colours::textDim);
        g.setFont (type::label (11.5f));
        g.drawFittedText (variants.empty() ? "Roll the dice (or generate a sound),\nthen drag here to morph"
                                           : "Drag here to morph\nbetween A, B, C and D",
                          a.reduced (24.0f, 0.0f).toNearestInt(), juce::Justification::centred, 3);
    }
    if (lastOn)
    {
        g.setColour (colours::cyan);                 // morph is the selected way of playing A-D
        g.drawRoundedRectangle (area, sizes::corner, 1.5f);
    }
}

void MorphPad::mouseDown (const juce::MouseEvent& e)
{
    dragging = true;
    for (auto prm : { P::MorphX, P::MorphY })
        ctx.processor.getParam (prm)->beginChangeGesture();
    const auto [x, y] = positionFor (e.position);
    ctx.processor.startMorph (x, y);
}

void MorphPad::mouseDrag (const juce::MouseEvent& e)
{
    const auto [x, y] = positionFor (e.position);
    for (auto [prm, v] : { std::pair { P::MorphX, x }, std::pair { P::MorphY, y } })
        ctx.processor.getParam (prm)->setValueNotifyingHost (spec (prm).normalise (v));
}

void MorphPad::mouseUp (const juce::MouseEvent&)
{
    if (! dragging) return;
    dragging = false;
    for (auto prm : { P::MorphX, P::MorphY })
        ctx.processor.getParam (prm)->endChangeGesture();
}

DiceButton::DiceButton (UiContext& c) : juce::TextButton ("Dice"), ctx (c)
{
    setTooltip ("Dice: four new variations of the current sound in A-D (Amount sets how far they stray). "
                "Back returns to the previous sound. Right-click to map a pad or key.");
    getProperties().set ("helpTopic", "morph");
}

void DiceButton::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu())
    {
        juce::PopupMenu m;
        m.addItem (1, "MIDI Learn - press a pad or key (each press rolls the dice)");
        m.addItem (2, "Clear MIDI mapping");
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
                         [safe = juce::Component::SafePointer<DiceButton> (this)] (int r)
        {
            if (safe == nullptr || r == 0) return;
            auto& ml = safe->ctx.processor.getMidiLearn();
            if (r == 1) { ml.arm (P::Dice, CcMode::PadMomentary); safe->ctx.toast ("Press a pad on your controller..."); }
            if (r == 2) { ml.clearParam (P::Dice); safe->ctx.toast ("Mapping cleared"); }
        });
        return;
    }
    juce::TextButton::mouseDown (e);
    ctx.processor.rollDice();
    ctx.toast ("Rolling the dice...");
}

//==============================================================================
MotionPage::MotionPage (UiContext& c) : Page (c)
{
    auto* scenes = panel ("Motion scenes", std::nullopt, colours::cyan);
    std::array<ScenePad*, kNumScenes> pads {};
    for (int s = 0; s < kNumScenes; ++s)
        pads[(size_t) s] = scenes->make<ScenePad> (ctx, (Scene) s);
    scenes->make<ChoiceBox> (ctx, P::SceneLength, "Length");
    scenes->make<Knob> (ctx, P::MotionAmount, "Amount");
    scenes->make<Toggle> (ctx, P::MotionPrint, "Print to Live automation");
    scenes->setColumns (3);

    auto ear = std::make_unique<EarCandyPanel> (ctx);
    auto* earPtr = ear.get();
    addAndMakeVisible (*ear);
    panels.push_back (std::move (ear));

    auto ideas = std::make_unique<IdeasPanel> (ctx, *earPtr, pads);
    auto* ideasPtr = ideas.get();
    addAndMakeVisible (*ideas);
    panels.push_back (std::move (ideas));

    auto* morphPanel = panel ("Morph", P::MorphOn, colours::violet);
    morphPanel->makeVisual<MorphPad> (false, 0.76f, ctx);
    morphPanel->make<DiceButton> (ctx);
    morphPanel->make<Knob> (ctx, P::DiceAmount, "Amount");
    morphPanel->setColumns (2);

    // SEQ-4: the drum pattern lines moved to VIBE's drum editor (its Text view and line rows); the panels take the page.
    rightColumn = std::make_unique<Stack> (*morphPanel, *ideasPtr, 0.55f);
    addRow (1.0f, { { scenes, 0.35f }, { earPtr, 0.33f }, { rightColumn.get(), 0.32f } });
}

} // namespace vf::ui
