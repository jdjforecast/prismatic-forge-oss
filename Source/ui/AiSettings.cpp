#include "AiSettings.h"
#include "Chassis.h"
#include "HelpView.h"
#include "../packs/Packs.h"
#include "../presets/PresetManager.h"

namespace vf::ui
{

namespace
{
    juce::String skippedText (const packs::Snapshot& s)
    {
        const auto n = (int) s.skipped.size();
        if (n == 0)
            return {};
        const auto& first = s.skipped.front();
        return juce::String (n) + (n == 1 ? " file skipped: " : " files skipped, first: ") + first.pack
               + (first.file.isNotEmpty() ? "/" + first.file : juce::String()) + " - " + first.reason;
    }
}

AiSettings::AiSettings (UiContext& c) : ctx (c)
{
    rebuildFactory.onClick = [this]
    {
        presets::factoryDir().getChildFile (".factory-version").deleteFile();
        setStatus ("Rebuilding factory presets...", colours::textDim);
        ctx.processor.getAi().ensureFactoryPresets ([safe = juce::Component::SafePointer<AiSettings> (this)] (int n)
        {
            if (safe == nullptr) return;
            safe->setStatus ("Factory presets ready (" + juce::String (n) + " written).", colours::green);
            if (safe->onFactoryPresetsRebuilt) safe->onFactoryPresetsRebuilt();
        });
    };
    scanPacks.setTooltip ("Reads ~/Music/VibeForge/Packs and Expansions again and checks every file against its pack's "
                          "manifest (SHA-256). New styles, drum kits and grooves appear in their menus.");
    scanPacks.onClick = [this]
    {
        // The button reads "Scanning..." meanwhile; the packs line and the skipped list show the result.
        packs::rescanAsync();      // every instance's timer picks up what the scan installed
        timerCallback();
    };
    openFolder.setTooltip ("Opens ~/Music/VibeForge in Finder. Copy a pack folder into Packs (Sounds, AI) or Expansions "
                           "(styles, drum kits, grooves), then press Scan packs. styles.user.json there adds your own moods, "
                           "artists and classic sounds (same format as the built-in catalog).");
    openFolder.onClick = []
    {
        const auto folders = packs::defaultFolders();
        folders.packs.createDirectory();
        folders.expansions.createDirectory();
        folders.packs.getParentDirectory().startAsProcess();
    };
    skippedButton.onClick = [this] { showSkipped(); };
    for (auto* b : { &rebuildFactory, &scanPacks, &openFolder })
        addAndMakeVisible (*b);
    addChildComponent (skippedButton);
    timerCallback();
    startTimerHz (2);
}

void AiSettings::timerCallback()
{
    packs::ensureChecked();
    const auto& snap = packs::current();
    const bool busy = packs::scanning();
    const auto missing = ctx.processor.missingPackContent();
    if (snap.generation == shownGeneration && busy == shownScanning && missing == shownMissing)
        return;
    shownGeneration = snap.generation;
    shownScanning = busy;
    shownMissing = missing;
    scanPacks.setEnabled (! busy);
    scanPacks.setButtonText (busy ? "Scanning..." : "Scan packs");
    skippedButton.setVisible (! snap.skipped.empty());
    repaint();
}

void AiSettings::showSkipped()
{
    const auto& snap = packs::current();
    help::Entry e;
    e.title = juce::String ((int) snap.skipped.size()) + (snap.skipped.size() == 1 ? " file skipped" : " files skipped");
    juce::StringArray lines;
    for (const auto& s : snap.skipped)
        lines.add (s.pack + (s.file.isNotEmpty() ? "/" + s.file : juce::String()) + ": " + s.reason);
    e.what = lines.joinIntoString ("\n");
    e.how = "Skipped files are not used; the rest of each pack works. Reinstall a pack whose files changed, then press "
            "Scan packs.";
    HelpCard::show (e, skippedButton);
}

void AiSettings::setStatus (const juce::String& text, juce::Colour colour)
{
    status = text;
    statusColour = colour;
    repaint();
}

void AiSettings::resized()
{
    auto r = getLocalBounds().reduced (sizes::aiCardPad);
    r.removeFromTop (20 + sizes::aiIntroH + sizes::aiGap);
    auto buttons = r.removeFromTop (sizes::aiButtonH);
    rebuildFactory.setBounds (buttons.removeFromLeft (sizes::aiRebuildW));
    buttons.removeFromLeft (sizes::gap);
    scanPacks.setBounds (buttons.removeFromLeft (sizes::aiScanW));
    buttons.removeFromLeft (sizes::gap);
    openFolder.setBounds (buttons.removeFromLeft (sizes::aiFolderW));
    r.removeFromTop (sizes::aiGap + sizes::aiLineH + sizes::aiPacksH);
    skippedButton.setBounds (r.removeFromTop (sizes::aiLineH + 4).removeFromRight (sizes::aiSkippedW));
}

void AiSettings::paint (juce::Graphics& g)
{
    chassis::drawCard (g, getLocalBounds().toFloat().reduced (0.5f));

    auto r = getLocalBounds().reduced (sizes::aiCardPad);
    auto title = r.removeFromTop (20);
    g.setColour (colours::green);
    g.fillEllipse (title.removeFromLeft (10).withSizeKeepingCentre (8, 8).toFloat());
    title.removeFromLeft (6);
    g.setFont (type::header (12.5f));
    g.setColour (colours::text);
    g.drawText ("LOCAL AI  -  RUNS 100% ON THIS MAC", title, juce::Justification::centredLeft);
    g.setFont (type::label (11.0f));
    g.setColour (colours::textDim);
    g.drawFittedText ("Describing sounds, variations, sample matching, chord ideas and Jam all run offline on this Mac. "
                      "Nothing you type, play or load is sent anywhere.",
                      r.removeFromTop (sizes::aiIntroH), juce::Justification::topLeft, 2);

    r.removeFromTop (sizes::aiGap + sizes::aiButtonH + sizes::aiGap);
    // One status line: what the set needs and is not installed (F-02) comes first, then the factory presets.
    g.setFont (font (11.5f));
    if (! shownMissing.isEmpty())
    {
        g.setColour (colours::amber);
        g.drawFittedText ("This set needs pack content that is not installed: " + shownMissing.joinIntoString ("; ") + ".",
                          r.removeFromTop (sizes::aiLineH), juce::Justification::centredLeft, 1);
    }
    else
    {
        g.setColour (statusColour);
        g.drawFittedText (status, r.removeFromTop (sizes::aiLineH), juce::Justification::centredLeft, 1);
    }

    // Packs (F-02): real scan results only.
    const auto& snap = packs::current();
    g.setFont (font (11.0f));
    g.setColour (colours::text);
    g.drawFittedText ("Packs: " + packs::summary (snap) + ". Copy a pack folder into ~/Music/VibeForge/Packs or Expansions, "
                          "then press Scan packs.",
                      r.removeFromTop (sizes::aiPacksH), juce::Justification::topLeft, 2);
    if (! snap.skipped.empty())
    {
        g.setColour (colours::amber);
        g.drawFittedText (skippedText (snap), r.removeFromTop (sizes::aiLineH + 4).withTrimmedRight (sizes::aiSkippedW + sizes::gap),
                          juce::Justification::centredLeft, 1);
    }
}

} // namespace vf::ui
