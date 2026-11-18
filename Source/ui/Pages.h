#pragma once

#include "Widgets.h"

namespace vf::ui
{

// Base for tab pages: holds panels and lays them out in rows with relative widths.
class Page : public juce::Component
{
public:
    explicit Page (UiContext& c) : ctx (c) {}

    struct Row { float heightWeight; std::vector<std::pair<juce::Component*, float>> items; };

    void resized() override;
    // Soft shadows under every card on the page, cached until the cards move.
    void paint (juce::Graphics&) override;

protected:
    template <typename... Args>
    Panel* panel (Args&&... args)
    {
        auto p = std::make_unique<Panel> (ctx, std::forward<Args> (args)...);
        auto* raw = p.get();
        addAndMakeVisible (*p);
        panels.push_back (std::move (p));
        return raw;
    }

    // Lays the rows out inside `area` (resized() uses the whole page).
    void layoutRows (juce::Rectangle<int> area);

    void addRow (float heightWeight, std::vector<std::pair<juce::Component*, float>> items)
    {
        rows.push_back ({ heightWeight, std::move (items) });
    }

    UiContext& ctx;
    std::vector<std::unique_ptr<juce::Component>> panels;
    std::vector<Row> rows;

private:
    chassis::CachedLayer shadows;
};

class SoundPage final : public Page { public: explicit SoundPage (UiContext&); };
class ModPage final : public Page   { public: explicit ModPage (UiContext&); };
class FxPage final : public Page
{
public:
    explicit FxPage (UiContext&);
    void resized() override;

private:
    std::unique_ptr<juce::Component> chainHeader;   // DRIVE -> ... -> OUTPUT + measured DSP load
};

// Builds presets from a folder of sounds (a synth library's preset previews, or samples).
class ImportSection final : public juce::Component, private juce::ChangeListener, private juce::Timer
{
public:
    explicit ImportSection (UiContext& ctx);
    ~ImportSection() override;
    void paint (juce::Graphics&) override;
    void resized() override;

    static juce::String introText();              // the paragraph shown while no import runs

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override { repaint(); }
    void chooseFolder (bool previews);            // previews: into Imported/<presets::kPreviewsFolder>

    UiContext& ctx;
    juce::TextButton importButton { "Import folder..." }, previewsButton { "Import previews..." }, stop { "Stop" };
    std::unique_ptr<juce::FileChooser> chooser;
};

// Settings > Playing & host: what Stop does, Quality, the engine revision, UI scale (and later MPE).
class HostSettings final : public juce::Component, private juce::Timer
{
public:
    explicit HostSettings (UiContext& ctx);
    void paint (juce::Graphics&) override;
    void resized() override;

    // Adds a row (a control and its one-line explanation).
    void addRow (juce::Component& c, const juce::String& note);

private:
    void timerCallback() override;          // keeps the UI scale box in sync with corner resizing
    static constexpr int kRowHeight = sizes::settingsRowH, kRowGap = sizes::settingsRowGap;

    UiContext& ctx;
    ChoiceBox onStop;
    ChoiceBox quality;                      // SQ-11
    Toggle offlineHq;
    juce::ComboBox engineBox;               // Engine Version (an int parameter: one item per engine revision)
    juce::Label engineLabel { {}, "Engine" };
    juce::Component engineRow;
    juce::ComboBox scaleBox;                // not a parameter: the window scale lives in the set's state
    juce::Label scaleLabel { {}, "UI scale" };
    juce::Component scaleRow;
    std::vector<std::pair<juce::Component*, juce::String>> rows;
};

class SettingsPage final : public Page, private juce::Timer
{
public:
    explicit SettingsPage (UiContext&);
    void paint (juce::Graphics&) override;
    void resized() override;

    // The AI section is supplied by the AI milestone (M3).
    void setAiSection (std::unique_ptr<juce::Component> section);

private:
    void timerCallback() override;
    void refreshMappings();

    juce::TextButton akai { "Load Akai MPK knob map" }, clearAll { "Clear all mappings" };
    ChoiceBox keyboardSize;                        // PF-044: Auto or a keyboard size
    Toggle fitChords;                              // ... and whether chords fit it (older sets load with it off)
    juce::Label keyboardInfo;                      // what Auto found: the device, the notes played, where chords sit
    Toggle mpeOn;                                  // PF-045: MPE on channels 2-16
    ChoiceBox mpeBend;                             // its per-note bend range
    HostSettings host;                             // On stop (SPEC 7.4) and the other host / playing options
    ImportSection importSection;
    juce::String mappingText;
    std::unique_ptr<juce::Component> aiSection;
    size_t lastMappingCount = 9999;
};

class PlaceholderPage final : public juce::Component
{
public:
    PlaceholderPage (juce::String t, juce::String b) : title (std::move (t)), body (std::move (b)) {}
    void paint (juce::Graphics&) override;

private:
    juce::String title, body;
};

} // namespace vf::ui
