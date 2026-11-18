#include "SoundIntent.h"

namespace vf
{

const std::array<NamedItem, kNumRoles>& roleInfo()
{
    static const std::array<NamedItem, kNumRoles> r {{
        { "bass",          "Bass",      "A bassline sound: low, mono, solid (house/techno/general basslines)" },
        { "sub_808",       "808",       "An 808 or sub bass: deep sine-like boom, long decay, often with pitch slides (trap, drill, reggaeton)" },
        { "reese",         "Reese",     "A reese bass: detuned, phasing, rolling saw bass (drum and bass, jungle, neuro)" },
        { "acid_bass",     "Acid",      "An acid bassline: squelchy resonant 303-style line with slides and accents" },
        { "hoover",        "Hoover",    "A hoover / rave synth: huge detuned pitch-swooping rave sound (hard techno, jungle, hardstyle)" },
        { "growl",         "Growl",     "A growl or wobble bass: aggressive talking, formant, LFO-wobbled bass (dubstep, riddim, neuro)" },
        { "rumble",        "Rumble",    "A techno rumble: dark reverberant low-end drone that pumps under the kick" },
        { "log_drum",      "Log Drum",  "An amapiano log drum: short, knocky, pitched percussive bass" },
        { "organ_bass",    "Organ Bass","An organ bass: 90s house M1-style organ bassline" },
        { "lead",          "Lead",      "A lead synth: monophonic melody sound that cuts through the mix" },
        { "supersaw_lead", "Supersaw",  "A supersaw lead or chord: wide, bright stack of detuned saws (trance, big room, future bass)" },
        { "pad",           "Pad",       "A pad: soft, sustained, lush background chords" },
        { "pluck",         "Pluck",     "A pluck: short percussive melodic notes that decay quickly" },
        { "stab",          "Stab",      "A chord stab: short punchy chord hits (house, techno, garage)" },
        { "keys",          "Keys",      "Keys: electric piano, rhodes, organ or piano-like chords" },
        { "bell",          "Bell",      "A bell or mallet: glassy, metallic, bell-like tones" },
        { "arp",           "Arp",       "An arpeggio or sequence sound: rhythmic repeating notes" },
        { "atmos",         "Atmos",     "An atmosphere or texture: evolving soundscape, noise, FX, risers" },
        { "vocal_chop",    "Vocal",     "A vocal-like synth: formant, choir, vowel or chopped-vocal character" },
        { "drone",         "Drone",     "A drone: long sustained evolving tone" },
        { "kick",          "Kick",      "A kick drum: sine body with a fast pitch drop and a click (909, 808, techno, house)" },
        { "snare",         "Snare",     "A snare drum: tonal body plus bright noise rattle" },
        { "clap",          "Clap",      "A hand clap: bursts of band-passed noise with a short room" },
        { "hihat",         "Hi-hat",    "A hi-hat or cymbal: short bright metallic noise" },
        { "perc",          "Perc",      "A percussion hit: tom, conga, rim, woodblock or FM blip" },
    }};
    return r;
}

const std::array<NamedItem, kNumGenres>& genreInfo()
{
    static const std::array<NamedItem, kNumGenres> g {{
        { "melodic_techno",    "Melodic Techno",   "Melodic techno / progressive techno (emotional, hypnotic)" },
        { "hard_techno",       "Hard Techno",      "Hard, industrial or warehouse techno (fast, distorted, aggressive)" },
        { "acid_techno",       "Acid Techno",      "Acid techno / acid house built on 303-style squelchy lines" },
        { "minimal_techno",    "Minimal",          "Minimal techno / microhouse (sparse, tight, clicky)" },
        { "deep_house",        "Deep House",       "Deep house (warm, jazzy chords, soulful, laid-back)" },
        { "tech_house",        "Tech House",       "Tech house (groovy, punchy, rolling basslines)" },
        { "afro_house",        "Afro House",       "Afro house (organic, percussive, spiritual, warm)" },
        { "progressive_house", "Progressive House","Progressive house (euphoric, wide, building)" },
        { "uk_garage",         "UK Garage",        "UK garage / 2-step / speed garage (swung, bouncy, organ basses)" },
        { "amapiano",          "Amapiano",         "Amapiano (log drums, jazzy keys, laid-back South African house)" },
        { "big_room",          "Big Room",         "Big room / festival EDM (huge leads, massive drops)" },
        { "future_bass",       "Future Bass",      "Future bass (wide supersaw chords, heavy sidechain, bright and emotional)" },
        { "dubstep",           "Dubstep",          "Dubstep / riddim / brostep (wobbles, growls, heavy)" },
        { "trance",            "Trance",           "Trance / uplifting / psytrance (supersaws, arps, euphoric)" },
        { "hard_dance",        "Hard Dance",       "Hardstyle / hard dance / rawstyle / hardcore (distorted, pitched kicks and screeches)" },
        { "liquid_dnb",        "Liquid DnB",       "Liquid drum and bass (smooth, soulful, rolling)" },
        { "neuro_dnb",         "Neuro DnB",        "Neurofunk / heavy drum and bass (technical, gritty, reese basses)" },
        { "jungle",            "Jungle",           "Jungle / breakbeat (amen breaks, subs, rave stabs)" },
        { "trap",              "Trap",             "Trap (808s, hi-hat rolls, dark melodies, bells)" },
        { "drill",             "Drill",            "Drill (UK/NY: sliding 808s, dark minor melodies)" },
        { "boom_bap",          "Boom Bap",         "Boom bap / classic 90s hip hop (dusty, soulful, sampled feel)" },
        { "lofi",              "Lo-Fi",            "Lo-fi hip hop / chillhop (dusty, warm, vinyl, relaxed)" },
        { "reggaeton",         "Reggaeton",        "Reggaeton / perreo / latin urban (dembow groove, plucks, keys, 808s)" },
        { "dembow",            "Dembow",           "Dominican dembow (fast, energetic, percussive)" },
        { "phonk",             "Phonk",            "Phonk / Brazilian funk (cowbells, distorted 808s, Memphis samples)" },
        { "afrobeats",         "Afrobeats",        "Afrobeats / afropop (bright plucks, bouncy, melodic)" },
        { "ambient",           "Ambient",          "Ambient / cinematic / chill (spacious, slow, evolving)" },
        { "generic",           "Electronic",       "No specific genre" },
    }};
    return g;
}

const std::array<NamedItem, kNumDims>& dimInfo()
{
    static constexpr NamedItem table[] {
        { "brightness", "Brightness", "how bright versus dark/muffled the sound is" },
        { "warmth",     "Warmth",     "how warm/analog versus cold/digital it is" },
        { "grit",       "Grit",       "how distorted, dirty or aggressive versus clean it is" },
        { "movement",   "Movement",   "how much the sound moves, wobbles or evolves over time" },
        { "space",      "Space",      "how much reverb/space/ambience versus dry it is" },
        { "width",      "Width",      "how wide in stereo versus narrow/mono it is" },
        { "punch",      "Punch",      "how punchy/snappy the attack is versus soft" },
        { "length",     "Length",     "how long the notes ring versus short/staccato" },
        { "thickness",  "Thickness",  "how fat/thick/massive versus thin it is" },
        { "texture",    "Texture",    "how much noise, grain or texture it has" },
        { "metallic",   "Metallic",   "how metallic, bell-like, FM or glassy it is" },
        { "pump",       "Pump",       "how much it pumps/ducks with a sidechain feel" },
        { "energy",     "Energy",     "how energetic/intense versus calm/relaxed it is" },
        { "vintage",    "Vintage",    "how vintage, retro, lo-fi or worn it sounds" },
        { "weight",     "Weight",     "how much low-end body and sub weight it has versus light" },
    };
    static_assert (std::size (table) == kNumDims, "one entry per Dim");
    static const std::array<NamedItem, kNumDims> d = []
    {
        std::array<NamedItem, kNumDims> a {};
        std::copy (std::begin (table), std::end (table), a.begin());
        return a;
    }();
    return d;
}

const std::array<NamedItem, kNumFlags>& flagInfo()
{
    static const std::array<NamedItem, kNumFlags> f {{
        { "glide",      "Glide",     "notes slide or glide into each other (portamento, sliding 808s, acid slides)" },
        { "acid",       "Acid",      "a squelchy, highly resonant acid / 303 filter character" },
        { "vocal",      "Vocal",     "a vocal, talking, vowel or formant quality" },
        { "pitch_drop", "Pitch drop","a pitch dive or drop at the start of notes (808 knock, laser, kick-like)" },
    }};
    return f;
}

const std::array<const char*, 5>& dimLevels (Dim d)
{
    static constexpr std::array<const char*, 5> levels[] {
        {{ "muffled, like through a wall", "dark and rounded", "balanced", "crisp and present", "piercing, fizzy highs" }},
        {{ "cold, sterile, digital", "clean and neutral", "slightly warm", "warm and analog", "very warm, saturated, vintage analog" }},
        {{ "perfectly clean", "subtle saturation", "noticeably driven", "dirty and distorted", "extremely distorted, aggressive, screaming" }},
        {{ "completely static", "subtle motion", "gently moving", "clearly wobbling or rolling", "constantly evolving, heavy wobble" }},
        {{ "completely dry", "a little room", "moderate reverb", "big hall, spacious", "huge cavernous wash" }},
        {{ "mono, centred", "slightly wide", "normal stereo", "wide", "extremely wide, huge stereo image" }},
        {{ "soft, slow attack", "gentle attack", "normal attack", "punchy", "very snappy, percussive transient" }},
        {{ "very short, staccato", "short", "medium", "long", "very long, sustained, endless" }},
        {{ "thin, lean", "light", "full", "fat and thick", "massive, huge, stacked" }},
        {{ "pure, no noise", "a hint of air", "some texture", "noisy, grainy", "very noisy, granular, crackly" }},
        {{ "not metallic at all", "slightly glassy", "somewhat metallic", "clearly metallic, bell-like", "extremely metallic, clangy FM" }},
        {{ "no pumping", "slight pump", "moderate sidechain pump", "strong pumping", "extreme sidechain pumping" }},
        {{ "very calm, relaxed", "chilled", "moderate energy", "energetic, driving", "maximum energy, intense" }},
        {{ "modern, pristine", "slightly vintage", "retro character", "clearly vintage, worn", "very lo-fi, dusty, vinyl, tape" }},
        {{ "no low end, airy", "light", "balanced low end", "heavy low end", "massive sub weight" }},
    };
    static_assert (std::size (levels) == kNumDims, "five levels per Dim");
    return levels[(size_t) d];
}

std::pair<const char*, const char*> dimAdjectives (Dim d)
{
    switch (d)
    {
        case Dim::Brightness: return { "Dark", "Bright" };
        case Dim::Warmth:     return { "Cold", "Warm" };
        case Dim::Grit:       return { "Clean", "Gritty" };
        case Dim::Movement:   return { "Steady", "Rolling" };
        case Dim::Space:      return { "Dry", "Spacey" };
        case Dim::Width:      return { "Narrow", "Wide" };
        case Dim::Punch:      return { "Soft", "Punchy" };
        case Dim::Length:     return { "Short", "Long" };
        case Dim::Thickness:  return { "Thin", "Fat" };
        case Dim::Texture:    return { "Pure", "Grainy" };
        case Dim::Metallic:   return { "Round", "Metallic" };
        case Dim::Pump:       return { "Still", "Pumping" };
        case Dim::Energy:     return { "Chill", "Driving" };
        case Dim::Vintage:    return { "Modern", "Vintage" };
        case Dim::Weight:     return { "Light", "Weighty" };
        case Dim::Count:      break;
    }
    return { "", "" };
}

Role SoundIntent::topRole() const
{
    int best = 0;
    for (int i = 1; i < kNumRoles; ++i)
        if (role[(size_t) i] > role[(size_t) best]) best = i;
    return (Role) best;
}

Genre SoundIntent::topGenre() const
{
    int best = (int) Genre::Generic;
    float bestV = 0.0f;
    for (int i = 0; i < kNumGenres; ++i)
        if (genre[(size_t) i] > bestV) { bestV = genre[(size_t) i]; best = i; }
    return (Genre) best;
}

void SoundIntent::normalise()
{
    auto norm = [] (auto& arr)
    {
        float sum = 0.0f;
        for (auto v : arr) sum += v;
        if (sum > 1.0e-6f)
            for (auto& v : arr) v /= sum;
        return sum > 1.0e-6f;
    };
    hasRoleEvidence = hasRoleEvidence || norm (role);
    hasGenreEvidence = hasGenreEvidence || norm (genre);
    for (auto& d : dim) d = juce::jlimit (0.0f, 1.0f, d);
    for (auto& w : dimWeight) w = juce::jlimit (0.0f, 1.0f, w);
}

juce::String SoundIntent::summary() const
{
    juce::StringArray parts;
    parts.add (roleInfo()[(size_t) topRole()].display);
    const auto g = topGenre();
    if (g != Genre::Generic)
        parts.add (genreInfo()[(size_t) g].display);

    // strongest specified dimensions as adjectives
    std::vector<std::pair<float, int>> strength;
    for (int d = 0; d < kNumDims; ++d)
        if (dimWeight[(size_t) d] > 0.2f)
            strength.push_back ({ std::abs (dim[(size_t) d] - 0.5f) * dimWeight[(size_t) d], d });
    std::sort (strength.begin(), strength.end(), [] (auto& a, auto& b) { return a.first > b.first; });

    juce::StringArray adjectives;
    for (size_t i = 0; i < std::min<size_t> (3, strength.size()); ++i)
    {
        const int d = strength[i].second;
        if (strength[i].first < 0.05f) continue;
        const auto adj = dimAdjectives ((Dim) d);
        adjectives.add (juce::String (dim[(size_t) d] >= 0.5f ? adj.second : adj.first).toLowerCase());
    }
    if (! adjectives.isEmpty())
        parts.add (adjectives.joinIntoString (", "));

    if (kind == Kind::Tweak)
        return juce::String ("Tweak: ") + (tweakDirection > 0 ? "more " : "less ") + dimInfo()[(size_t) tweakDim].display;

    return parts.joinIntoString (juce::String::fromUTF8 (" \xc2\xb7 "));
}

} // namespace vf
