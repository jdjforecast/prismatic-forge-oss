#pragma once

#include "SoundIntent.h"
#include <map>
#include <optional>

namespace vf
{

// Sparse dimension targets: value + presence weight per dimension.
struct StyleDims
{
    std::array<float, kNumDims> value {};
    std::array<float, kNumDims> weight {};
    bool any() const { for (auto w : weight) if (w > 0.0f) return true; return false; }
};

struct RoleRecipe
{
    juce::StringArray recipes;
    StyleDims dims;
    juce::NamedValueSet params;                      // concrete anchor values by canonical name (GEN-02, recipes::applyParams)
};

struct MoodStyle
{
    juce::String key, display, description, kind;    // kind: "mood" or "imagery"
    juce::StringArray aliases;
    StyleDims dims;
    juce::StringArray recipes;
    int scale = -1;                                   // index into choices::scales(), -1 = none
};

struct ReferenceStyle
{
    juce::String key, display, kind, signature;      // kind: "artist" or "sound"
    juce::StringArray aliases;
    std::array<float, kNumGenres> genres {};
    StyleDims dims;
    std::map<int, RoleRecipe> roles;                 // Role index -> recipe
    std::optional<RoleRecipe> anyRole;               // "*" entry
    int defaultRole = -1;                            // sounds: the role they imply
    float bpm = 0.0f;
    int scale = -1;

    const RoleRecipe* recipeFor (Role r) const
    {
        if (auto it = roles.find ((int) r); it != roles.end()) return &it->second;
        return anyRole ? &*anyRole : nullptr;
    }
};

// Moods, imagery, artist references and classic sounds (Resources/styles.json, embedded), merged with the styles of
// installed packs and expansions, then ~/Music/VibeForge/styles.user.json (F-02: packs::current().styles).
class StyleCatalog
{
public:
    static const StyleCatalog& get();          // valid for the session (a rescan publishes a new one)
    static StyleCatalog fromJson (const juce::String& json, juce::String* error = nullptr);

    const std::vector<MoodStyle>& moods() const noexcept { return moodList; }
    const std::vector<ReferenceStyle>& references() const noexcept { return refList; }

    int findMood (const juce::String& key) const;
    int findReference (const juce::String& key) const;

    static int roleIndex (const juce::String& key);
    static int genreIndex (const juce::String& key);
    static int dimIndex (const juce::String& key);
    static int scaleIndex (const juce::String& key);
    static juce::File userFile();

    void merge (const StyleCatalog& other);   // user entries replace same-key entries

private:
    std::vector<MoodStyle> moodList;
    std::vector<ReferenceStyle> refList;
};

} // namespace vf
