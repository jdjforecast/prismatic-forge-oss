#pragma once

#include "PluginProcessor.h"
#include "ui/Header.h"
#include "ui/Keyboard.h"
#include "ui/AiSettings.h"
#include "ui/Pages.h"
#include "ui/PresetBrowser.h"
#include "ui/BrowserPanel.h"
#include "ui/PromptBar.h"
#include "ui/SamplePage.h"
#include "ui/VibePage.h"
#include "ui/MotionPage.h"
#include "ui/HelpView.h"
#include "ui/VibeLookAndFeel.h"
#include <juce_gui_extra/juce_gui_extra.h>

class VibeForgeEditor final : public juce::AudioProcessorEditor,
                              public juce::FileDragAndDropTarget,
                              private juce::Timer,
                              private juce::ChangeListener
{
public:
    explicit VibeForgeEditor (VibeForgeProcessor&);
    ~VibeForgeEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    // Base layout size; the window is this times the UI scale (SPEC 7.6).
    static constexpr int kBaseWidth = 1180, kBaseHeight = 802;
    static constexpr float kScaleSteps[] { 0.75f, 1.0f, 1.25f, 1.5f, 2.0f };
    static float snapScale (float s);
    void setUiScale (float s);
    float getUiScale() const noexcept { return uiScale; }

    void showToast (const juce::String& message);
    void hideToast() { toast.hide(); }            // the snapshot tool (no timer runs there to hide it)
    // A toast with a button ("Undo", SEQ-1): stays 6 s; clicking the button runs `action` and closes it.
    void showToast (const juce::String& message, const juce::String& buttonLabel, std::function<void()> action);
    void selectTab (int index);
    void showBrowser (bool show) { if (show) browserPanel.open(); else browserPanel.close(); }

    // Audio files dropped anywhere on the window load into the Sample page.
    bool isInterestedInFileDrag (const juce::StringArray& files) override;
    void filesDropped (const juce::StringArray& files, int x, int y) override;

private:
    void timerCallback() override;
    void updateKeyboardZone();                     // the keyboard size's chord zone (PF-044)
    void changeListenerCallback (juce::ChangeBroadcaster*) override { updateFromAi(); }
    void updateFromAi();
    void updateHeader();
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;

    // Everything is laid out at the base size inside `content`, which is scaled as a whole: vector
    // drawing stays sharp, cached layers render at the physical pixel scale.
    struct Content final : juce::Component
    {
        explicit Content (VibeForgeEditor& e) : editor (e) {}
        void paint (juce::Graphics& g) override { editor.paintContent (g); }
        void resized() override { editor.layoutContent(); }
        VibeForgeEditor& editor;
    };
    // The toast: a message over the page; clicks go through to the page except on its button.
    struct Toast final : juce::Component
    {
        Toast();
        void show (const juce::String& message, const juce::String& buttonLabel, std::function<void()> action);
        void hide();
        void paint (juce::Graphics&) override;
        void resized() override;
        juce::String text;
        juce::TextButton button;
        std::function<void()> onButton;
        double untilMs = 0.0;
    };
    // Corner / host resizing keeps the aspect ratio and snaps to the scale steps.
    struct ScaleConstrainer final : juce::ComponentBoundsConstrainer
    {
        void checkBounds (juce::Rectangle<int>& bounds, const juce::Rectangle<int>&, const juce::Rectangle<int>&,
                          bool, bool, bool, bool) override;
    };
    void paintContent (juce::Graphics&);
    void layoutContent();

    VibeForgeProcessor& owner;             // (the base class already has a `processor`)
    juce::SharedResourcePointer<vf::ui::VibeLookAndFeel> lnf;   // one per process, shared by every editor
    vf::ui::UiContext ctx;
    juce::TooltipWindow tooltips { this, 600 };

    vf::ui::Header header;
    vf::ui::PromptBar prompt;
    std::vector<std::unique_ptr<juce::TextButton>> tabs;
    std::vector<std::unique_ptr<juce::Component>> pages;
    vf::ui::MacroStrip macros;
    vf::ui::HighlightKeyboard keyboard;
    vf::ui::PresetBrowser browser;
    vf::ui::BrowserPanel browserPanel { ctx, browser };
    vf::ui::HelpBar helpBar;
    // Static chassis (background, top card, tab well): rendered once per size (SPEC 7.6).
    vf::ui::chassis::CachedLayer chassisLayer;
    juce::Rectangle<int> topCard, tabWell;
    Content content { *this };
    ScaleConstrainer constrainer;
    float uiScale = 1.0f;
    juce::TextButton guideButton { "? Guide" };
    juce::String lastAiName;

    int currentTab = 0;
    Toast toast;
    int laneReportSeen = 0;                        // the processor's lane-change reports already toasted (SEQ-1)
    // SEQ-3: "EDITING BASS SOUND" with Done / Cancel in the tab row while a lane's sound is open in SOUND.
    vf::ui::LaneEditBanner editBanner { ctx };
    int editShown = -1;                            // the lane the banner and the layout show (-1: none)
    void updateEditBanner();

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VibeForgeEditor)
};
