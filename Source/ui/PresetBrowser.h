#pragma once

#include "UiContext.h"
#include "../presets/PresetManager.h"

namespace vf::ui
{

// Preset list + menus used by the header (and later the Vibe page strip).
class PresetBrowser
{
public:
    explicit PresetBrowser (UiContext& c) : ctx (c) {}
    // Dialogs and menus may outlive the editor: they check this token and close with it.
    ~PresetBrowser();

    void refresh();
    const std::vector<PresetInfo>& list() const noexcept { return presetsList; }
    int generation() const noexcept { return listGeneration; }  // bumps whenever the list is rescanned

    // Writes the preset file and updates the cached entry (no rescan).
    void setFavourite (const juce::File& file, bool favourite);
    void setRating (const juce::File& file, int stars);

    // Hierarchical menu: Favourites, then each category folder; plus search / reveal / refresh.
    void showMenu (juce::Component* target);
    void step (int delta);                                  // prev / next within the whole list
    void load (const juce::File& file, bool loadVibe);
    void showSaveDialog (bool withVibe);
    void search (const juce::String& query);                // loads the best match

    std::function<void()> onPresetChanged;                  // name / list changed (UI refresh)
    bool loadVibeWithPreset = false;

private:
    void track (juce::AlertWindow* w);

    UiContext& ctx;
    std::vector<PresetInfo> presetsList;
    int listGeneration = 0;
    std::shared_ptr<bool> alive = std::make_shared<bool> (true);
    std::vector<juce::Component::SafePointer<juce::AlertWindow>> dialogs;
};

} // namespace vf::ui
