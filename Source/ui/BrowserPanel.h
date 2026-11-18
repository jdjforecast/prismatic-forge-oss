#pragma once

#include "PresetBrowser.h"
#include "Widgets.h"
#include <map>

namespace vf::ui
{

// The preset browser as a panel over the pages (the keyboard stays usable below it): search, filters
// (source, sound type, genre, favourites, rough imports), star ratings, favourites, hover previews
// rendered from the preset itself, and "more like this" by sound fingerprint.
class BrowserPanel final : public juce::Component,
                           private juce::ListBoxModel,
                           private juce::Timer
{
public:
    BrowserPanel (UiContext& ctx, PresetBrowser& browser);
    ~BrowserPanel() override;

    void open();
    void close();
    std::function<void()> onClose;
    // SEQ-3: choosing a sound for a VIBE lane. The sound-type filter starts on the lane's kinds of sound (it can be
    // changed), a double-click or Load gives the preset to `pick` instead of the SOUND page, and the panel closes. Closing
    // or opening normally ends the lane mode.
    void openForLane (const juce::String& laneName, const juce::StringArray& roleKeys, std::function<void (const juce::File&)> pick);

    void paint (juce::Graphics&) override;
    void resized() override;
    bool keyPressed (const juce::KeyPress&) override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;

private:
    // ListBoxModel
    int getNumRows() override { return (int) rows.size(); }
    void paintListBoxItem (int row, juce::Graphics&, int width, int height, bool selected) override;
    void listBoxItemClicked (int row, const juce::MouseEvent&) override;
    void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override;
    void selectedRowsChanged (int lastRowSelected) override;

    void timerCallback() override;
    void rebuild();                         // applies search, filters and sorting
    void refillChoices();                   // sound types / genres present in the library
    const PresetInfo* infoAt (int row) const;
    void loadRow (int row);
    void findSimilar (int row);
    void startPreview (const PresetInfo& info);
    juce::Rectangle<int> starsArea (int width, int height) const;
    juce::Rectangle<int> heartArea (int width, int height) const;

    UiContext& ctx;
    PresetBrowser& browser;
    juce::TextEditor search;
    juce::ComboBox source, role, genre, sort;
    juce::ToggleButton favouritesOnly { "Favourites only" }, hideRough { "Hide rough imports" }, hoverPreview { "Preview on hover" },
                       loadVibes { "Also load saved vibes" };
    juce::TextButton loadButton { "Load" }, similarButton { "More like this" }, showAll { "Show all" },
                     moreButton { "More..." }, closeButton { "Close" };
    juce::ListBox list { "presets", this };
    std::vector<int> rows;                  // indices into browser.list()
    int seenGeneration = -1;                // browser.generation() the rows were built from
    juce::String similarTo;                 // non-empty while showing "more like this"
    std::vector<std::pair<juce::String, float>> similarRanking;   // file path -> distance

    // Hover preview
    int hoverRow = -1;
    double hoverSince = 0.0;
    juce::String previewed;                 // file path whose preview is playing (or rendering)
    std::map<juce::String, std::shared_ptr<juce::AudioBuffer<float>>> previewCache;

    // Fingerprints for "more like this" (loaded on a worker, cached for the session)
    std::map<juce::String, std::vector<float>> fingerprints;
    bool fingerprinting = false;

    // Lane mode (SEQ-3): the lane's name, its sound types and where a pick goes (empty: the normal browser).
    static constexpr int kLaneRolesId = 1000;
    juce::String laneName;
    juce::StringArray laneRoles;
    std::function<void (const juce::File&)> lanePick;
    void endLaneMode();

    std::shared_ptr<bool> alive = std::make_shared<bool> (true);
};

} // namespace vf::ui
