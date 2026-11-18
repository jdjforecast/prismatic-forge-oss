#include "VibeDescriber.h"
#include "ChordSuggester.h"
#include "../ai/Vocabulary.h"
#include "../params/ParamTable.h"

namespace vf::theory
{

namespace
{
    int pcOf (int n) noexcept { return ((n % 12) + 12) % 12; }

    // A bass pattern that suits the genre (when the text asks for a bass / bassline).
    int bassStyleFor (Genre g) noexcept
    {
        switch (g)
        {
            case Genre::AcidTechno: return 14;                                            // Acid Line
            case Genre::MelodicTechno: case Genre::HardTechno: case Genre::MinimalTechno: return 5;   // Rolling 16ths
            case Genre::LiquidDnB: case Genre::NeuroDnB: case Genre::Jungle: return 15;   // Reese Roll
            case Genre::Reggaeton: case Genre::Dembow: case Genre::Trap: case Genre::Drill:
            case Genre::Phonk: case Genre::BoomBap: case Genre::Afrobeats: return 8;      // Tresillo
            default: return 4;                                                            // Offbeat Bass
        }
    }

    bool has (const juce::String& text, std::initializer_list<const char*> words)
    {
        const auto t = " " + Vocabulary::normalise (text) + " ";
        for (auto* w : words)
            if (t.contains (juce::String (" ") + w + " ")) return true;
        return false;
    }

    // Pattern style per genre (index into the "Pattern Style" choices) and a default rate / swing.
    struct GenreVibe { int style; int rate; float swing; Voicing voicing; int bpm; };
    GenreVibe genreVibe (Genre g)
    {
        switch (g)
        {
            case Genre::Reggaeton:      return { 7, 3, 0.0f, Voicing::Triad, 95 };        // Dembow
            case Genre::Dembow:         return { 7, 3, 0.0f, Voicing::Triad, 120 };
            case Genre::DeepHouse:      return { 16, 3, 0.1f, Voicing::DeepHouse, 122 };   // Chord Pump
            case Genre::TechHouse:      return { 4, 3, 0.1f, Voicing::Stab, 126 };         // Offbeat Bass
            case Genre::AfroHouse:      return { 17, 3, 0.2f, Voicing::Seventh, 122 };     // Afro Groove
            case Genre::ProgressiveHouse: return { 13, 3, 0.0f, Voicing::Triad, 124 };     // Pluck Sequence
            case Genre::MelodicTechno:  return { 0, 3, 0.0f, Voicing::Triad, 124 };        // Arp Up
            case Genre::HardTechno:     return { 10, 3, 0.0f, Voicing::Stab, 150 };        // Techno Stab
            case Genre::MinimalTechno:  return { 10, 3, 0.0f, Voicing::Stab, 128 };
            case Genre::AcidTechno:     return { 14, 3, 0.0f, Voicing::Power, 135 };       // Acid Line
            case Genre::UKGarage:       return { 9, 3, 0.55f, Voicing::Seventh, 132 };     // UK Garage
            case Genre::Trance:         return { 6, 3, 0.0f, Voicing::Triad, 138 };        // Trance Gate
            case Genre::BigRoom:        return { 16, 3, 0.0f, Voicing::Stab, 128 };
            case Genre::FutureBass:     return { 16, 3, 0.0f, Voicing::Ninth, 150 };
            case Genre::HardDance:      return { 6, 3, 0.0f, Voicing::Power, 150 };
            case Genre::LiquidDnB:      return { 15, 3, 0.0f, Voicing::Ninth, 174 };       // Reese Roll
            case Genre::NeuroDnB:       return { 15, 3, 0.0f, Voicing::Power, 174 };
            case Genre::Jungle:         return { 15, 3, 0.0f, Voicing::Seventh, 170 };
            case Genre::Trap:           return { 12, 3, 0.2f, Voicing::Triad, 140 };       // Hip-Hop Bounce
            case Genre::Drill:          return { 8, 3, 0.0f, Voicing::Triad, 142 };        // Tresillo (16 steps need 1/16, not a triplet rate)
            case Genre::BoomBap:        return { 12, 3, 0.45f, Voicing::Seventh, 90 };
            case Genre::LoFi:           return { 11, 1, 0.3f, Voicing::Ninth, 80 };        // Broken Chord, 1/8
            case Genre::Phonk:          return { 12, 3, 0.1f, Voicing::Triad, 130 };
            case Genre::Afrobeats:      return { 17, 3, 0.25f, Voicing::Seventh, 105 };
            case Genre::Amapiano:       return { 17, 3, 0.2f, Voicing::Ninth, 113 };
            case Genre::Dubstep:        return { 12, 3, 0.0f, Voicing::Power, 140 };
            case Genre::Ambient:        return { 2, 1, 0.0f, Voicing::Spread, 80 };        // Arp Up/Down, 1/8
            case Genre::Generic: case Genre::Count: break;
        }
        return { 0, 3, 0.0f, Voicing::Seventh, 0 };
    }
}

VibeDescription describeVibe (const juce::String& text, uint32_t seed)
{
    VibeDescription d;
    const auto intent = Vocabulary::get().parse (text);
    d.genre = intent.hasGenreEvidence ? intent.topGenre() : Genre::Generic;

    // Key and scale: named, or from the mood (bright / happy = major, dark / sad = minor ...).
    int key = 9;
    Scale scale = Scale::Minor;
    if (parseKey (text, key, scale))
        d.keyFromText = true;
    else
    {
        const float bright = intent.dimWeight[(size_t) Dim::Brightness] > 0.0f ? intent.dim[(size_t) Dim::Brightness] : 0.5f;
        const float energy = intent.dimWeight[(size_t) Dim::Energy] > 0.0f ? intent.dim[(size_t) Dim::Energy] : 0.5f;
        if (has (text, { "happy", "joyful", "cheerful", "feliz", "alegre", "uplifting", "sunny", "summer" }) || bright > 0.7f)
            scale = Scale::Major;
        if (has (text, { "dreamy", "floating", "magical", "dream", "sonador" }))
            scale = Scale::Lydian;
        if (has (text, { "mysterious", "exotic", "arabic", "spooky", "eerie", "misterioso" }))
            scale = Scale::Phrygian;
        if (has (text, { "jazzy", "soulful", "funky", "groovy" }))
            scale = Scale::Dorian;
        if (has (text, { "epic", "cinematic", "dramatic", "villain" }))
            scale = Scale::Minor;               // natural minor + a major V (harmonic minor made III+ chords)
        if (has (text, { "sad", "dark", "melancholic", "triste", "oscuro", "moody" }) && scale == Scale::Major)
            scale = Scale::Minor;
        (void) energy;
        // Genre-typical keys keep bass notes in a good register.
        switch (d.genre)
        {
            case Genre::Reggaeton: case Genre::Dembow: key = 6;  break;   // F#
            case Genre::Trap: case Genre::Drill:       key = 1;  break;   // C#
            case Genre::DeepHouse: case Genre::TechHouse: key = 5; break; // F
            case Genre::Trance: case Genre::ProgressiveHouse: case Genre::BigRoom: key = 9; break;
            case Genre::LiquidDnB: case Genre::NeuroDnB: key = 7; break;   // G
            default: key = scale == Scale::Major || scale == Scale::Lydian ? 0 : 9; break;
        }
    }
    d.key = key;
    d.scale = scale;

    const auto gv = genreVibe (d.genre);
    d.voicing = gv.voicing;
    d.rate = gv.rate;
    d.swing = gv.swing;
    d.bpmHint = gv.bpm;

    // Explicit requests win.
    if (has (text, { "arp", "arpeggio", "arpeggiated", "arpegio" }))  { d.patternStyle = has (text, { "down" }) ? 1 : (has (text, { "random" }) ? 3 : 0); }
    else if (has (text, { "stab", "stabs" }))                           d.patternStyle = 10;
    else if (has (text, { "gate", "gated" }))                           d.patternStyle = 6;
    else if (has (text, { "acid" }))                                   d.patternStyle = 14;
    else if (has (text, { "sustain", "sustained", "held chords", "pad", "pads", "drone" })) d.patternStyle = 18;
    else if (has (text, { "bassline", "bass" }))                       d.patternStyle = bassStyleFor (d.genre);
    else if (has (text, { "pattern", "groove", "sequence", "loop", "patron", "ritmo" }) || d.genre != Genre::Generic)
        d.patternStyle = gv.style;

    if (has (text, { "power", "powerchord" })) d.voicing = Voicing::Power;
    if (has (text, { "deep house chords", "minor 9", "min9", "m9" })) d.voicing = Voicing::DeepHouse;
    if (has (text, { "wide", "spread", "open" })) d.voicing = Voicing::Spread;
    if (has (text, { "simple", "triad", "triads" })) d.voicing = Voicing::Triad;

    // Progression for the chord track (4 chords, one per bar).
    d.progression = progressionFor (d.key, d.scale, d.genre, 4, seed);
    if (! d.keyFromText && has (text, { "epic", "cinematic", "dramatic", "villain" }))
        for (auto& c : d.progression)
            if (pcOf (c.root - d.key) == 7 && c.isMinor())
                c = slotChord (d.key, d.scale, kChromaticSlot + 2 * 7);    // the major V that pulls home
    const bool wantsTrack = has (text, { "progression", "chords", "chord", "acordes", "track", "song", "cancion" }) || d.patternStyle >= 0;
    d.source = has (text, { "progression", "chord track", "play by itself", "automatic", "automatico" }) ? 1 : 0;

    d.pattern = vibe::makeStyle (d.patternStyle >= 0 ? d.patternStyle : 0);
    d.pattern.numSlots = (int) d.progression.size();
    d.pattern.slotBeats = 4.0f;
    for (size_t i = 0; i < vibe::kMaxSlots; ++i)
        d.pattern.slots[i] = vibe::kEmptySlot;
    for (size_t i = 0; i < d.progression.size() && i < vibe::kMaxSlots; ++i)
        d.pattern.slots[i] = (int8_t) slotFor (d.progression[i], d.key, d.scale);   // exactly the chords named
    d.pattern.seed = seed;

    juce::StringArray chordNames;                          // named from what the track will play
    for (int i = 0; i < d.pattern.numSlots; ++i)
        chordNames.add (slotChord (d.key, d.scale, d.pattern.slots[(size_t) i]).nameIn (d.key, d.scale));
    d.summary << noteName (d.key) << " " << juce::String (scaleInfo (d.scale).name).toLowerCase();
    if (d.genre != Genre::Generic) d.summary << juce::String::fromUTF8 (" \xc2\xb7 ") << genreInfo()[(size_t) d.genre].display;
    if (wantsTrack || d.patternStyle >= 0) d.summary << juce::String::fromUTF8 (" \xc2\xb7 ") << chordNames.joinIntoString (" ");
    if (d.patternStyle >= 0) d.summary << juce::String::fromUTF8 (" \xc2\xb7 ") << spec (P::PatStyle).choices[d.patternStyle];
    if (d.bpmHint > 0) d.summary << juce::String::fromUTF8 (" \xc2\xb7 ~") << juce::String (d.bpmHint) << " BPM";
    return d;
}

} // namespace vf::theory
