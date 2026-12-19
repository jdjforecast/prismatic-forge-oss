#pragma once

#include "SoundIntent.h"

namespace vf
{

// A prompt can ask for one sound ("dark rolling techno bass"), several sounds
// ("deadmau5 bass, funk tribu pluck, armin van buuren pads"), a blend ("a bass like deadmau5 meets
// Funk Tribu") or a drum kit ("cold drums"). The parser returns one SoundIntent per requested sound.
struct ParsedPrompt
{
    std::vector<SoundIntent> sounds;   // 1..4
    bool multi = false;                // different sounds were requested
    bool kit = false;                  // expanded from "drums"
    bool tweak = false;                // "make it darker" (applies to the current sound)
    int key = -1;                      // pitch class named in the prompt ("in F# minor", "en la menor"); -1 = none
    int scale = -1;                    // theory::Scale named with it; -1 = none (a bare note keeps VIBE's scale)
    int bpm = 0;                       // "95 bpm" - shown only: the host owns the tempo
};

namespace prompt
{
    // Listed artist names are swapped for their style before anything reads the text (markArtists, ML-4).
    ParsedPrompt parse (const juce::String& text, bool hasCurrentSound);

    // Splits on , ; + / | and the words and / with / plus / y / con, protecting names that contain
    // them ("drum and bass", "above and beyond", ...).
    juce::StringArray segment (const juce::String& text);
    // Joins the names segment() must not split ("boom bap" -> "boombap", "hip hop" -> "hiphop", "drum and bass" -> "dnb");
    // the vocabulary indexes catalog aliases both ways (lower-case text).
    juce::String protectNames (const juce::String& lowerCaseText);
    // The same, also telling which parts followed "with" / "con" (they describe the sound before them).
    juce::StringArray segment (const juce::String& text, std::vector<bool>* afterWith);

    // Combines b into a (genres, dimensions, flags, moods, references).
    void mergeInto (SoundIntent& a, const SoundIntent& b, float weightOfB = 1.0f);

    // ML-4 (D1): the listed artist names (ai/ArtistBlocklist.h) never reach the generator, sound names or the UI. They
    // are found as whole words in the text the vocabulary reads (protectNames, then Vocabulary::normalise), so in any
    // case and punctuation ("Deadmau5!", "dead-mau5", "a.v.b", "Mr. Fingers", "Above&Beyond", "Lo-Fi Girl",
    // "skrillex's", the vocabulary's plural), never across a separator segment() splits on (, ; + / | new line).
    // ML-6: also with a name's words joined ("NinaKraviz", "Charlotte DeWitte"), a typed "&" inside a name with a number
    // ("Lane & 8"), and one edit from a name of 6 letters or more ("Avicci"); "mk" before a roman numeral is gear
    // (isGearVersion).
    // The first listed name in text, as listed ("" if none).
    juce::String findArtist (const juce::String& text);
    // What parse() reads: each listed name swapped for its style's token (artistToken), so the style still comes through
    // ("deadmau5 bass" is a Pumping Electro Progressive bass) and the name goes no further. Text without one is unchanged.
    juce::String markArtists (const juce::String& text);
    // For text shown, stored or sent to the judge: each listed name (or token) swapped for its style's name in lower case
    // ("deadmau5-style bass" -> "pumping electro progressive-style bass"); dropped if no style lists it.
    juce::String withoutArtists (const juce::String& text);
    // The single word markArtists puts in place of blocked name k: the vocabulary reads it as that name's style.
    juce::String artistToken (int k);
    // ML-6: "mk" before a roman numeral from II to IX is a gear version ("Rhodes Mk II", "Mk-IV"), never the artist MK:
    // markArtists leaves it as typed and the vocabulary does not read it as his style. A single letter or a digit after
    // "MK" still names him ("MK I think", "MK x Dom Dolla", "MK 2 step"). Both words in lower case.
    bool isGearVersion (const juce::String& word, const juce::String& next);
}

} // namespace vf
