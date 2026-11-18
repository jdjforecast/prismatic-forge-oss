#include "BrowserPanel.h"
#include "../ai/AiService.h"
#include "../ai/StyleCatalog.h"
#include "../render/OfflineRenderer.h"
#include <set>

namespace vf::ui
{

namespace
{
    // Presets store role / genre keys ("lead", "techno"); the browser shows the display names.
    juce::String roleName (const juce::String& key)
    {
        const int r = StyleCatalog::roleIndex (key);
        return r >= 0 ? juce::String (roleInfo()[(size_t) r].display) : key;
    }

    juce::String genreName (const juce::String& key)
    {
        for (const auto& g : genreInfo())
            if (key == g.key) return g.display;
        return key;
    }

    const juce::String star = juce::String::fromUTF8 ("\xe2\x98\x85");
    const juce::String heart = juce::String::fromUTF8 ("\xe2\x99\xa5");
}

BrowserPanel::BrowserPanel (UiContext& c, PresetBrowser& b) : ctx (c), browser (b)
{
    search.setTextToShowWhenEmpty ("Search: name, sound, genre, tag...", colours::textFaint);
    search.setFont (font (13.0f));
    search.onTextChange = [this] { rebuild(); };
    search.onReturnKey = [this] { if (! rows.empty()) loadRow (std::max (0, list.getSelectedRow())); };

    source.addItemList ({ "All sources", "Factory", "User", "Imported" }, 1);
    sort.addItemList ({ "Sort by name", "Sort by rating", "Sort by sound type" }, 1);
    for (auto* cb : { &source, &role, &genre, &sort })
    {
        cb->setSelectedItemIndex (0, juce::dontSendNotification);
        cb->onChange = [this] { rebuild(); };
        addAndMakeVisible (*cb);
    }
    for (auto* t : { &favouritesOnly, &hideRough, &hoverPreview })
    {
        t->onClick = [this] { rebuild(); };
        addAndMakeVisible (*t);
    }
    hideRough.setToggleState (true, juce::dontSendNotification);
    hoverPreview.setToggleState (true, juce::dontSendNotification);
    hoverPreview.setTooltip ("Preview on hover: rest the mouse on a preset to hear a short phrase of it (rendered from the preset, "
                             "played at -6 dB). Double-click to load it.");
    hideRough.setTooltip ("Hide rough imports: imported presets the synth could not get close to (under 20 % similar).");
    loadVibes.setTooltip ("Presets saved with a vibe also set the key, chords and sequencer when loaded.");
    loadVibes.onClick = [this] { browser.loadVibeWithPreset = loadVibes.getToggleState(); };
    addAndMakeVisible (loadVibes);

    loadButton.getProperties().set ("primary", true);
    loadButton.onClick = [this] { loadRow (list.getSelectedRow()); };
    similarButton.setTooltip ("More like this: presets that sound closest to the selected one (oscillators, filter, envelope, effects).");
    similarButton.onClick = [this] { findSimilar (list.getSelectedRow()); };
    showAll.onClick = [this] { similarTo.clear(); rebuild(); };
    moreButton.setTooltip ("Favourite / delete the current preset, show the presets folder, refresh the list");
    moreButton.onClick = [this] { browser.showMenu (&moreButton); };
    closeButton.onClick = [this] { close(); };
    for (auto* btn : { &loadButton, &similarButton, &showAll, &moreButton, &closeButton })
        addAndMakeVisible (*btn);
    addAndMakeVisible (search);

    list.setRowHeight (36);
    list.setColour (juce::ListBox::backgroundColourId, colours::background);
    list.addMouseListener (this, true);
    addAndMakeVisible (list);
    getProperties().set ("helpTopic", "browser");
    setWantsKeyboardFocus (true);
    setOpaque (true);
}

BrowserPanel::~BrowserPanel()
{
    *alive = false;
}

void BrowserPanel::open()
{
    endLaneMode();
    if (browser.list().empty())
        browser.refresh();
    loadVibes.setToggleState (browser.loadVibeWithPreset, juce::dontSendNotification);
    refillChoices();
    rebuild();
    setVisible (true);
    toFront (true);
    search.grabKeyboardFocus();
    startTimerHz (10);
}

void BrowserPanel::openForLane (const juce::String& lane, const juce::StringArray& roleKeys, std::function<void (const juce::File&)> pick)
{
    if (browser.list().empty())
        browser.refresh();
    laneName = lane;
    laneRoles = roleKeys;
    lanePick = std::move (pick);
    refillChoices();
    role.setSelectedId (kLaneRolesId, juce::dontSendNotification);
    loadVibes.setVisible (false);                         // a lane takes a sound, not a vibe
    loadButton.setButtonText ("Use for " + laneName);
    rebuild();
    setVisible (true);
    toFront (true);
    search.grabKeyboardFocus();
    startTimerHz (10);
}

void BrowserPanel::endLaneMode()
{
    const bool was = lanePick != nullptr;
    laneName.clear();
    laneRoles.clear();
    lanePick = nullptr;
    loadVibes.setVisible (true);
    loadButton.setButtonText ("Load");
    if (was)
    {
        refillChoices();
        role.setSelectedItemIndex (0, juce::dontSendNotification);
    }
}

void BrowserPanel::close()
{
    stopTimer();
    if (previewed.isNotEmpty())
        ctx.processor.stopPreview();
    previewed.clear();
    hoverRow = -1;
    setVisible (false);
    endLaneMode();
    if (onClose) onClose();
}

void BrowserPanel::refillChoices()
{
    std::set<juce::String> roles, genres;
    for (const auto& p : browser.list())
    {
        if (p.role.isNotEmpty()) roles.insert (roleName (p.role));
        if (p.genre.isNotEmpty()) genres.insert (p.genre);
    }
    const auto keepRole = role.getText(), keepGenre = genre.getText();
    role.clear (juce::dontSendNotification);
    role.addItem ("All sound types", 1);
    if (laneName.isNotEmpty())
        role.addItem ("For the " + laneName + " lane", kLaneRolesId);       // SEQ-3: the lane's kinds of sound
    for (const auto& r : roles) role.addItem (r, role.getNumItems() + 1);
    genre.clear (juce::dontSendNotification);
    genre.addItem ("All genres", 1);
    for (const auto& g : genres) genre.addItem (genreName (g), genre.getNumItems() + 1);
    role.setText (keepRole.isNotEmpty() ? keepRole : "All sound types", juce::dontSendNotification);
    genre.setText (keepGenre.isNotEmpty() ? keepGenre : "All genres", juce::dontSendNotification);
}

void BrowserPanel::rebuild()
{
    const auto& all = browser.list();
    seenGeneration = browser.generation();
    rows.clear();
    const auto tokens = juce::StringArray::fromTokens (search.getText().toLowerCase(), " ", "");
    std::map<juce::String, float> similar;
    for (const auto& [path, d] : similarRanking) similar[path] = d;

    for (int i = 0; i < (int) all.size(); ++i)
    {
        const auto& p = all[(size_t) i];
        const int src = source.getSelectedItemIndex();
        if (src == 1 && ! p.category.startsWith ("Factory")) continue;
        if (src == 2 && ! p.category.startsWith ("User")) continue;
        if (src == 3 && ! p.category.startsWith ("Imported")) continue;
        if (role.getSelectedId() == kLaneRolesId)
        {
            if (! laneRoles.contains (p.role)) continue;
        }
        else if (role.getSelectedItemIndex() > 0 && roleName (p.role) != role.getText()) continue;
        if (genre.getSelectedItemIndex() > 0 && genreName (p.genre) != genre.getText()) continue;
        if (favouritesOnly.getToggleState() && ! p.favourite) continue;
        if (hideRough.getToggleState() && p.tags.contains ("rough")) continue;
        if (similarTo.isNotEmpty() && similar.count (p.file.getFullPathName()) == 0) continue;
        const auto hay = (p.name + " " + roleName (p.role) + " " + genreName (p.genre) + " " + p.category + " " + p.tags.joinIntoString (" ")
                          + " " + p.prompt).toLowerCase();
        bool match = true;
        for (const auto& t : tokens) match = match && hay.contains (t);
        if (match) rows.push_back (i);
    }

    auto byName = [&] (int a, int b) { return all[(size_t) a].name.compareNatural (all[(size_t) b].name) < 0; };
    if (similarTo.isNotEmpty())
        std::stable_sort (rows.begin(), rows.end(), [&] (int a, int b)
                          { return similar[all[(size_t) a].file.getFullPathName()] < similar[all[(size_t) b].file.getFullPathName()]; });
    else if (sort.getSelectedItemIndex() == 1)
        std::stable_sort (rows.begin(), rows.end(), [&] (int a, int b)
                          { return all[(size_t) a].rating != all[(size_t) b].rating ? all[(size_t) a].rating > all[(size_t) b].rating : byName (a, b); });
    else if (sort.getSelectedItemIndex() == 2)
        std::stable_sort (rows.begin(), rows.end(), [&] (int a, int b)
                          { return all[(size_t) a].role != all[(size_t) b].role ? all[(size_t) a].role < all[(size_t) b].role : byName (a, b); });
    else
        std::stable_sort (rows.begin(), rows.end(), byName);

    showAll.setVisible (similarTo.isNotEmpty());
    list.updateContent();
    list.repaint();
    repaint();
}

const PresetInfo* BrowserPanel::infoAt (int row) const
{
    if (row < 0 || row >= (int) rows.size()) return nullptr;
    const auto& all = browser.list();
    const int i = rows[(size_t) row];
    return i >= 0 && i < (int) all.size() ? &all[(size_t) i] : nullptr;
}

juce::Rectangle<int> BrowserPanel::starsArea (int width, int height) const
{
    return { width - 150, 0, 100, height };
}

juce::Rectangle<int> BrowserPanel::heartArea (int width, int height) const
{
    return { width - 44, 0, 34, height };
}

void BrowserPanel::paintListBoxItem (int row, juce::Graphics& g, int width, int height, bool selected)
{
    const auto* p = infoAt (row);
    if (p == nullptr) return;
    auto r = juce::Rectangle<int> (0, 0, width, height).reduced (4, 2).toFloat();
    g.setColour (selected ? colours::panelRaised.brighter (0.1f) : (row == hoverRow ? colours::panelRaised : colours::panel));
    g.fillRoundedRectangle (r, 5.0f);
    if (selected)
    {
        g.setColour (colours::cyan);
        g.drawRoundedRectangle (r, 5.0f, 1.2f);
    }
    const bool current = p->file == ctx.processor.currentPresetFile;
    auto text = juce::Rectangle<int> (14, 2, width - 180, height - 4);
    g.setColour (current ? colours::cyan : colours::text);
    g.setFont (font (13.0f, true));
    g.drawText (p->name, text.removeFromTop (text.getHeight() / 2 + 2), juce::Justification::bottomLeft, true);
    juce::StringArray sub;
    if (p->role.isNotEmpty()) sub.add (roleName (p->role));
    if (p->genre.isNotEmpty()) sub.add (genreName (p->genre));
    sub.add (p->category.replace ("/", " > "));
    if (p->tags.contains ("rough")) sub.add ("rough");
    g.setColour (colours::textDim);
    g.setFont (font (10.5f));
    g.drawText (sub.joinIntoString (juce::String::fromUTF8 (" \xc2\xb7 ")), text, juce::Justification::topLeft, true);

    // Stars (click to rate) and the favourite heart.
    const auto stars = starsArea (width, height);
    g.setFont (font (15.0f));
    for (int s = 0; s < 5; ++s)
    {
        g.setColour (s < p->rating ? colours::amber : colours::textFaint.withAlpha (0.5f));
        g.drawText (star, stars.getX() + s * 20, 0, 20, height, juce::Justification::centred);
    }
    g.setColour (p->favourite ? colours::magenta : colours::textFaint.withAlpha (0.5f));
    g.setFont (font (17.0f));
    g.drawText (heart, heartArea (width, height), juce::Justification::centred);
}

void BrowserPanel::listBoxItemClicked (int row, const juce::MouseEvent& e)
{
    const auto* p = infoAt (row);
    if (p == nullptr) return;
    const int width = list.getVisibleRowWidth(), height = list.getRowHeight();
    const auto file = p->file;
    if (starsArea (width, height).contains (e.x, e.y))
    {
        const int stars = juce::jlimit (1, 5, (e.x - starsArea (width, height).getX()) / 20 + 1);
        browser.setRating (file, stars == p->rating ? 0 : stars);
        list.repaintRow (row);
        return;
    }
    if (heartArea (width, height).contains (e.x, e.y))
    {
        browser.setFavourite (file, ! p->favourite);
        list.repaintRow (row);
    }
}

void BrowserPanel::listBoxItemDoubleClicked (int row, const juce::MouseEvent& e)
{
    const int width = list.getVisibleRowWidth(), height = list.getRowHeight();
    if (! starsArea (width, height).contains (e.x, e.y) && ! heartArea (width, height).contains (e.x, e.y))
        loadRow (row);
}

void BrowserPanel::selectedRowsChanged (int)
{
    repaint();
}

void BrowserPanel::loadRow (int row)
{
    if (const auto* p = infoAt (row))
    {
        const auto file = p->file;
        const auto name = p->name;
        if (previewed.isNotEmpty()) ctx.processor.stopPreview();
        previewed.clear();
        if (lanePick != nullptr)
        {
            auto pick = lanePick;                         // a VIBE lane's sound (SEQ-3): it says what it did
            close();
            pick (file);
            return;
        }
        browser.load (file, browser.loadVibeWithPreset);
        ctx.toast ("Loaded " + name);
        list.repaint();
    }
}

void BrowserPanel::findSimilar (int row)
{
    const auto* p = infoAt (row);
    if (p == nullptr)
    {
        ctx.toast ("Select a preset first");
        return;
    }
    const auto targetPath = p->file.getFullPathName();
    const auto targetName = p->name;
    const auto targetRole = p->role;
    auto rank = [this, targetPath, targetName, targetRole]
    {
        const auto it = fingerprints.find (targetPath);
        if (it == fingerprints.end()) return;
        std::vector<std::pair<juce::String, float>> ranking;
        for (const auto& info : browser.list())
        {
            const auto fp = fingerprints.find (info.file.getFullPathName());
            if (fp == fingerprints.end()) continue;
            float d = presets::fingerprintDistance (it->second, fp->second);
            if (info.role == targetRole) d *= 0.8f;                    // same kind of sound first
            ranking.push_back ({ info.file.getFullPathName(), d });
        }
        std::sort (ranking.begin(), ranking.end(), [] (const auto& a, const auto& b) { return a.second < b.second; });
        if (ranking.size() > 40) ranking.resize (40);
        similarRanking = ranking;
        similarTo = targetName;
        rebuild();
        list.selectRow (0);
    };

    // Fingerprints need the full presets: read them once on a worker, then rank.
    std::vector<juce::File> missing;
    for (const auto& info : browser.list())
        if (fingerprints.count (info.file.getFullPathName()) == 0) missing.push_back (info.file);
    if (missing.empty())
    {
        rank();
        return;
    }
    if (fingerprinting) return;
    fingerprinting = true;
    repaint();
    AiService::pool().addJob ([missing, rank, safe = juce::Component::SafePointer<BrowserPanel> (this), token = alive]
    {
        std::vector<std::pair<juce::String, std::vector<float>>> computed;
        for (const auto& f : missing)
            if (auto d = presets::load (f))
                computed.push_back ({ f.getFullPathName(), presets::soundFingerprint (d->patch) });
        juce::MessageManager::callAsync ([computed, rank, safe, token]
        {
            if (! *token || safe == nullptr) return;
            for (const auto& [path, fp] : computed) safe->fingerprints[path] = fp;
            safe->fingerprinting = false;
            rank();
        });
    });
}

void BrowserPanel::startPreview (const PresetInfo& info)
{
    // The preview plays with the set's engine version and Quality (Session settings presets do not carry).
    const float engine = ctx.apvts.getRawParameterValue (spec (P::EngineVersion).id)->load();
    const float quality = ctx.apvts.getRawParameterValue (spec (P::Quality).id)->load();
    const auto path = info.file.getFullPathName();
    const auto key = path + "#" + juce::String (juce::roundToInt (engine)) + "q" + juce::String (juce::roundToInt (quality));   // cached per engine, quality
    previewed = path;
    if (auto it = previewCache.find (key); it != previewCache.end())
    {
        ctx.processor.previewAudio (*it->second);
        return;
    }
    const double sr = ctx.processor.getSampleRate() > 0.0 ? ctx.processor.getSampleRate() : 48000.0;
    const auto file = info.file;
    const int roleIndex = StyleCatalog::roleIndex (info.role);
    const auto phraseRole = roleIndex >= 0 ? (Role) roleIndex : Role::Lead;
    AiService::pool().addJob ([file, phraseRole, sr, path, key, engine, quality, safe = juce::Component::SafePointer<BrowserPanel> (this), token = alive]
    {
        auto d = presets::load (file);
        if (! d) return;
        d->patch[P::EngineVersion] = engine;
        d->patch[P::Quality] = quality;
        auto audio = std::make_shared<juce::AudioBuffer<float>> (offline::render (d->patch, offline::phraseFor (phraseRole, sr)));
        juce::MessageManager::callAsync ([audio, path, key, safe, token]
        {
            if (! *token || safe == nullptr) return;
            if (safe->previewCache.size() > 24) safe->previewCache.clear();
            safe->previewCache[key] = audio;
            if (safe->previewed == path && safe->isVisible())
                safe->ctx.processor.previewAudio (*audio);
        });
    });
}

void BrowserPanel::mouseMove (const juce::MouseEvent& e)
{
    if (! list.isParentOf (e.eventComponent) && e.eventComponent != &list)
        return;
    const auto pos = e.getEventRelativeTo (&list).getPosition();
    const int row = list.getRowContainingPosition (pos.x, pos.y);
    if (row != hoverRow)
    {
        const int old = hoverRow;
        hoverRow = row;
        hoverSince = juce::Time::getMillisecondCounterHiRes();
        if (old >= 0) list.repaintRow (old);
        if (row >= 0) list.repaintRow (row);
    }
}

void BrowserPanel::mouseExit (const juce::MouseEvent& e)
{
    if (e.eventComponent == &list || list.isParentOf (e.eventComponent))
        if (! list.getScreenBounds().contains (e.getScreenPosition()))
        {
            hoverRow = -1;
            if (previewed.isNotEmpty()) ctx.processor.stopPreview();
            previewed.clear();
            list.repaint();
        }
}

void BrowserPanel::timerCallback()
{
    if (browser.generation() != seenGeneration)       // saved / deleted / rescanned elsewhere
    {
        refillChoices();
        rebuild();
    }
    if (! hoverPreview.getToggleState() || hoverRow < 0)
        return;
    if (juce::Time::getMillisecondCounterHiRes() - hoverSince < 450.0)
        return;
    if (const auto* p = infoAt (hoverRow); p != nullptr && p->file.getFullPathName() != previewed)
        startPreview (*p);
}

bool BrowserPanel::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::escapeKey) { close(); return true; }
    if (key == juce::KeyPress::returnKey) { loadRow (list.getSelectedRow()); return true; }
    return false;
}

void BrowserPanel::resized()
{
    auto r = getLocalBounds().reduced (12);
    auto top = r.removeFromTop (30);
    closeButton.setBounds (top.removeFromRight (80));
    r.removeFromTop (8);
    auto left = r.removeFromLeft (230);
    r.removeFromLeft (10);
    list.setBounds (r);

    search.setBounds (left.removeFromTop (30));
    left.removeFromTop (10);
    for (auto* cb : { &source, &role, &genre, &sort })
    {
        cb->setBounds (left.removeFromTop (26));
        left.removeFromTop (6);
    }
    left.removeFromTop (4);
    for (auto* t : { &favouritesOnly, &hideRough, &hoverPreview, &loadVibes })
        t->setBounds (left.removeFromTop (24));
    left.removeFromTop (12);
    loadButton.setBounds (left.removeFromTop (30));
    left.removeFromTop (6);
    similarButton.setBounds (left.removeFromTop (30));
    left.removeFromTop (6);
    showAll.setBounds (left.removeFromTop (30));
    moreButton.setBounds (left.removeFromBottom (28));
}

void BrowserPanel::paint (juce::Graphics& g)
{
    g.fillAll (colours::background);
    auto r = getLocalBounds().reduced (12);
    auto top = r.removeFromTop (30);
    g.setColour (colours::text);
    g.setFont (font (15.0f, true));
    const auto heading = laneName.isNotEmpty() ? "SOUND FOR " + laneName.toUpperCase() : juce::String ("PRESETS");
    g.drawText (heading, top.removeFromLeft (laneName.isNotEmpty() ? sizes::browserLaneHeadingW : sizes::browserHeadingW),
                juce::Justification::centredLeft);
    g.setColour (colours::textDim);
    g.setFont (font (12.0f));
    juce::String info = juce::String ((int) rows.size()) + " of " + juce::String ((int) browser.list().size());
    if (similarTo.isNotEmpty()) info << "   -   sounding like \"" << similarTo << "\"";
    if (fingerprinting) info << "   -   listening to the library...";
    if (laneName.isNotEmpty())
        info << "   -   double-click to give the " << laneName << " lane that sound (the SOUND page stays as it is)";
    else
        info << "   -   double-click to load, stars to rate, " << heart << " to keep";
    g.drawText (info, top.withTrimmedRight (90), juce::Justification::centredLeft, true);
}

} // namespace vf::ui
