#include "PluginEditor.h"
#include "theory/LaneLocks.h"

using namespace vf::ui;

VibeForgeEditor::VibeForgeEditor (VibeForgeProcessor& p)
    : AudioProcessorEditor (&p),
      owner (p),
      ctx { p, p.getApvts() },
      header (ctx),
      macros (ctx),
      keyboard (ctx),
      browser (ctx)
{
    setLookAndFeel (&lnf.get());
    ctx.toast = [this] (const juce::String& m) { showToast (m); };
    ctx.toastAction = [this] (const juce::String& m, const juce::String& label, std::function<void()> action)
    {
        showToast (m, label, std::move (action));
    };
    ctx.refreshPresets = [this] { browser.refresh(); };
    ctx.highlightKeys = [this] (std::vector<std::pair<int, juce::Colour>> notes) { keyboard.setHighlights (std::move (notes)); };
    ctx.generateSound = [this] (const juce::String& text)
    {
        prompt.setPromptText (text);
        owner.getAi().generate (text, prompt.getMutateAmount(), prompt.getLocks());
    };
    ctx.saveVibe = [this]
    {
        // While a lane's sound is open in SOUND the parameters hold it, not the main sound (SEQ-3 review I2).
        if (const int editing = owner.editingLane(); editing >= 0)
            showToast ("The " + vf::vibe::laneSlotName (editing) + " sound is open in SOUND - Done or Cancel first, then Save vibe");
        else
            browser.showSaveDialog (true);
    };
    ctx.selectPage = [this] (int page) { selectTab (page); };
    ctx.browseForLane = [this] (int lane)              // SEQ-3: the library picks a VIBE lane's sound
    {
        browserPanel.openForLane (vf::vibe::laneSlotName (lane), vf::vibe::laneRoleKeys (lane), [this, lane] (const juce::File& file)
        {
            const auto sound = owner.laneSoundFromPreset (file);
            if (! sound.own)
                showToast ("Could not read " + file.getFileName());
            else
                vf::ui::giveLaneSound (ctx, lane, sound);
        });
    };

    addAndMakeVisible (content);
    content.addAndMakeVisible (header);
    content.addAndMakeVisible (prompt);
    content.addAndMakeVisible (macros);
    content.addAndMakeVisible (keyboard);

    auto& ai = owner.getAi();
    ai.addChangeListener (this);
    prompt.onGenerate = [this] (const juce::String& text) { owner.getAi().generate (text, prompt.getMutateAmount(), prompt.getLocks()); };
    prompt.onReroll = [this] { owner.getAi().reroll (prompt.getMutateAmount(), prompt.getLocks()); };
    prompt.onChooseVariant = [this] (int i) { owner.getAi().choose (i); };
    prompt.onBack = [this] { owner.getAi().historyBack(); };
    prompt.onForward = [this] { owner.getAi().historyForward(); };
    if (owner.restoredPrompt.isNotEmpty())
        prompt.setPromptText (owner.restoredPrompt);

    header.onBrowse = [this] { if (browserPanel.isVisible()) browserPanel.close(); else browserPanel.open(); };
    header.onPrev = [this] { browser.step (-1); };
    header.onNext = [this] { browser.step (1); };
    header.onSave = [this] { browser.showSaveDialog (false); };
    browser.onPresetChanged = [this] { updateHeader(); };

    // Factory presets are generated in the background on first run (never from the unit tests: they would
    // rewrite the real library in ~/Music).
   #if ! VIBEFORGE_TESTS
    ai.ensureFactoryPresets ([safe = juce::Component::SafePointer<VibeForgeEditor> (this)] (int written)
    {
        if (safe == nullptr) return;
        safe->browser.refresh();
        if (written > 0)
            safe->showToast (juce::String (written) + " factory presets created in Music/VibeForge/Presets");
    });
   #endif

    static const char* tabNames[] { "SOUND", "MOD", "SAMPLE", "FX", "VIBE", "MOTION", "SETTINGS" };
    pages.push_back (std::make_unique<SoundPage> (ctx));
    pages.push_back (std::make_unique<ModPage> (ctx));
    pages.push_back (std::make_unique<SamplePage> (ctx));
    pages.push_back (std::make_unique<FxPage> (ctx));
    pages.push_back (std::make_unique<VibePage> (ctx));
    pages.push_back (std::make_unique<MotionPage> (ctx));
    {
        auto settings = std::make_unique<SettingsPage> (ctx);
        auto aiSection = std::make_unique<AiSettings> (ctx);
        aiSection->onFactoryPresetsRebuilt = [this] { browser.refresh(); };
        settings->setAiSection (std::move (aiSection));
        pages.push_back (std::move (settings));
    }

    for (int i = 0; i < (int) pages.size(); ++i)
    {
        auto t = std::make_unique<juce::TextButton> (tabNames[i]);
        t->setClickingTogglesState (false);
        t->getProperties().set ("tab", true);
        t->onClick = [this, i] { selectTab (i); };
        content.addAndMakeVisible (*t);
        tabs.push_back (std::move (t));
        content.addChildComponent (*pages[(size_t) i]);
    }
    selectTab (0);
    content.addChildComponent (browserPanel);   // over the tabs and pages; the macros and keyboard stay usable
    content.addChildComponent (editBanner);     // SEQ-3: in the tab row while a lane's sound is open in SOUND
    editBanner.onFinished = [this] { selectTab (4); };
    content.addChildComponent (toast);          // over everything
    laneReportSeen = owner.laneReport().serial; // reports from before the window opened are old news

    // Help: hover info along the bottom, a guide per page.
    content.addAndMakeVisible (helpBar);
    prompt.getProperties().set ("helpTopic", "prompt");
    header.getProperties().set ("helpTopic", "presets");
    macros.getProperties().set ("helpTopic", "macros");
    keyboard.getProperties().set ("helpTopic", "keyboard");
    guideButton.setTooltip ("Guide: how to use this page, step by step");
    guideButton.onClick = [this]
    {
        static const char* names[] { "SOUND", "MOD", "SAMPLE", "FX", "VIBE", "MOTION", "SETTINGS" };
        HelpCard::show (vf::help::guideForPage (names[juce::jlimit (0, 6, currentTab)]), guideButton);
    };
    content.addAndMakeVisible (guideButton);
    juce::Desktop::getInstance().addGlobalMouseListener (this);

    ctx.setUiScale = [this] (float scale) { setUiScale (scale); };
    ctx.uiScale = [this] { return uiScale; };
    uiScale = snapScale (owner.uiScale.load());
    setConstrainer (&constrainer);
    setResizable (true, true);
    setSize (juce::roundToInt ((float) kBaseWidth * uiScale), juce::roundToInt ((float) kBaseHeight * uiScale));
    updateFromAi();
    // The MIDI keyboards (PF-044), listed after the first paint (JUCE's first listing sets up its CoreMIDI client);
    // later changes rescan. Notes played count towards Auto while the editor is open.
    owner.setEditorOpen (true);
    juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<VibeForgeEditor> (this)]
    {
        if (safe != nullptr)
            safe->owner.getHardware().start();
    });
    updateKeyboardZone();
    startTimerHz (10);
}

VibeForgeEditor::~VibeForgeEditor()
{
    owner.setEditorOpen (false);
    juce::Desktop::getInstance().removeGlobalMouseListener (this);
    owner.getAi().removeChangeListener (this);
    setLookAndFeel (nullptr);
}

void VibeForgeEditor::updateFromAi()
{
    auto& ai = owner.getAi();
    prompt.setBusy (ai.isBusy());
    prompt.setHistoryState (ai.canGoBack(), ai.canGoForward());

    const auto& variants = ai.variants();
    juce::StringArray labels, tips;
    for (const auto& v : variants)
    {
        labels.add (v.label);
        tips.add (v.name + "  -  " + v.summary);
    }
    prompt.setVariantLabels (labels, tips, ai.selected());
    std::vector<float> matches;                    // B3: CLAP prompt match per chip (NaN, shown as nothing, without the AI pack)
    for (const auto& v : variants) matches.push_back (v.match);
    prompt.setVariantScores (matches);

    // Local AI badge: Ready = green dot, Working = magenta, pulsing.
    header.setAiStatus (juce::String::fromUTF8 (ai.status() == vf::AiService::Status::Working ? "Local AI \xc2\xb7 Working" : "Local AI \xc2\xb7 Ready"),
                        ai.status() == vf::AiService::Status::Working);

    const auto understanding = ai.understanding();
    prompt.setUnderstanding (understanding.isNotEmpty() ? juce::String::fromUTF8 ("\xe2\x86\x92 ") + understanding : juce::String(),
                             colours::textDim);

    // A newly generated sound replaces the preset name until it is saved.
    if (ai.currentSoundName().isNotEmpty() && ai.currentSoundName() != lastAiName)
    {
        lastAiName = ai.currentSoundName();
        if (lastAiName != owner.currentPresetName)
        {
            owner.currentPresetName = lastAiName;
            owner.currentPresetFile = juce::File();
        }
    }
    updateHeader();
}

void VibeForgeEditor::updateHeader()
{
    header.setPresetName (owner.currentPresetName, ! owner.currentPresetFile.existsAsFile() && owner.currentPresetName != "Init");
}

void VibeForgeEditor::updateEditBanner()
{
    // A lane's sound open in SOUND (SEQ-3): the banner joins the tab row and the MACROS strip says whose macros they are.
    const int editing = owner.editingLane();
    if (editing == editShown)
        return;
    editShown = editing;
    layoutContent();
    editBanner.setVisible (editing >= 0);
    editBanner.repaint();
    macros.repaint();
    content.repaint();
}

void VibeForgeEditor::selectTab (int index)
{
    updateEditBanner();
    currentTab = juce::jlimit (0, (int) pages.size() - 1, index);
    for (int i = 0; i < (int) pages.size(); ++i)
    {
        pages[(size_t) i]->setVisible (i == currentTab);
        tabs[(size_t) i]->setToggleState (i == currentTab, juce::dontSendNotification);
    }
}

void VibeForgeEditor::showToast (const juce::String& message)
{
    showToast (message, {}, nullptr);
}

void VibeForgeEditor::showToast (const juce::String& message, const juce::String& buttonLabel, std::function<void()> action)
{
    toast.show (message, buttonLabel, std::move (action));
    const int textW = juce::GlyphArrangement::getStringWidthInt (font (sizes::toastFont), message) + 40;
    const int w = juce::jmin (kBaseWidth - 40, textW + (toast.button.isVisible() ? sizes::toastButtonW + 8 : 0));
    toast.setBounds (juce::Rectangle<int> (w, sizes::toastH)
                         .withCentre ({ kBaseWidth / 2, kBaseHeight - sizes::macrosH - sizes::keyboardH - sizes::toastLift }));
    toast.toFront (false);
}

VibeForgeEditor::Toast::Toast()
{
    setInterceptsMouseClicks (false, true);        // only the button takes clicks; the page under it stays usable
    button.getProperties().set ("accent", true);
    button.onClick = [this]
    {
        auto action = std::move (onButton);
        hide();
        if (action)
            action();
    };
    addChildComponent (button);
}

void VibeForgeEditor::Toast::show (const juce::String& message, const juce::String& buttonLabel, std::function<void()> action)
{
    text = message;
    onButton = std::move (action);
    button.setButtonText (buttonLabel);
    button.setVisible (buttonLabel.isNotEmpty() && onButton != nullptr);
    untilMs = juce::Time::getMillisecondCounterHiRes() + (button.isVisible() ? sizes::toastActionMs : sizes::toastMs);
    setVisible (true);
    resized();
    repaint();
}

void VibeForgeEditor::Toast::hide()
{
    text.clear();
    onButton = nullptr;
    setVisible (false);
}

void VibeForgeEditor::Toast::resized()
{
    button.setBounds (getLocalBounds().removeFromRight (sizes::toastButtonW).reduced (4));
}

void VibeForgeEditor::Toast::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    g.setColour (colours::panelRaised.withAlpha (0.96f));
    g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
    g.setColour (colours::cyan.withAlpha (0.6f));
    g.drawRoundedRectangle (r.reduced (0.5f), r.getHeight() * 0.5f, 1.0f);
    g.setColour (colours::text);
    g.setFont (font (sizes::toastFont));
    g.drawText (text, getLocalBounds().withTrimmedRight (button.isVisible() ? sizes::toastButtonW : 0), juce::Justification::centred, true);
}

void VibeForgeEditor::timerCallback()
{
    // Status bar: real values only (SPEC 7.5, N5).
    {
        juce::StringArray values;
        if (const double sr = owner.getSampleRate(); sr > 0.0)
            values.add (juce::String::formatted ("%.1f kHz", sr / 1000.0));
        values.add (juce::String::formatted ("DSP %.1f %%", 100.0 * owner.getDspLoad()));
        helpBar.setStatus (values, owner.isNonRealtime());
    }

    owner.diceLocks.store (prompt.getLocks());     // Dice keeps the locked sections too
    updateKeyboardZone();

    int cc = -1, param = -1;
    if (owner.getMidiLearn().popLearned (cc, param))
        showToast ((cc >= 1000 ? "Mapped note " + juce::MidiMessage::getMidiNoteName (cc - 1000, true, true, 3)
                               : "Mapped CC" + juce::String (cc))
                   + " to " + vf::paramTable()[(size_t) param].name);

    // What a lane-rewriting action changed (Set vibe, Jam, Extract, a loaded vibe: SEQ-1), with Undo for that step.
    if (const auto& report = owner.laneReport(); report.serial != laneReportSeen)
    {
        laneReportSeen = report.serial;
        const auto step = report.step;
        if (step == 0)
            showToast (report.text);                 // it changed nothing: nothing to undo
        else
            showToast (report.text, "Undo", [this, step]
            {
                const auto name = owner.vibeHistory().undoName();
                showToast (owner.undoVibeStep (step) ? "Undone: " + name
                                                     : juce::String ("Already undone or changed since - use Undo / Redo on the VIBE page"));
            });
    }

    updateEditBanner();

    if (toast.isVisible() && juce::Time::getMillisecondCounterHiRes() > toast.untilMs)
        toast.hide();
}

void VibeForgeEditor::updateKeyboardZone()
{
    // Where one-finger chords and the chord track sit (PF-044): shown once a keyboard size is known.
    if (owner.controllerProfile() == vf::controller::Profile::Unknown)
    {
        keyboard.setZone (1, 0, {});
        return;
    }
    const auto range = owner.controllerRange();
    const auto device = owner.getHardware().deviceName();
    // Note names as the keyboard labels its keys (MIDI 60 = C4), so "C3 to C5" sits over the keys marked C3 and C5.
    keyboard.setZone (range.lo, range.hi, (device.isNotEmpty() ? device : vf::controller::nameOf (owner.controllerProfile())).toUpperCase()
                                              + juce::String::fromUTF8 (" \xc2\xb7 ") + juce::MidiMessage::getMidiNoteName (range.lo, true, true, 4)
                                              + " to " + juce::MidiMessage::getMidiNoteName (range.hi, true, true, 4));
}

float VibeForgeEditor::snapScale (float s)
{
    float best = 1.0f;
    for (float step : kScaleSteps)
        if (std::abs (step - s) < std::abs (best - s))
            best = step;
    return best;
}

void VibeForgeEditor::ScaleConstrainer::checkBounds (juce::Rectangle<int>& bounds, const juce::Rectangle<int>&,
                                                      const juce::Rectangle<int>&, bool, bool, bool, bool)
{
    const float wanted = juce::jmax ((float) bounds.getWidth() / (float) kBaseWidth, (float) bounds.getHeight() / (float) kBaseHeight);
    const float s = snapScale (wanted);
    bounds.setSize (juce::roundToInt ((float) kBaseWidth * s), juce::roundToInt ((float) kBaseHeight * s));
}

void VibeForgeEditor::setUiScale (float s)
{
    s = snapScale (s);
    owner.uiScale.store (s);
    if (std::abs (s - uiScale) < 1.0e-3f && getWidth() == juce::roundToInt ((float) kBaseWidth * s))
        return;
    uiScale = s;
    setSize (juce::roundToInt ((float) kBaseWidth * s), juce::roundToInt ((float) kBaseHeight * s));
}

void VibeForgeEditor::paint (juce::Graphics& g)
{
    g.fillAll (colours::background);
}

void VibeForgeEditor::resized()
{
    // The window always has the base aspect ratio (the constrainer snaps it): scale the content.
    uiScale = snapScale ((float) getWidth() / (float) kBaseWidth);
    owner.uiScale.store (uiScale);
    content.setTransform (juce::AffineTransform::scale ((float) getWidth() / (float) kBaseWidth,
                                                        (float) getHeight() / (float) kBaseHeight));
    content.setBounds (0, 0, kBaseWidth, kBaseHeight);
}

void VibeForgeEditor::paintContent (juce::Graphics& g)
{
    uint64_t key = 0;
    for (int v : { topCard.getX(), topCard.getY(), topCard.getWidth(), topCard.getHeight(),
                   tabWell.getX(), tabWell.getY(), tabWell.getWidth(), tabWell.getHeight() })
        key = (key ^ (uint64_t) (uint32_t) v) * 1099511628211ull;
    chassisLayer.draw (g, content.getLocalBounds(), key, [this] (juce::Graphics& bg, juce::Rectangle<int> area)
    {
        vf::ui::chassis::drawBackground (bg, area);
        vf::ui::chassis::drawCardShadow (bg, topCard.toFloat());
        vf::ui::chassis::drawCard (bg, topCard.toFloat());
        vf::ui::chassis::drawInset (bg, tabWell.toFloat());
    });
}

void VibeForgeEditor::layoutContent()
{
    auto r = content.getLocalBounds();
    helpBar.setBounds (r.removeFromBottom (22));
    header.setBounds (r.removeFromTop (sizes::headerH));
    prompt.setBounds (r.removeFromTop (sizes::promptH));
    topCard = header.getBounds().getUnion (prompt.getBounds()).reduced (4, 3);

    keyboard.setBounds (r.removeFromBottom (sizes::keyboardH).reduced (sizes::gap, 4));
    keyboard.fitKeysToWidth();
    macros.setBounds (r.removeFromBottom (sizes::macrosH));

    auto tabRow = r.removeFromTop (sizes::tabsH).reduced (sizes::gap, 3);
    const bool editing = editShown >= 0;                 // SEQ-3: narrower tabs make room for the edit banner
    const int tabW = juce::jmin (editing ? sizes::editBannerTabW : 110, tabRow.getWidth() / juce::jmax (1, (int) tabs.size()));
    guideButton.setBounds (tabRow.removeFromRight (86));
    tabRow.removeFromRight (sizes::gap);
    editBanner.setBounds (tabRow.withLeft (tabRow.getX() + (int) tabs.size() * tabW + sizes::gap).expanded (0, 1));
    tabWell = tabRow.withWidth (juce::jmin (tabRow.getWidth(), (int) tabs.size() * (tabW + 4) - 4 + 6)).expanded (0, 1)
                    .withX (tabRow.getX() - 3);
    for (auto& t : tabs)
    {
        t->setBounds (tabRow.removeFromLeft (tabW - 4));
        tabRow.removeFromLeft (4);
    }

    const auto pageArea = r.reduced (sizes::gap, 4);
    for (auto& p : pages)
        p->setBounds (pageArea);
    browserPanel.setBounds (pageArea.withTop (tabRow.getY() - 3));
}

bool VibeForgeEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& f : files)
        if (juce::File (f).hasFileExtension ("wav;wave;aif;aiff;flac;ogg;mp3;m4a;caf"))
            return true;
    return false;
}

void VibeForgeEditor::filesDropped (const juce::StringArray& files, int, int)
{
    for (const auto& f : files)
        if (vf::sampleio::isSupported (juce::File (f)))
        {
            owner.getSamples().loadFile (juce::File (f));
            selectTab (2);
            showToast ("Loading " + juce::File (f).getFileName() + " - press Match sound to build a synth patch from it");
            return;
        }
}

void VibeForgeEditor::mouseMove (const juce::MouseEvent& e)
{
    // Global listener: e.eventComponent is whatever is under the mouse anywhere on screen.
    auto* c = e.eventComponent;
    if (c == nullptr || (c != this && ! isParentOf (c)))
        return;
    if (auto entry = vf::ui::helpFor (c, this))
        helpBar.setEntry (*entry);
}

void VibeForgeEditor::mouseExit (const juce::MouseEvent& e)
{
    if (e.eventComponent == this)
        helpBar.clear();
}
