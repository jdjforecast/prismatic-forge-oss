#include "StyleCatalog.h"
#include "../packs/Packs.h"
#include "../params/ParamTable.h"
#include <VibeForgeData.h>

namespace vf
{

namespace
{
    StyleDims parseDims (const juce::var& v)
    {
        StyleDims d;
        if (auto* obj = v.getDynamicObject())
            for (const auto& prop : obj->getProperties())
            {
                const int i = StyleCatalog::dimIndex (prop.name.toString());
                if (i >= 0)
                {
                    d.value[(size_t) i] = juce::jlimit (0.0f, 1.0f, (float) (double) prop.value);
                    d.weight[(size_t) i] = 1.0f;
                }
            }
        return d;
    }

    juce::StringArray parseStrings (const juce::var& v)
    {
        juce::StringArray out;
        if (auto* arr = v.getArray())
            for (const auto& s : *arr)
                out.add (s.toString());
        return out;
    }

    RoleRecipe parseRoleRecipe (const juce::var& v)
    {
        RoleRecipe r;
        r.recipes = parseStrings (v["recipes"]);
        r.dims = parseDims (v["dims"]);
        if (auto* obj = v["params"].getDynamicObject())
            r.params = obj->getProperties();
        return r;
    }
}

int StyleCatalog::roleIndex (const juce::String& key)
{
    for (int i = 0; i < kNumRoles; ++i)
        if (key == roleInfo()[(size_t) i].key) return i;
    return -1;
}

int StyleCatalog::genreIndex (const juce::String& key)
{
    for (int i = 0; i < kNumGenres; ++i)
        if (key == genreInfo()[(size_t) i].key) return i;
    return -1;
}

int StyleCatalog::dimIndex (const juce::String& key)
{
    for (int i = 0; i < kNumDims; ++i)
        if (key == dimInfo()[(size_t) i].key) return i;
    return -1;
}

int StyleCatalog::scaleIndex (const juce::String& key)
{
    static const juce::StringArray keys { "major", "minor", "dorian", "phrygian", "mixolydian", "lydian",
                                          "harmonic_minor", "pentatonic_major", "pentatonic_minor" };
    return keys.indexOf (key);
}

juce::File StyleCatalog::userFile()
{
    return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("VibeForge").getChildFile ("styles.user.json");
}

StyleCatalog StyleCatalog::fromJson (const juce::String& json, juce::String* error)
{
    StyleCatalog c;
    juce::var root;
    const auto result = juce::JSON::parse (json, root);
    if (result.failed())
    {
        if (error != nullptr) *error = result.getErrorMessage();
        return c;
    }

    if (auto* moods = root["moods"].getArray())
        for (const auto& m : *moods)
        {
            MoodStyle s;
            s.key = m["key"].toString();
            s.display = m["display"].toString();
            s.description = m["desc"].toString();
            s.kind = m.hasProperty ("kind") ? m["kind"].toString() : juce::String ("mood");
            s.aliases = parseStrings (m["aliases"]);
            s.dims = parseDims (m["dims"]);
            s.recipes = parseStrings (m["recipes"]);
            s.scale = scaleIndex (m["scale"].toString());
            if (s.key.isNotEmpty())
                c.moodList.push_back (std::move (s));
        }

    if (auto* refs = root["references"].getArray())
        for (const auto& r : *refs)
        {
            ReferenceStyle s;
            s.key = r["key"].toString();
            s.display = r["display"].toString();
            s.kind = r["kind"].toString();
            s.signature = r["signature"].toString();
            s.aliases = parseStrings (r["aliases"]);
            s.dims = parseDims (r["dims"]);
            s.bpm = (float) (double) r["bpm"];
            s.scale = scaleIndex (r["scale"].toString());
            s.defaultRole = roleIndex (r["role"].toString());
            if (auto* g = r["genres"].getDynamicObject())
                for (const auto& prop : g->getProperties())
                    if (const int gi = genreIndex (prop.name.toString()); gi >= 0)
                        s.genres[(size_t) gi] = (float) (double) prop.value;
            if (auto* roles = r["roles"].getDynamicObject())
                for (const auto& prop : roles->getProperties())
                {
                    if (prop.name.toString() == "*")
                        s.anyRole = parseRoleRecipe (prop.value);
                    else if (const int ri = roleIndex (prop.name.toString()); ri >= 0)
                        s.roles[ri] = parseRoleRecipe (prop.value);
                }
            if (s.key.isNotEmpty())
                c.refList.push_back (std::move (s));
        }

    return c;
}

void StyleCatalog::merge (const StyleCatalog& other)
{
    for (const auto& m : other.moodList)
    {
        if (const int i = findMood (m.key); i >= 0) moodList[(size_t) i] = m;
        else moodList.push_back (m);
    }
    for (const auto& r : other.refList)
    {
        if (const int i = findReference (r.key); i >= 0) refList[(size_t) i] = r;
        else refList.push_back (r);
    }
}

int StyleCatalog::findMood (const juce::String& key) const
{
    for (size_t i = 0; i < moodList.size(); ++i)
        if (moodList[i].key == key) return (int) i;
    return -1;
}

int StyleCatalog::findReference (const juce::String& key) const
{
    for (size_t i = 0; i < refList.size(); ++i)
        if (refList[i].key == key) return (int) i;
    return -1;
}

const StyleCatalog& StyleCatalog::get()
{
    return packs::current().styles;
}

} // namespace vf
