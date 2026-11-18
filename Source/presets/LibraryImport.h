#pragma once

#include "PresetManager.h"
#include "../ai/SoundIntent.h"
#include <functional>

namespace vf
{

// Builds Prismatic Forge presets from a folder of preset previews (audio demos of another library's presets) or
// from any folder of samples. Only the audio is analysed: nothing from the source library is copied,
// the results are Prismatic Forge synth patches for personal use.
namespace libraryimport
{
    struct Item
    {
        juce::File audio;
        juce::String name;          // display name without the category prefix
        juce::String category;      // "Bass", "Pad", ... ("" if unknown)
        int roleHint = -1;          // Role index, -1 = let the matcher guess
        bool phrase = false;        // arps / sequences / demo phrases: timbre matching
    };

    struct Options
    {
        double secondsPerItem = 3.0;    // matcher budget per preview
        bool skipUnsuited = true;       // drums, vocals and acoustic instruments are skipped
        int limit = 0;                  // 0 = everything
        juce::String folderName;        // Imported/<folderName>; default: source folder name
        juce::File outputOverride;      // write here instead (trial runs, tests)
        juce::File earlierOutput;       // items already imported here (an older folder name) are skipped too
        bool previewsAsPhrases = true;  // library demo previews: timbre matching for every category
    };

    struct Progress
    {
        int done = 0, total = 0, written = 0, skipped = 0;
        juce::String current;
    };

    // Category abbreviations before the name ("BS Example Bass" -> Bass, "PAD Example" -> Pad). Returns false for categories the synth cannot
    // imitate convincingly (drums, guitars, strings, brass, choirs, vocals...).
    bool classify (const juce::String& fileName, Item& item);

    // Finds audio previews / samples below a folder (hidden ".previews" folders included).
    std::vector<Item> scan (const juce::File& folder, const Options& options);

    // Analyses, matches and saves each item into Imported/<folder>. Already-imported items are
    // skipped, so an interrupted import resumes. Worker thread only.
    Progress run (const juce::File& folder, const Options& options,
                  std::function<void (const Progress&)> onProgress = {}, const std::atomic<bool>* cancel = nullptr);

    juce::File outputDir (const juce::File& sourceFolder, const Options& options);

    // Re-runs loudness matching on presets already in a folder (after a loudness-model change).
    // Returns the number of presets updated.
    int relevel (const juce::File& presetFolder, std::function<void (int done, int total)> onProgress = {});

    // Quality check used when tuning: timbre distance between each imported preset (rendered
    // like a phrase) and its source preview. Lower is better.
    float evaluate (const juce::File& sourceFolder, const juce::File& importedFolder, const Options& options);
}

} // namespace vf
