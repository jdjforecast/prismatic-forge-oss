#include "Finish.h"
#include "PatchEdit.h"
#include <VibeForgeData.h>
#include <map>

namespace vf::finish
{

namespace
{
    Chain parseChain (const juce::var& v, Chain c = {})
    {
        auto read = [&v] (const char* key, float& out) { if (v.hasProperty (key)) out = (float) (double) v[key]; };
        read ("tiltAdd", c.tiltAdd); read ("lowCutHz", c.lowCutHz); read ("glue", c.glue); read ("width", c.width);
        read ("room", c.room); read ("roomDecay", c.roomDecay); read ("delay", c.delay); read ("saturation", c.saturation);
        read ("outWidth", c.outWidth);
        return c;
    }

    struct Table
    {
        std::map<juce::String, Chain> roles;
        std::map<juce::String, std::map<juce::String, Chain>> styles;    // genre key -> family -> chain
    };

    const Table& table()
    {
        static const Table t = []
        {
            Table r;
            const auto root = juce::JSON::parse (juce::String::fromUTF8 (VibeForgeData::finish_json, VibeForgeData::finish_jsonSize));
            if (auto* roles = root["roles"].getDynamicObject())
                for (const auto& p : roles->getProperties())
                    r.roles[p.name.toString()] = parseChain (p.value);
            if (auto* styles = root["styles"].getDynamicObject())
                for (const auto& s : styles->getProperties())
                    if (auto* families = s.value.getDynamicObject())
                        for (const auto& f : families->getProperties())
                            r.styles[s.name.toString()][f.name.toString()] = parseChain (f.value, r.roles[f.name.toString()]);
            return r;
        }();
        return t;
    }
}

juce::String familyOf (Role r)
{
    switch (r)
    {
        case Role::Bass: case Role::Sub808: case Role::Reese: case Role::AcidBass: case Role::Growl: case Role::Rumble:
        case Role::LogDrum: case Role::OrganBass: return "bass";
        case Role::Lead: case Role::SupersawLead: case Role::Hoover: case Role::Arp: case Role::VocalChop: return "lead";
        case Role::Pluck: return "pluck";
        case Role::Pad: case Role::Atmos: case Role::Drone: return "pad";
        case Role::Keys: return "keys";
        case Role::Stab: return "stab";
        case Role::Bell: case Role::Kick: case Role::Snare: case Role::Clap: case Role::HiHat: case Role::Perc: case Role::Count: break;
    }
    return {};
}

std::optional<Chain> chainFor (Role role, Genre genre)
{
    const auto family = familyOf (role);
    if (family.isEmpty())
        return std::nullopt;
    const auto& t = table();
    const juce::String genreKey = genreInfo()[(size_t) genre].key;
    if (const auto s = t.styles.find (genreKey); s != t.styles.end())
        if (const auto c = s->second.find (family); c != s->second.end())
            return c->second;
    if (const auto c = t.roles.find (family); c != t.roles.end())
        return c->second;
    return std::nullopt;
}

void apply (Patch& p, Role role, Genre genre, const SoundIntent& in)
{
    const auto chain = chainFor (role, genre);
    if (! chain)
        return;
    const auto& c = *chain;
    auto sets = [&in] (Dim d) { return in.dimWeight[(size_t) d] > 0.5f || in.negated[(size_t) d]; };
    using edit::set;
    if (! sets (Dim::Brightness) && std::abs (c.tiltAdd) > 0.0f)
        set (p, P::OutTilt, juce::jlimit (-1.0f, 1.0f, p[P::OutTilt] + c.tiltAdd));
    if (c.lowCutHz > 0.0f)
        set (p, P::OutHp, std::max (p[P::OutHp], c.lowCutHz));
    if (c.glue > 0.0f)
    {
        set (p, P::SqDepth, std::max (p.on (P::SqOn) ? p[P::SqDepth] : 0.0f, c.glue));
        set (p, P::SqOn, 1.0f);
    }
    if (c.width > 0.0f && ! sets (Dim::Width))
    {
        set (p, P::DimOn, 1.0f);
        set (p, P::DimMix, c.width);
    }
    if (c.outWidth > 0.0f && ! sets (Dim::Width))
        set (p, P::OutWidth, c.outWidth);
    if (! sets (Dim::Space))
    {
        if (c.room > 0.0f)
        {
            set (p, P::RevMix, std::max (p.on (P::RevOn) ? p[P::RevMix] : 0.0f, c.room));
            set (p, P::RevOn, 1.0f);
        }
        if (c.roomDecay > 0.0f)
            set (p, P::RevDecay, c.roomDecay);
        if (c.delay > 0.0f)
        {
            set (p, P::DlyMix, std::max (p.on (P::DlyOn) ? p[P::DlyMix] : 0.0f, c.delay));
            set (p, P::DlyOn, 1.0f);
        }
    }
    if (c.saturation > 0.0f)
    {
        set (p, P::DrvAmt, std::max (p.on (P::DrvOn) ? p[P::DrvAmt] : 0.0f, c.saturation));
        set (p, P::DrvOn, 1.0f);
    }
}

} // namespace vf::finish
