#pragma once

#include "SoundIntent.h"
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace vf
{

// Offline natural-language parser: keywords, phrases, typos, negation, intensity, tweaks.
// Runs entirely on this Mac.
class Vocabulary
{
public:
    static const Vocabulary& get();

    // hasCurrentSound: a patch exists, so comparative phrasing ("darker", "more reverb") is a tweak.
    SoundIntent parse (const juce::String& text, bool hasCurrentSound = false) const;

    static juce::String normalise (const juce::String& text);   // lowercase, accents folded, punctuation removed
    static int levenshtein (const std::string& a, const std::string& b, int maxDistance);
    // A dictionary word one edit from a term (Resources/notypo.txt): never read as a typo of one. Needs no Vocabulary, so
    // the artist blocklist can ask while the vocabulary is being built (ML-6).
    static bool isNotTypo (const std::string& normalisedWord);

    int numEntries() const { return (int) entries.size(); }
    // Terms that can be matched with typos (names, genres, roles, multi-word terms).
    std::vector<std::string> fuzzyTermList() const;

    struct Entry
    {
        std::vector<std::string> terms;
        std::vector<std::pair<Role, float>> roles;
        std::vector<std::pair<Genre, float>> genres;
        struct DimTarget { Dim dim; float value; float weight; };
        std::vector<DimTarget> dims;
        std::vector<std::pair<Flag, float>> flags;
        int comparativeDim = -1;          // "darker" -> Brightness
        float comparativeDirection = 0.0f;
        bool spanish = false;
        int moodIndex = -1;               // StyleCatalog mood / imagery
        int refIndex = -1;                // StyleCatalog artist / classic sound
        bool soundName = false;           // a classic sound's name ("moog bass"): its role words count
        bool kit = false;                 // "drums", "drum kit"
        bool weakKit = false;             // "beat": a kit only when no melodic role is named
        int refRole = -1;                 // reference default role (applies when no role is named)
        int shape = -1;                   // waveform shape word

        Entry& role (Role r, float w = 1.0f)             { roles.push_back ({ r, w }); return *this; }
        Entry& genre (Genre g, float w = 1.0f)           { genres.push_back ({ g, w }); return *this; }
        Entry& dim (Dim d, float v, float w = 1.0f)      { dims.push_back ({ d, v, w }); return *this; }
        Entry& flag (Flag f, float p = 1.0f)             { flags.push_back ({ f, p }); return *this; }
        Entry& comparative (Dim d, float direction)      { comparativeDim = (int) d; comparativeDirection = direction; return *this; }
        Entry& es()                                      { spanish = true; return *this; }
        Entry& drumKit()                                 { kit = true; return *this; }
        Entry& weakDrumKit()                             { weakKit = true; return *this; }
        Entry& waveShape (int s)                         { shape = s; return *this; }
    };

private:
    Vocabulary();
    Entry& add (std::initializer_list<const char*> terms);
    void build();
    void addCatalog();
    void index();
    const std::vector<int>* fuzzyLookup (const std::string& phrase, int words) const;

    std::vector<Entry> entries;
    std::unordered_map<std::string, std::vector<int>> lookup;   // normalised term -> entries
    std::vector<std::string> singleWords;                       // for fuzzy matching
    std::vector<std::pair<std::string, int>> fuzzyTerms;        // term, word count (names only)
    std::unordered_set<std::string> spanishTerms;               // Spanish-only words
    int maxPhraseWords = 1;
};

} // namespace vf
