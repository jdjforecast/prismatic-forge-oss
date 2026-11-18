#include "PresetBrowser.h"
#include "../ai/StyleCatalog.h"

namespace vf::ui
{

PresetBrowser::~PresetBrowser()
{
    *alive = false;
    for (auto& d : dialogs)
        if (auto* w = d.getComponent())
            w->exitModalState (0);          // deleteWhenDismissed: the window deletes itself
}

void PresetBrowser::track (juce::AlertWindow* w)
{
    dialogs.erase (std::remove_if (dialogs.begin(), dialogs.end(), [] (auto& d) { return d == nullptr; }), dialogs.end());
    dialogs.push_back (w);
}

void PresetBrowser::refresh()
{
    presetsList = presets::scan();
    ++listGeneration;
    if (onPresetChanged) onPresetChanged();
}

void PresetBrowser::setFavourite (const juce::File& file, bool favourite)
{
    if (! presets::setFavourite (file, favourite))
    {
        ctx.toast ("Couldn't update that preset");
        return;
    }
    for (auto& p : presetsList)
        if (p.file == file) p.favourite = favourite;
}

void PresetBrowser::setRating (const juce::File& file, int stars)
{
    if (! presets::setRating (file, stars))
    {
        ctx.toast ("Couldn't update that preset");
        return;
    }
    for (auto& p : presetsList)
        if (p.file == file) p.rating = juce::jlimit (0, 5, stars);
}

void PresetBrowser::showMenu (juce::Component* target)
{
    if (presetsList.empty())
        refresh();

    juce::PopupMenu root;
    std::vector<juce::File> files;
    auto addItem = [&] (juce::PopupMenu& menu, const PresetInfo& info)
    {
        files.push_back (info.file);
        const bool current = info.file == ctx.processor.currentPresetFile;
        menu.addItem ((int) files.size(), (info.favourite ? juce::String::fromUTF8 ("\xe2\x98\x85 ") : juce::String()) + info.name, true, current);
    };

    juce::PopupMenu favourites;
    for (const auto& p : presetsList)
        if (p.favourite) addItem (favourites, p);
    if (favourites.getNumItems() > 0)
        root.addSubMenu (juce::String::fromUTF8 ("\xe2\x98\x85 Favourites"), favourites);

    // Group by category ("Factory/Techno", "User", "Imported/Synth previews/Bass", ...: presets::categoryFor)
    std::map<juce::String, juce::PopupMenu> byCategory;
    for (const auto& p : presetsList)
        addItem (byCategory[p.category.isEmpty() ? juce::String ("Other") : p.category], p);
    for (auto& [category, menu] : byCategory)
        root.addSubMenu (category.replace ("/", "  >  "), menu);

    if (presetsList.empty())
        root.addItem (-10, "No presets yet (factory presets are being created...)", false);

    root.addSeparator();
    constexpr int kSearch = 100000, kFavourite = 100001, kDelete = 100002, kReveal = 100003, kRefresh = 100004, kVibeToggle = 100005;
    root.addItem (kSearch, "Search presets...");
    root.addItem (kVibeToggle, "Also load saved vibes (key, chords, sequencer)", true, loadVibeWithPreset);
    if (ctx.processor.currentPresetFile.existsAsFile())
    {
        root.addItem (kFavourite, "Toggle favourite for \"" + ctx.processor.currentPresetName + "\"");
        if (ctx.processor.currentPresetFile.isAChildOf (presets::userDir()))
            root.addItem (kDelete, "Move \"" + ctx.processor.currentPresetName + "\" to Trash");
    }
    root.addItem (kReveal, "Show presets folder");
    root.addItem (kRefresh, "Refresh list");

    root.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (target), [this, files, token = alive] (int r)
    {
        if (! *token || r == 0)
            return;
        if (r > 0 && r <= (int) files.size())
            load (files[(size_t) r - 1], loadVibeWithPreset);
        else if (r == kSearch)
        {
            auto* w = new juce::AlertWindow ("Search presets", "Describe what you're looking for (e.g. \"warm lofi keys\")", juce::MessageBoxIconType::NoIcon);
            w->addTextEditor ("q", {}, {});
            w->addButton ("Search", 1, juce::KeyPress (juce::KeyPress::returnKey));
            w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
            track (w);
            w->enterModalState (true, juce::ModalCallbackFunction::create ([this, w, token] (int result)
            {
                if (*token && result == 1) search (w->getTextEditorContents ("q"));
            }), true);
        }
        else if (r == kFavourite)
        {
            const auto file = ctx.processor.currentPresetFile;
            if (auto d = presets::load (file))
                presets::setFavourite (file, ! d->info.favourite);
            refresh();
        }
        else if (r == kDelete)
        {
            presets::moveToTrash (ctx.processor.currentPresetFile);
            ctx.toast ("Moved to Trash");
            refresh();
        }
        else if (r == kReveal)
        {
            presets::rootDir().createDirectory();
            presets::rootDir().revealToUser();
        }
        else if (r == kRefresh)
            refresh();
        else if (r == kVibeToggle)
        {
            loadVibeWithPreset = ! loadVibeWithPreset;
            ctx.toast (loadVibeWithPreset ? "Presets saved with a vibe now also set key, chords and the sequencer"
                                          : "Presets now only change the sound");
        }
    });
}

void PresetBrowser::step (int delta)
{
    if (presetsList.empty())
        refresh();
    if (presetsList.empty())
        return;
    int current = -1;
    for (size_t i = 0; i < presetsList.size(); ++i)
        if (presetsList[i].file == ctx.processor.currentPresetFile) current = (int) i;
    const int n = (int) presetsList.size();
    const int next = current < 0 ? (delta > 0 ? 0 : n - 1) : ((current + delta) % n + n) % n;
    load (presetsList[(size_t) next].file, loadVibeWithPreset);
}

void PresetBrowser::load (const juce::File& file, bool loadVibe)
{
    auto data = presets::load (file);
    if (! data.has_value())
    {
        ctx.toast ("Couldn't read that preset");
        return;
    }

    Patch patch = data->patch;
    if (loadVibe && data->vibe.has_value())
    {
        // Vibe settings are Session parameters (not part of patch apply); the lanes merge with your locked ones and the
        // whole load is one undo step (SEQ-1).
        Patch vibe = ctx.processor.getPatchFromParameters();
        presets::applyVibe (*data->vibe, vibe);
        std::optional<vibe::Sequencer> lanes;
        if (data->vibe->pattern != nullptr)
            lanes = vibe::sequencerFromXml (*data->vibe->pattern);
        std::optional<vibe::LaneSounds> sounds;                 // the lanes' sounds (SEQ-2), when the vibe has them
        if (data->vibe->laneSounds != nullptr)
            sounds = vibe::laneSoundsFromXml (*data->vibe->laneSounds);
        ctx.processor.loadVibe (vibe, lanes.has_value() ? &*lanes : nullptr, data->vibe->description,
                                sounds.has_value() ? &*sounds : nullptr);
    }

    ctx.processor.applyPatch (patch, false);
    ctx.processor.currentPresetFile = file;
    ctx.processor.currentPresetName = data->info.name;

    const int roleIndex = StyleCatalog::roleIndex (data->info.role);
    const int genreIndex = StyleCatalog::genreIndex (data->info.genre);
    // Reroll then varies the preset's own description (imports store an analysis, not a prompt).
    const bool describable = ! data->info.source.startsWith ("Analysed");
    ctx.processor.getAi().noteSoundLoaded (data->info.name, data->info.name + (data->info.prompt.isNotEmpty() ? " (" + data->info.prompt + ")" : ""),
                                           roleIndex >= 0 ? (Role) roleIndex : Role::Lead,
                                           describable ? data->info.prompt : juce::String(),
                                           genreIndex >= 0 ? (Genre) genreIndex : Genre::Generic);
    if (onPresetChanged) onPresetChanged();
}

void PresetBrowser::showSaveDialog (bool withVibe)
{
    auto& ai = ctx.processor.getAi();
    const auto suggested = ai.currentSoundName().isNotEmpty() ? ai.currentSoundName() : ctx.processor.currentPresetName;

    auto* w = new juce::AlertWindow (withVibe ? "Save sound + vibe" : "Save preset",
                                     withVibe ? "Saves the sound together with key, scale, chords and pattern." : "Saves the current sound to your User presets.",
                                     juce::MessageBoxIconType::NoIcon);
    w->addTextEditor ("name", suggested, "Name");
    w->addTextEditor ("tags", {}, "Tags (comma separated, optional)");
    w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    track (w);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([this, w, withVibe, token = alive] (int result)
    {
        if (! *token || result != 1)
            return;
        PresetData d;
        d.info.name = w->getTextEditorContents ("name").trim();
        if (d.info.name.isEmpty()) d.info.name = "My Sound";
        d.info.tags.addTokens (w->getTextEditorContents ("tags"), ",", "");
        d.info.tags.trim();
        d.info.tags.removeEmptyStrings();
        d.info.author = "User";
        d.info.source = "user";
        d.info.prompt = ctx.processor.getAi().lastPrompt();
        const auto& variants = ctx.processor.getAi().variants();
        const int sel = ctx.processor.getAi().selected();
        if (sel >= 0 && sel < (int) variants.size())
        {
            d.info.role = roleInfo()[(size_t) variants[(size_t) sel].role].key;
            d.info.genre = genreInfo()[(size_t) variants[(size_t) sel].genre].key;
        }
        d.patch = ctx.processor.getPatchFromParameters();
        if (withVibe)
        {
            d.vibe = presets::captureVibe (d.patch, ctx.processor.vibeText.isNotEmpty() ? ctx.processor.vibeText
                                                                                        : ctx.processor.getAi().lastPrompt());
            d.vibe->pattern = vibe::toXml (ctx.processor.getSequencer());
            d.vibe->laneSounds = vibe::toXml (ctx.processor.getLaneSounds());
        }

        const auto file = presets::saveUser (d);
        if (file == juce::File())
        {
            ctx.toast ("Couldn't save the preset");
            return;
        }
        ctx.processor.currentPresetFile = file;
        ctx.processor.currentPresetName = d.info.name;
        ctx.toast ("Saved \"" + d.info.name + "\"");
        refresh();
    }), true);
}

void PresetBrowser::search (const juce::String& query)
{
    if (presetsList.empty())
        refresh();
    juce::StringArray words;
    words.addTokens (query.toLowerCase(), " ,", "");
    words.removeEmptyStrings();
    int best = -1, bestScore = 0;
    for (size_t i = 0; i < presetsList.size(); ++i)
    {
        const auto& p = presetsList[i];
        const auto hay = (p.name + " " + p.tags.joinIntoString (" ") + " " + p.prompt + " " + p.genre + " " + p.role + " " + p.category).toLowerCase();
        int score = 0;
        for (const auto& w : words)
            if (hay.contains (w)) score += (int) w.length();
        if (score > bestScore) { bestScore = score; best = (int) i; }
    }
    if (best >= 0)
        load (presetsList[(size_t) best].file, loadVibeWithPreset);
    else
        ctx.toast ("No preset matches \"" + query + "\" - try Generate instead");
}

} // namespace vf::ui
