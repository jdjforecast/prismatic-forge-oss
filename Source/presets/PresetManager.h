#pragma once

#include "../params/Patch.h"
#include <juce_core/juce_core.h>
#include <atomic>
#include <functional>
#include <map>
#include <optional>

namespace vf
{

struct PresetInfo
{
    juce::File file;
    juce::String name, category, author, role, genre, prompt, source;
    juce::StringArray tags;
    bool favourite = false;
    int rating = 0;                            // 0 = not rated, 1..5 stars
    uint32_t seed = 0;
};

// Key/scale/chords/pattern settings saved with a preset ("Save Vibe") and optionally restored on load.
struct VibeSnapshot
{
    std::map<juce::String, float> values;     // Session-scope vibe parameter id -> value
    juce::String description;
    std::unique_ptr<juce::XmlElement> pattern; // <Sequencer> (lanes + chord track) or an older <Pattern>, optional
    std::unique_ptr<juce::XmlElement> laneSounds; // <LaneSounds> (SEQ-2), optional: vibes saved before keep the lanes' sounds

    VibeSnapshot() = default;
    VibeSnapshot (const VibeSnapshot& o) : values (o.values), description (o.description),
        pattern (o.pattern != nullptr ? std::make_unique<juce::XmlElement> (*o.pattern) : nullptr),
        laneSounds (o.laneSounds != nullptr ? std::make_unique<juce::XmlElement> (*o.laneSounds) : nullptr) {}
    VibeSnapshot& operator= (const VibeSnapshot& o)
    {
        values = o.values;
        description = o.description;
        pattern = o.pattern != nullptr ? std::make_unique<juce::XmlElement> (*o.pattern) : nullptr;
        laneSounds = o.laneSounds != nullptr ? std::make_unique<juce::XmlElement> (*o.laneSounds) : nullptr;
        return *this;
    }
};

struct PresetData
{
    PresetInfo info;
    Patch patch;                               // Sound + Fx scopes and macros are stored
    std::optional<VibeSnapshot> vibe;
};

// Presets live under ~/Music/VibeForge/Presets/{Factory,User,Imported/...} as .vfpreset (XML).
namespace presets
{
    juce::File rootDir();
    juce::File factoryDir();
    juce::File userDir();
    juce::File importedDir();

    // "Import previews" writes to Imported/<kPreviewsFolder>. Imports made before EXP-31m sit in legacyPreviewsDir()
    // (Imported/<localfolders::kLegacyPreviews>, juce::File() when there is none): the user's files are never moved, so
    // the browser shows that folder under the same label (D1).
    inline constexpr const char* kPreviewsFolder = "Synth previews";
    juce::File legacyPreviewsDir();

    // The category the browser shows for a preset file: its folder below root, with the legacy previews folder
    // shown as Imported/<kPreviewsFolder>.
    juce::String categoryFor (const juce::File& file, const juce::File& root = rootDir());

    // The parameters a preset keeps: the sound, its effects and the macros (not the session's vibe or play settings).
    bool isStoredParam (P p);

    juce::String toXmlString (const PresetData& data);
    std::optional<PresetData> fromXml (const juce::XmlElement& xml, const juce::File& file = {});
    std::optional<PresetData> load (const juce::File& file);
    bool save (const PresetData& data, const juce::File& file);

    // Saves into User/ with a unique, sanitised file name; returns the file (or {} on failure).
    juce::File saveUser (const PresetData& data);

    // Header-only scan of every preset (worker thread recommended for large libraries). root: tests only.
    std::vector<PresetInfo> scan (const juce::File& root = rootDir());

    bool setFavourite (const juce::File& file, bool favourite);
    bool setRating (const juce::File& file, int stars);

    // A compact description of how a patch sounds (oscillator shapes, filter, envelope, effects),
    // for "more like this": presets whose fingerprints are close sound alike.
    std::vector<float> soundFingerprint (const Patch& p);
    float fingerprintDistance (const std::vector<float>& a, const std::vector<float>& b) noexcept;
    bool moveToTrash (const juce::File& file);

    VibeSnapshot captureVibe (const Patch& p, const juce::String& description);
    void applyVibe (const VibeSnapshot& snapshot, Patch& p);

    // Curated prompts for the factory library: (prompt, category folder).
    const std::vector<std::pair<juce::String, juce::String>>& factoryPrompts();

    // Generates the factory library if it is missing or outdated. Slow (renders for loudness):
    // worker thread only. Returns the number of presets written. Stars survive regeneration (also across the
    // D1 renames); factory presets this version no longer makes are removed (to the Trash by default).
    // folder / remove: tests only (the plugin uses factoryDir() and the Trash).
    int ensureFactoryPresets (const std::atomic<bool>* cancel = nullptr, const juce::File& folder = {},
                              std::function<void (const juce::File&)> remove = {});
}

} // namespace vf
