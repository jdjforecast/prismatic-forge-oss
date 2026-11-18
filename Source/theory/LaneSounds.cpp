#include "LaneSounds.h"
#include "../ai/PromptParser.h"
#include "../params/Macros.h"
#include "../presets/PresetManager.h"
#include <algorithm>
#include <cmath>

namespace vf::vibe
{

int partVoiceLimit (int lane) noexcept
{
    static constexpr int limits[kLanes] { 8, 2, 4, 4 };
    return limits[(size_t) juce::jlimit (0, kLanes - 1, lane)];
}

Patch laneSoundPatch (const Patch& from)
{
    Patch p = Patch::defaults();
    for (const auto& s : paramTable())
        if (presets::isStoredParam (s.index))
            p[s.index] = from[s.index];
    // The engine it plays on too (a setting, not a stored sound parameter): a copy from a set on an older engine sounds
    // as that set does (review I4).
    p[P::EngineVersion] = from[P::EngineVersion];
    return p;
}

std::unique_ptr<juce::XmlElement> toXml (const LaneSounds& s)
{
    auto xml = std::make_unique<juce::XmlElement> ("LaneSounds");
    juce::StringArray solo;
    for (bool b : s.solo) solo.add (b ? "1" : "0");
    xml->setAttribute ("solo", solo.joinIntoString (","));
    xml->setAttribute ("keys", s.keys);
    for (int i = 0; i < kLanes; ++i)
    {
        const auto& l = s.lanes[(size_t) i];
        if (! l.own)
            continue;
        auto* e = xml->createNewChildElement ("Lane");
        e->setAttribute ("index", i);
        e->setAttribute ("name", l.name);
        e->setAttribute ("role", l.role);
        e->setAttribute ("file", l.presetFile);
        e->setAttribute ("level", (double) l.level);
        e->setAttribute ("pan", (double) l.pan);
        e->setAttribute ("engine", engineVersion (l.patch));
        for (const auto& spec : paramTable())
            if (presets::isStoredParam (spec.index))
            {
                auto* p = e->createNewChildElement ("P");
                p->setAttribute ("id", spec.id);
                p->setAttribute ("v", (double) l.patch[spec.index]);
            }
    }
    return xml;
}

LaneSounds laneSoundsFromXml (const juce::XmlElement& xml)
{
    LaneSounds s;
    const auto solo = juce::StringArray::fromTokens (xml.getStringAttribute ("solo"), ",", {});
    for (int i = 0; i < (int) s.solo.size() && i < solo.size(); ++i)
        s.solo[(size_t) i] = solo[i].getIntValue() != 0;
    s.keys = juce::jlimit (kMainKeys, kDrumsLane, xml.getIntAttribute ("keys", kMainKeys));
    for (auto* e : xml.getChildWithTagNameIterator ("Lane"))
    {
        const int i = e->getIntAttribute ("index", -1);
        if (i < 0 || i >= kLanes)
            continue;
        auto& l = s.lanes[(size_t) i];
        l.own = true;
        l.name = e->getStringAttribute ("name");
        l.role = e->getStringAttribute ("role");
        l.presetFile = e->getStringAttribute ("file");
        // A corrupt number must not reach the gains (NaN would silence the whole plug-in, review M11).
        auto finite = [] (double v, double fallback) { return std::isfinite (v) ? v : fallback; };
        l.level = (float) juce::jlimit (0.0, 2.0, finite (e->getDoubleAttribute ("level", 1.0), 1.0));
        l.pan = (float) juce::jlimit (-1.0, 1.0, finite (e->getDoubleAttribute ("pan", 0.0), 0.0));
        l.patch = Patch::defaults();
        l.patch[P::EngineVersion] = spec (P::EngineVersion).clamp ((float) e->getIntAttribute ("engine", engineVersion (Patch::defaults())));
        for (auto* p : e->getChildWithTagNameIterator ("P"))
        {
            const int k = findParamIndex (p->getStringAttribute ("id"));    // unknown ids are ignored
            const double v = p->getDoubleAttribute ("v");
            if (k >= 0 && std::isfinite (v) && presets::isStoredParam (paramTable()[(size_t) k].index))
                l.patch.v[(size_t) k] = paramTable()[(size_t) k].clamp ((float) v);
        }
    }
    return s;
}

namespace
{
    const std::array<bool, kNumParams>& laneSoundParams()
    {
        static const std::array<bool, kNumParams> table = []
        {
            std::array<bool, kNumParams> t {};
            for (const auto& s : paramTable())
                t[(size_t) idx (s.index)] = presets::isStoredParam (s.index) || s.index == P::EngineVersion;
            return t;
        }();
        return table;
    }
    const bool laneSoundParamsBuilt = (laneSoundParams(), true);   // built at load time, never on the audio thread
}

bool isLaneSoundParam (int paramIndex) noexcept
{
    return paramIndex >= 0 && paramIndex < kNumParams && laneSoundParams()[(size_t) paramIndex];
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"
bool differsInMacrosOnly (const Patch& a, const Patch& b) noexcept
{
    bool macros = false;
    for (int i = 0; i < kNumParams; ++i)
    {
        if (a.v[(size_t) i] == b.v[(size_t) i])
            continue;
        if (i < idx (P::MacroEnergy) || i > idx (P::MacroTexture))
            return false;
        macros = true;
    }
    return macros;
}
#pragma clang diagnostic pop

juce::String laneRoleWord (int lane)
{
    static const char* words[kLanes] { "keys", "bass", "pluck", "lead" };
    return words[(size_t) juce::jlimit (0, kLanes - 1, lane)];
}

juce::StringArray laneRoleKeys (int lane)
{
    switch (juce::jlimit (0, kLanes - 1, lane))
    {
        case 0:  return { "keys", "pad", "stab" };
        case 1:  return { "bass", "sub_808", "reese", "acid_bass", "hoover", "growl", "rumble", "log_drum", "organ_bass" };
        case 2:  return { "pluck", "arp", "bell" };
        default: return { "lead", "supersaw_lead" };
    }
}

juce::String lanePrompt (int lane, const juce::String& text, bool laneHasSound)
{
    const auto trimmed = text.trim();
    if (trimmed.isEmpty())
        return laneRoleWord (lane);
    const auto parsed = prompt::parse (trimmed, laneHasSound);
    const bool namesRole = std::any_of (parsed.sounds.begin(), parsed.sounds.end(), [] (const SoundIntent& s) { return s.hasRoleEvidence; });
    return parsed.tweak || namesRole ? trimmed : trimmed + " " + laneRoleWord (lane);
}

LaneMix makeMix (const LaneSounds& s, const std::array<uint32_t, kLanes>& versions, const std::array<uint32_t, kLanes>& serials)
{
    LaneMix m;
    for (int i = 0; i < kLanes; ++i)
    {
        const auto& l = s.lanes[(size_t) i];
        m.own[(size_t) i] = l.own;
        m.version[(size_t) i] = versions[(size_t) i];
        m.serial[(size_t) i] = serials[(size_t) i];
        if (l.own)
            applyMacros (l.patch, m.patch[(size_t) i]);
        else
            m.patch[(size_t) i] = Patch::defaults();
        // Equal power: the centre keeps the level on both sides.
        const float angle = (juce::jlimit (-1.0f, 1.0f, l.pan) + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
        const float level = juce::jlimit (0.0f, 2.0f, l.level);
        m.gainL[(size_t) i] = level * juce::MathConstants<float>::sqrt2 * std::cos (angle);
        m.gainR[(size_t) i] = level * juce::MathConstants<float>::sqrt2 * std::sin (angle);
    }
    for (int i = 0; i <= kDrumsLane; ++i)
        if (s.solo[(size_t) i])
            m.solo = (uint8_t) (m.solo | (1u << i));
    if (s.keys == kDrumsLane)
        m.keysPart = (int8_t) kDrumsLane;
    else if (s.keys >= 0 && s.keys < kLanes && s.lanes[(size_t) s.keys].own)
        m.keysPart = (int8_t) s.keys;
    return m;
}

} // namespace vf::vibe
