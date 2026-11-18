#pragma once

#include "Pages.h"

namespace vf::ui
{

// What the sample panel shows for a set's sample that couldn't be read and is kept (FIX-05 / FIX-06): the name and file
// path the set gave, and the words from the help table (topic "sample_unreadable", where I18N-01 translates them).
struct MissingSample { juce::String headline, name, file, detail, clearTip; };

// The kept sample as a panel last read it: re-read only when the processor's count moves, so painting takes no lock.
class MissingSampleWatch
{
public:
    bool update (const VibeForgeProcessor&);     // true when what is shown changed
    const std::optional<MissingSample>& get() const noexcept { return shown; }

private:
    std::optional<uint32_t> seen;
    std::optional<MissingSample> shown;
};

// Waveform of the loaded sample with the sampler start / grain window drawn on top. Accepts
// dropped audio files (Finder or Ableton's browser); drag inside it to move the start or the
// grain position, depending on the sample mode.
class SampleView final : public juce::Component,
                         public juce::FileDragAndDropTarget,
                         public juce::SettableTooltipClient,
                         private juce::Timer
{
public:
    explicit SampleView (UiContext& ctx);

    void paint (juce::Graphics&) override;
    void resized() override { peaksFor = nullptr; }
    void mouseDown (const juce::MouseEvent&) override;
    void mouseDrag (const juce::MouseEvent&) override;
    void mouseUp (const juce::MouseEvent&) override;

    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void fileDragEnter (const juce::StringArray&, int, int) override { dragHover = true; repaint(); }
    void fileDragExit (const juce::StringArray&) override             { dragHover = false; repaint(); }
    void filesDropped (const juce::StringArray& files, int, int) override;

    std::function<void()> onBrowse;
    // The set's unreadable sample this view shows instead of "drop a sample" (FIX-06); nullopt when it shows none.
    std::optional<MissingSample> shownMissing() const;

private:
    void timerCallback() override;
    void rebuildPeaks();
    juce::Rectangle<float> waveArea() const { return getLocalBounds().toFloat().reduced (10.0f, 12.0f); }
    void setFromMouse (float x);
    std::array<float, 6> currentParams() const;

    UiContext& ctx;
    const SampleData* peaksFor = nullptr;
    std::vector<std::pair<float, float>> peaks;     // min / max per column (mono)
    std::array<float, 6> lastParams { -1, -1, -1, -1, -1, -1 };
    bool dragHover = false, dragging = false;
    int lastState = -1;
    MissingSampleWatch missing;
};

// Analysis read-out plus Load / Clear / Match, with live match progress.
class SampleInfo final : public Panel, private juce::ChangeListener, private juce::Timer
{
public:
    explicit SampleInfo (UiContext& ctx);
    ~SampleInfo() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    std::function<void()> onBrowse;
    // The set's unreadable sample this panel names, with Clear enabled to drop it (FIX-06); nullopt when it shows none.
    std::optional<MissingSample> shownMissing() const;

private:
    void changeListenerCallback (juce::ChangeBroadcaster*) override { refresh(); }
    void timerCallback() override;
    void refresh();

    juce::TextButton load { "Load..." }, clear { "Clear" }, match { "Match sound" }, cancel { "Stop" },
                     extract { "Extract groove and chords" }, extractNotes { "Extract notes" };
    std::unique_ptr<juce::Component> dragNotes;            // B2: the notes as a MIDI clip to drag into Live
    int notesShown = 0;
    juce::Rectangle<int> textArea, progressArea;
    uint32_t matchSeed = 1;
    MissingSampleWatch missing;
};

class SamplePage final : public Page
{
public:
    explicit SamplePage (UiContext& ctx);

private:
    void browse();
    std::unique_ptr<juce::FileChooser> chooser;
};

} // namespace vf::ui
