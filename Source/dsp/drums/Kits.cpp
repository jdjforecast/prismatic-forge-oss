#include "Kits.h"
#include "../../packs/Packs.h"
#include <VibeForgeData.h>

namespace vf::drums
{

namespace
{
    // Reads section.key into out: absent = keep the default; present = a number inside [lo, hi], or the kit is invalid.
    bool number (const juce::var& section, const char* key, float lo, float hi, float& out, juce::String& error)
    {
        const auto v = section[key];
        if (v.isVoid())
            return true;
        if (! (v.isDouble() || v.isInt() || v.isInt64()))
        {
            error = juce::String (key) + " is not a number";
            return false;
        }
        const auto x = (double) v;
        if (! std::isfinite (x) || x < lo || x > hi)
        {
            error = juce::String (key) + " = " + juce::String (x) + " is outside " + juce::String (lo) + ".." + juce::String (hi);
            return false;
        }
        out = (float) x;
        return true;
    }

    // Reads an enum field: absent = keep the default.
    template <typename E>
    bool choice (const juce::var& section, const char* key, std::initializer_list<const char*> names, E& out, juce::String& error)
    {
        const auto v = section[key];
        if (v.isVoid())
            return true;
        int i = 0;
        for (const auto* n : names)
        {
            if (v.toString() == n) { out = (E) i; return true; }
            ++i;
        }
        error = juce::String (key) + " \"" + v.toString() + "\" is not one of its choices";
        return false;
    }

    bool validId (const juce::String& id)
    {
        return id.length() >= 3 && id.length() <= 40 && id.containsOnly ("abcdefghijklmnopqrstuvwxyz0123456789_");
    }
}

std::optional<Kit> parseKit (const juce::String& json, juce::String* error)
{
    juce::String why;
    auto fail = [&] (const juce::String& reason) -> std::optional<Kit>
    {
        if (error != nullptr) *error = reason;
        return std::nullopt;
    };

    juce::var root;
    if (const auto result = juce::JSON::parse (json, root); result.failed())
        return fail ("not JSON: " + result.getErrorMessage());
    if (! root.isObject())
        return fail ("not a JSON object");
    if ((int) root["schemaVersion"] != 1 || ! (root["schemaVersion"].isInt() || root["schemaVersion"].isDouble()))
        return fail ("schemaVersion must be 1");

    Kit k;
    k.id = root["kitId"].toString();
    k.name = root["name"].toString();
    if (! validId (k.id))
        return fail ("kitId must be 3-40 characters a-z, 0-9 or _");
    if (k.name.trim().isEmpty())
        return fail ("name is missing");
    for (const char* section : { "kick", "snare", "hat", "perc" })
        if (! root[section].isObject())
            return fail (juce::String (section) + " is missing");

    auto& p = k.params;
    const auto kick = root["kick"], snare = root["snare"], hat = root["hat"], perc = root["perc"];
    const bool ok = number (kick, "startHz", 80, 800, p.kick.startHz, why)
                 && number (kick, "endHz", 25, 90, p.kick.endHz, why)
                 && number (kick, "pitchDecayMs", 5, 150, p.kick.pitchDecayMs, why)
                 && number (kick, "bodyDecayMs", 50, 3000, p.kick.bodyDecayMs, why)
                 && number (kick, "drive", 0, 1, p.kick.drive, why)
                 && number (kick, "click", 0, 1, p.kick.click, why)
                 && choice (snare, "mode", { "snare", "clap", "rim" }, p.snare.mode, why)
                 && number (snare, "toneHz", 120, 260, p.snare.toneHz, why)
                 && number (snare, "noiseMix", 0, 1, p.snare.noiseMix, why)
                 && number (snare, "decayMs", 60, 600, p.snare.decayMs, why)
                 && number (snare, "noiseHpHz", 500, 8000, p.snare.noiseHpHz, why)
                 && choice (hat, "source", { "metallic6", "noise" }, p.hat.source, why)
                 && number (hat, "hpHz", 3000, 12000, p.hat.hpHz, why)
                 && number (hat, "closedDecayMs", 15, 150, p.hat.closedDecayMs, why)
                 && number (hat, "openDecayMs", 150, 1200, p.hat.openDecayMs, why)
                 && choice (perc, "mode", { "bell", "rim", "tom" }, p.perc.mode, why)
                 && number (perc, "freqHz", 60, 4000, p.perc.freqHz, why)
                 && number (perc, "ratio", 0.5f, 8, p.perc.ratio, why)
                 && number (perc, "decayMs", 20, 2000, p.perc.decayMs, why);
    if (! ok)
        return fail (why);
    if (p.kick.startHz <= p.kick.endHz)
        return fail ("kick startHz must be above endHz");
    return k;
}

const std::vector<Kit>& builtInKits()
{
    static const std::vector<Kit> kits = []
    {
        // Resources/drumkits/kit_NN_<id>.json, in file-name order (NN orders them).
        std::vector<std::pair<juce::String, juce::String>> files;
        for (int i = 0; i < VibeForgeData::namedResourceListSize; ++i)
        {
            const juce::String file (VibeForgeData::getNamedResourceOriginalFilename (VibeForgeData::namedResourceList[i]));
            if (! file.startsWith ("kit_") || ! file.endsWith (".json"))
                continue;
            int size = 0;
            if (const auto* data = VibeForgeData::getNamedResource (VibeForgeData::namedResourceList[i], size))
                files.push_back ({ file, juce::String::fromUTF8 (data, size) });
        }
        std::sort (files.begin(), files.end(), [] (const auto& a, const auto& b) { return a.first < b.first; });
        std::vector<Kit> out;
        for (const auto& [file, json] : files)
        {
            juce::String error;
            if (auto k = parseKit (json, &error))
                out.push_back (std::move (*k));
            else
                jassertfalse;                            // a built-in kit must load: tests list the reason
        }
        return out;
    }();
    return kits;
}

int findBuiltInKit (const juce::String& id)
{
    const auto& all = builtInKits();
    for (size_t i = 0; i < all.size(); ++i)
        if (all[i].id == id)
            return (int) i;
    return -1;
}

const std::vector<Kit>& kits()
{
    return packs::current().kits;
}

int findKit (const juce::String& id)
{
    const auto& all = kits();
    for (size_t i = 0; i < all.size(); ++i)
        if (all[i].id == id)
            return (int) i;
    return -1;
}

int autoKitFor (int drumStyle)
{
    // vibe::drumStyleNames: Four on the floor, Techno, House, Trap, Drill, Dembow, Boom bap, UK garage, Breakbeat,
    // Drum & bass, Afro house, Minimal, Lo-fi, One drop.
    const char* id = "classic";
    switch (drumStyle)
    {
        case 3:  id = "trap_808"; break;
        case 4:  id = "sliding_drill"; break;
        case 5:  id = "dembow"; break;
        case 6:  case 12: id = "dusty_boombap"; break;
        case 7:  id = "uk_garage"; break;
        default: break;
    }
    const int i = findBuiltInKit (id);
    return i >= 0 ? i : 0;
}

} // namespace vf::drums
