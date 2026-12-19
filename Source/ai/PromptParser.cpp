#include "PromptParser.h"
#include "ArtistBlocklist.h"
#include "StyleCatalog.h"
#include "Vocabulary.h"
#include "../theory/Theory.h"
#include <cstring>

namespace vf::prompt
{

namespace
{
    constexpr int kMaxSounds = 4;

    void addUnique (std::vector<std::pair<int, float>>& list, int index, float w)
    {
        for (auto& [i, v] : list)
            if (i == index) { v += w; return; }
        list.push_back ({ index, w });
    }

    SoundIntent withRole (const SoundIntent& base, Role r)
    {
        SoundIntent s = base;
        s.role.fill (0.0f);
        s.role[(size_t) r] = 1.0f;
        s.hasRoleEvidence = true;
        s.roleConfidence = 0.9f;
        s.wantsKit = false;
        s.label = roleInfo()[(size_t) r].display;
        return s;
    }

    // Expands "drums" into kit pieces. A drum named on its own ("with a 909 kick") takes the kit's
    // place for that piece; when kit + named sounds exceed the limit, kit pieces go first
    // (kick and hats are kept longest).
    void expandKits (ParsedPrompt& out)
    {
        std::vector<int> explicitDrum ((size_t) kNumRoles, -1);
        int named = 0;
        for (int i = 0; i < (int) out.sounds.size(); ++i)
        {
            const auto& s = out.sounds[(size_t) i];
            if (s.wantsKit && ! isDrumRole (s.topRole())) continue;
            const auto r = s.topRole();
            const bool kitPiece = r == Role::Kick || r == Role::Snare || r == Role::Clap || r == Role::HiHat;
            if (kitPiece && explicitDrum[(size_t) r] < 0)
                explicitDrum[(size_t) r] = i;       // merges into the kit: not counted separately
            else
                ++named;
        }

        std::vector<bool> used (out.sounds.size(), false);
        std::vector<SoundIntent> expanded;
        for (int i = 0; i < (int) out.sounds.size(); ++i)
        {
            const auto& s = out.sounds[(size_t) i];
            if (s.wantsKit && ! isDrumRole (s.topRole()))
            {
                out.kit = true;
                // Pieces by priority, then emitted in the usual kit order.
                const int room = std::max (2, kMaxSounds - named);
                std::vector<Role> keep;
                for (auto r : { Role::Kick, Role::HiHat, Role::Snare, Role::Clap })
                    if (explicitDrum[(size_t) r] >= 0 || (int) keep.size() < room) keep.push_back (r);
                for (auto r : { Role::Kick, Role::Snare, Role::Clap, Role::HiHat })
                {
                    if (std::find (keep.begin(), keep.end(), r) == keep.end()) continue;
                    if (const int e = explicitDrum[(size_t) r]; e >= 0)
                    {
                        if (! used[(size_t) e]) { expanded.push_back (out.sounds[(size_t) e]); used[(size_t) e] = true; }
                    }
                    else
                        expanded.push_back (withRole (s, r));
                }
            }
            else if (! used[(size_t) i])
            {
                expanded.push_back (s);
                used[(size_t) i] = true;
            }
        }
        if (expanded.size() > (size_t) kMaxSounds)
            expanded.resize ((size_t) kMaxSounds);
        out.sounds = expanded;
        out.multi = out.sounds.size() > 1;
    }

    // Segments like "all dark", "everything wide" describe every sound.
    bool isGlobalSegment (const juce::String& part)
    {
        const auto words = juce::StringArray::fromTokens (part.toLowerCase(), " ", "");
        for (auto* w : { "all", "everything", "both", "todo", "todos", "todas", "ambos" })
            if (words.contains (w)) return true;
        return false;
    }
}

juce::StringArray segment (const juce::String& text)
{
    return segment (text, nullptr);
}

namespace
{
    // Names that contain separators, in the order they are joined (the artist blocklist joins them the same way).
    const std::vector<std::pair<const char*, const char*>>& protectedNames()
    {
        static const std::vector<std::pair<const char*, const char*>> protect {
            { "drum and bass", "dnb" }, { "drum & bass", "dnb" }, { "drum n bass", "dnb" }, { "drum 'n' bass", "dnb" },
            { "above and beyond", "above beyond" }, { "above & beyond", "above beyond" }, { "wisin y yandel", "wisin yandel" },
            { "r&b", "rnb" }, { "rhythm and blues", "rnb" }, { "boom bap", "boombap" }, { "hip hop", "hiphop" },
            { "&me", "andme" }, { "a&b", "above beyond" }, { "lo-fi", "lofi" }, { "drum&bass", "dnb" }
        };
        return protect;
    }
}

juce::String protectNames (const juce::String& lowerCaseText)
{
    auto t = lowerCaseText;
    for (const auto& [from, to] : protectedNames())
        t = t.replace (from, to);
    return t;
}

juce::StringArray segment (const juce::String& text, std::vector<bool>* afterWith)
{
    auto t = protectNames (" " + text.toLowerCase() + " ");

    for (auto* sep : { ",", ";", "+", "/", "|", "\n" })
        t = t.replace (sep, " \x01 ");
    // "with" / "con" describe the sound before them ("a bass with an acid squelch"); mark those parts (\x02).
    for (auto* word : { " along with ", " together with " })          // these mean "and"
        t = t.replace (word, " \x01 ");
    for (auto* word : { " with ", " con " })
        t = t.replace (word, " \x01\x02 ");
    for (auto* word : { " and ", " plus ", " y ", " & " })
        t = t.replace (word, " \x01 ");

    juce::StringArray raw, parts;
    raw.addTokens (t, "\x01", "");
    for (auto part : raw)
    {
        const bool marked = part.trimStart().startsWithChar ('\x02');
        part = part.removeCharacters ("\x02").trim();
        if (part.isEmpty()) continue;
        parts.add (part);
        if (afterWith != nullptr) afterWith->push_back (marked);
    }
    return parts;
}

void mergeInto (SoundIntent& a, const SoundIntent& b, float w)
{
    for (int g = 0; g < kNumGenres; ++g)
        a.genre[(size_t) g] += b.genre[(size_t) g] * w;
    a.hasGenreEvidence = a.hasGenreEvidence || b.hasGenreEvidence;
    a.genreConfidence = std::max (a.genreConfidence, b.genreConfidence);

    for (int d = 0; d < kNumDims; ++d)
    {
        const float wb = b.dimWeight[(size_t) d] * w;
        if (wb <= 0.0f)
            continue;
        const float wa = a.dimWeight[(size_t) d];
        a.dim[(size_t) d] = (a.dim[(size_t) d] * wa + b.dim[(size_t) d] * wb) / (wa + wb);
        a.dimWeight[(size_t) d] = std::min (1.0f, wa + wb);
        a.negated[(size_t) d] = a.negated[(size_t) d] || b.negated[(size_t) d];
    }
    for (int f = 0; f < kNumFlags; ++f)
        a.flag[(size_t) f] = std::max (a.flag[(size_t) f], b.flag[(size_t) f] * std::min (1.0f, w));
    for (const auto& [i, v] : b.moods)      addUnique (a.moods, i, v * w);
    for (const auto& [i, v] : b.references) addUnique (a.references, i, v * w);
    a.spanish = a.spanish || b.spanish;
    a.wantsKit = a.wantsKit || b.wantsKit;
    if (a.waveShape < 0) a.waveShape = b.waveShape;

    const bool roleEvidence = a.hasRoleEvidence;
    a.normalise();
    a.hasRoleEvidence = roleEvidence;
}

//==============================================================================
// ML-4: artist names (ArtistBlocklist.h).
namespace
{
    // Names are found in the text the vocabulary reads (protectNames, then Vocabulary::normalise), so every spelling it
    // understands is found too ("Above&Beyond", "Lo-Fi Girl"). Each character of that text remembers the characters of
    // the typed text it came from, so a name is replaced where it was typed.
    struct Ch { juce::juce_wchar c; int from, to; };
    constexpr juce::juce_wchar kBreak = 1;                     // a separator segment() splits on: no name spans one

    // Lower case, with the accents the vocabulary folds dropped (upper-case ones too, whatever the C library's locale).
    juce::juce_wchar fold (juce::juce_wchar c)
    {
        c = juce::CharacterFunctions::toLowerCase (c);
        switch (c)
        {
            case 0xe0: case 0xe1: case 0xe2: case 0xe3: case 0xe4: case 0xc0: case 0xc1: case 0xc2: case 0xc3: case 0xc4: return 'a';
            case 0xe8: case 0xe9: case 0xea: case 0xeb: case 0xc8: case 0xc9: case 0xca: case 0xcb:                       return 'e';
            case 0xec: case 0xed: case 0xee: case 0xef: case 0xcc: case 0xcd: case 0xce: case 0xcf:                       return 'i';
            case 0xf2: case 0xf3: case 0xf4: case 0xf5: case 0xf6: case 0xd2: case 0xd3: case 0xd4: case 0xd5: case 0xd6: return 'o';
            case 0xf9: case 0xfa: case 0xfb: case 0xfc: case 0xd9: case 0xda: case 0xdb: case 0xdc:                       return 'u';
            case 0xf1: case 0xd1:                                                                                          return 'n';
            case 0xe7: case 0xc7:                                                                                          return 'c';
            default:                                                                                                       return c;
        }
    }

    bool isApostrophe (juce::juce_wchar c) { return c == '\'' || c == '`' || c == 0x2018 || c == 0x2019; }
    bool breaksPrompt (juce::juce_wchar c) { return c == ',' || c == ';' || c == '+' || c == '/' || c == '|' || c == '\n'; }
    bool isSpace (juce::juce_wchar c)      { return juce::CharacterFunctions::isWhitespace (c) || breaksPrompt (c); }

    std::vector<juce::juce_wchar> charsOf (const juce::String& text)
    {
        std::vector<juce::juce_wchar> out;
        for (auto p = text.getCharPointer(); ! p.isEmpty();)
            out.push_back (p.getAndAdvance());
        return out;
    }

    juce::String stringOf (const std::vector<juce::juce_wchar>& chars, int start, int end)
    {
        juce::String s;
        for (int i = start; i < end; ++i)
            s += chars[(size_t) i];
        return s;
    }

    void replaceAll (std::vector<Ch>& s, const char* from, const char* to)
    {
        const size_t length = std::strlen (from);
        std::vector<Ch> out;
        out.reserve (s.size());
        for (size_t i = 0; i < s.size();)
        {
            bool match = i + length <= s.size();
            for (size_t k = 0; k < length && match; ++k)
                match = s[i + k].c == (juce::juce_wchar) (unsigned char) from[k];
            if (! match) { out.push_back (s[i++]); continue; }
            const int a = s[i].from, b = s[i + length - 1].to;
            for (const char* p = to; *p != 0; ++p)
                out.push_back ({ (juce::juce_wchar) (unsigned char) *p, a, b });
            i += length;
        }
        s = std::move (out);
    }

    std::vector<Ch> readable (const std::vector<juce::juce_wchar>& chars, bool protect)
    {
        std::vector<Ch> s;
        const int n = (int) chars.size();
        for (int i = 0; i < n; ++i)
        {
            const auto c = fold (chars[(size_t) i]);
            if (isApostrophe (c))
            {
                // Dropped, as the vocabulary does ("pi'erre"); a possessive "'s" goes with it ("skrillex's").
                const bool possessive = ! s.empty() && juce::CharacterFunctions::isLetterOrDigit (s.back().c)
                                     && i + 1 < n && fold (chars[(size_t) i + 1]) == 's'
                                     && (i + 2 >= n || ! juce::CharacterFunctions::isLetterOrDigit (fold (chars[(size_t) i + 2])));
                if (possessive)
                    s.back().to = ++i + 1;
                continue;
            }
            s.push_back ({ breaksPrompt (c) ? kBreak : c, i, i + 1 });
        }
        if (protect)
            for (const auto& [from, to] : protectedNames())
                replaceAll (s, from, to);
        replaceAll (s, "d&b", "dnb");
        replaceAll (s, "&", " and ");
        return s;
    }

    // A word of that text: [from, to) in the typed text; glued: nothing but punctuation since the word before ("a.v.b");
    // ampersand: the "and" a typed "&" reads as.
    struct Word { juce::String text; int from = 0, to = 0; bool glued = false, ampersand = false; };

    std::vector<Word> wordsOf (const std::vector<juce::juce_wchar>& chars, bool protect = true)
    {
        std::vector<Word> out;
        bool inWord = false;
        for (const auto& ch : readable (chars, protect))
        {
            if (juce::CharacterFunctions::isLetterOrDigit (ch.c))
            {
                if (! inWord)
                {
                    Word w { {}, ch.from, ch.to, false };
                    if (! out.empty() && out.back().text != juce::String::charToString (kBreak))
                    {
                        w.glued = true;
                        for (int i = out.back().to; i < ch.from && w.glued; ++i)
                            w.glued = ! isSpace (chars[(size_t) i]);
                    }
                    out.push_back (w);
                    inWord = true;
                }
                out.back().text += ch.c;
                out.back().from = std::min (out.back().from, ch.from);
                out.back().to = std::max (out.back().to, ch.to);
                continue;
            }
            inWord = false;
            if (ch.c == kBreak)
                out.push_back ({ juce::String::charToString (kBreak), ch.from, ch.to, false });
        }
        for (auto& w : out)
            w.ampersand = w.text == "and" && w.to == w.from + 1 && chars[(size_t) w.from] == '&';
        return out;
    }

    std::vector<juce::String> textOf (const std::vector<Word>& words)
    {
        std::vector<juce::String> t;
        for (const auto& w : words) t.push_back (w.text);
        return t;
    }

    // The blocked names as the vocabulary reads them, joined (protectNames) and not, longest first ("armin van buuren"
    // wins over "armin"). Left out: a form that is also a kept word ("&me" read as "and me"), and letters joined by "and"
    // ("a&b" read as "a and b", as in "osc A and B"; "A&B" is still found, joined). number: a word of it is a number.
    struct Listed { std::vector<juce::String> words; int index = 0; bool number = false; };

    bool lettersAndConnectors (const std::vector<juce::String>& words)
    {
        return std::all_of (words.begin(), words.end(), [] (const juce::String& w) { return w.length() <= 1 || w == "and" || w == "y"; });
    }

    // ML-6: a name's words as they may also be typed, neighbours joined into one word ("NinaKraviz", "Charlotte DeWitte",
    // "Paul Vandyk"): every way of joining, less the name as listed. A word of one letter or digit is never joined: it
    // makes other words ("move d" is "moved").
    std::vector<std::vector<juce::String>> joinedForms (const std::vector<juce::String>& words)
    {
        std::vector<std::vector<juce::String>> out;
        const int gaps = (int) words.size() - 1;
        for (int joins = 1; gaps > 0 && joins < (1 << gaps); ++joins)        // bit g set: words g and g + 1 are one word
        {
            std::vector<juce::String> form { words[0] };
            bool ok = true;
            for (int g = 0; g < gaps && ok; ++g)
            {
                const auto& next = words[(size_t) g + 1];
                if ((joins & (1 << g)) == 0) { form.push_back (next); continue; }
                ok = form.back().length() > 1 && next.length() > 1;
                form.back() += next;
            }
            if (ok) out.push_back (std::move (form));
        }
        return out;
    }

    const std::vector<Listed>& listed()
    {
        static const std::vector<Listed> list = []
        {
            std::vector<std::vector<juce::String>> kept;
            for (const auto* name : artists::kNotNames)
                for (const bool protect : { false, true })
                    kept.push_back (textOf (wordsOf (charsOf (juce::String::fromUTF8 (name)), protect)));
            std::vector<Listed> l;
            auto add = [&] (std::vector<juce::String> words, int k)
            {
                const bool known = std::any_of (l.begin(), l.end(), [&] (const Listed& o) { return o.words == words; });
                if (! words.empty() && ! known && std::find (kept.begin(), kept.end(), words) == kept.end()
                    && ! (words.size() > 1 && lettersAndConnectors (words)))
                {
                    const bool number = std::any_of (words.begin(), words.end(), [] (const juce::String& w) { return w.containsOnly ("0123456789"); });
                    l.push_back ({ std::move (words), k, number });
                }
            };
            for (int k = 0; k < artists::kNumBlocked; ++k)
                for (const bool protect : { false, true })
                    add (textOf (wordsOf (charsOf (juce::String::fromUTF8 (artists::kBlocked[k])), protect)), k);
            for (int k = 0; k < artists::kNumBlocked; ++k)                     // after every listed form: those win
                for (const bool protect : { false, true })
                    for (auto& form : joinedForms (textOf (wordsOf (charsOf (juce::String::fromUTF8 (artists::kBlocked[k])), protect))))
                        add (std::move (form), k);
            std::stable_sort (l.begin(), l.end(), [] (const Listed& a, const Listed& b) { return a.words.size() > b.words.size(); });
            return l;
        }();
        return list;
    }

    int singleWordName (const juce::String& word)
    {
        for (const auto& e : listed())
            if (e.words.size() == 1 && e.words[0] == word)
                return e.index;
        return -1;
    }

    // ML-6: the blocked name a word is a typo of: one edit (a letter added, dropped or changed) from a one-word form of 6
    // letters or more (joined forms too), the first letter kept, and not an ordinary word that close to a term
    // (Vocabulary::isNotTypo: "bonito", "laundry"; artists::kNotTypos: "fishes", "brecha"). Narrower than the
    // vocabulary's own typo tolerance (Vocabulary::fuzzyLookup also reads 5-letter names, and 2 edits from 12 letters).
    // -1 if none.
    int typoOf (const juce::String& word)
    {
        static const auto targets = []
        {
            std::vector<std::pair<std::string, int>> t;
            for (const auto& e : listed())
                if (e.words.size() == 1 && e.words[0].length() >= 6)
                    t.push_back ({ e.words[0].toStdString(), e.index });
            return t;
        }();
        if (word.length() < 5 || word.startsWith (artists::kTokenPrefix))
            return -1;
        const auto w = word.toStdString();
        if (Vocabulary::isNotTypo (w)
            || std::any_of (std::begin (artists::kNotTypos), std::end (artists::kNotTypos), [&] (const char* t) { return w == t; }))
            return -1;
        for (const auto& [form, index] : targets)
            if (form[0] == w[0] && Vocabulary::levenshtein (w, form, 1) == 1)
                return index;
        return -1;
    }

    // "and" and "y" inside a name are the same word ("Wisin & Yandel" is "wisin y yandel").
    bool sameWord (const juce::String& typed, const juce::String& listedWord, bool inside)
    {
        return typed == listedWord || (inside && (typed == "and" || typed == "y") && (listedWord == "and" || listedWord == "y"));
    }

    // How many typed words from words[i] listed form e spans (0: it is not there). A typed "&" may also sit between the
    // words of a name with a number ("Lane & 8", "808 & Mafia", ML-6); between ordinary words it joins two things ("sub &
    // focus", "black & coffee"), and so does a typed "and".
    int spanOf (const std::vector<Word>& words, int i, const Listed& e)
    {
        const int n = (int) words.size(), m = (int) e.words.size();
        int j = i;
        for (int k = 0; k < m; ++k, ++j)
        {
            const bool inside = k > 0 && k < m - 1;
            if (k > 0 && e.number && j < n && words[(size_t) j].ampersand
                && ! sameWord (words[(size_t) j].text, e.words[(size_t) k], inside))
                ++j;
            if (j >= n || ! sameWord (words[(size_t) j].text, e.words[(size_t) k], inside))
                return 0;
        }
        return j - i;
    }

    struct Found { int first = 0, count = 0, index = -1; };       // words [first, first + count) are blocked name index

    std::vector<Found> findNames (const std::vector<Word>& words)
    {
        std::vector<Found> out;
        const int n = (int) words.size();
        for (int i = 0; i < n;)
        {
            Found f { i, 0, -1 };
            for (const auto& e : listed())
                if (const int span = spanOf (words, i, e); span > 0) { f.count = span; f.index = e.index; break; }
            // A one-word name split by punctuation only ("a.v.b", "dead-mau5"); the vocabulary's own joins of spaced
            // words read the first word first, so spaced words are not joined here ("made on" is not "madeon").
            for (int m = std::min (3, n - i); m >= 2 && f.index < 0; --m)
            {
                juce::String joined = words[(size_t) i].text;
                bool glued = true;
                for (int k = 1; k < m; ++k)
                {
                    glued = glued && words[(size_t) (i + k)].glued;
                    joined += words[(size_t) (i + k)].text;
                }
                if (glued)
                    if (const int index = singleWordName (joined); index >= 0) { f.count = m; f.index = index; }
            }
            // The vocabulary's plural ("skrillexs").
            if (const auto& w = words[(size_t) i].text; f.index < 0 && w.length() > 3 && w.endsWithChar ('s'))
                if (const int index = singleWordName (w.dropLastCharacters (1)); index >= 0) { f.count = 1; f.index = index; }
            // A typo of a long name ("Avicci", "BorisBrejha").
            if (f.index < 0)
                if (const int index = typoOf (words[(size_t) i].text); index >= 0) { f.count = 1; f.index = index; }
            // "Mk II" is a gear version, not the artist (isGearVersion).
            if (f.index >= 0 && i + f.count < n
                && isGearVersion (juce::String::fromUTF8 (artists::kBlocked[f.index]), words[(size_t) (i + f.count)].text))
                f.index = -1;

            if (f.index >= 0) { out.push_back (f); i += f.count; }
            else ++i;
        }
        return out;
    }

    // text with each blocked name found replaced by with (its index).
    juce::String replaceNames (const juce::String& text, const std::function<juce::String (int)>& with)
    {
        const auto chars = charsOf (text);
        const auto words = wordsOf (chars);
        const auto found = findNames (words);
        if (found.empty())
            return text;
        juce::String out;
        int pos = 0;
        for (const auto& f : found)
        {
            const int start = words[(size_t) f.first].from, end = words[(size_t) (f.first + f.count - 1)].to;
            out << stringOf (chars, pos, start) << with (f.index);
            pos = end;
        }
        return out + stringOf (chars, pos, (int) chars.size());
    }

    // The style blocked name k belongs to, in lower case ("" if no style lists it): the catalog entry whose alias it is,
    // which the vocabulary also gives its token to (Vocabulary::index).
    juce::String styleName (int k)
    {
        const auto name = Vocabulary::normalise (juce::String::fromUTF8 (artists::kBlocked[k]));
        for (const auto& r : StyleCatalog::get().references())
            for (const auto& a : r.aliases)
                if (Vocabulary::normalise (a) == name)
                    return r.display.toLowerCase();
        return {};
    }

    // Tokens (artistToken) back to style names.
    juce::String restyleTokens (const juce::String& text)
    {
        const juce::String prefix (artists::kTokenPrefix);
        if (! text.contains (prefix))
            return text;
        juce::String out, rest = text;
        for (int at = rest.indexOf (prefix); at >= 0; at = rest.indexOf (prefix))
        {
            out << rest.substring (0, at);
            int end = at + prefix.length(), k = 0, digits = 0;
            for (; end < rest.length() && digits < 4 && juce::CharacterFunctions::isDigit (rest[end]); ++end, ++digits)
                k = k * 10 + (int) (rest[end] - '0');
            if (digits > 0 && k < artists::kNumBlocked) out << styleName (k);
            else if (digits == 0)                       out << prefix;
            rest = rest.substring (end);
        }
        return out + rest;
    }
}

juce::String artistToken (int k)
{
    return artists::kTokenPrefix + juce::String (k);
}

bool isGearVersion (const juce::String& word, const juce::String& next)
{
    if (word != "mk")
        return false;
    for (const char* numeral : { "ii", "iii", "iv", "vi", "vii", "viii", "ix" })
        if (next == numeral)
            return true;
    return false;
}

juce::String findArtist (const juce::String& text)
{
    const auto found = findNames (wordsOf (charsOf (text)));
    return found.empty() ? juce::String() : juce::String::fromUTF8 (artists::kBlocked[found.front().index]);
}

juce::String markArtists (const juce::String& text)
{
    return replaceNames (text, [] (int k) { return " " + artistToken (k) + " "; });
}

juce::String withoutArtists (const juce::String& text)
{
    const auto out = replaceNames (restyleTokens (text), [] (int k) { return styleName (k); });
    if (out == text)
        return text;
    // A dropped name or a token's spaces leave gaps.
    auto tidy = out;
    while (tidy.contains ("  "))
        tidy = tidy.replace ("  ", " ");
    return tidy.trim();
}

namespace
{
    bool bassKind (Role r)
    {
        return r == Role::Bass || r == Role::Sub808 || r == Role::Reese || r == Role::AcidBass || r == Role::Growl
            || r == Role::Rumble || r == Role::OrganBass || r == Role::LogDrum;
    }
    bool sameKind (Role a, Role b) { return a == b || (bassKind (a) && bassKind (b)); }

    // Key, scale and tempo (GEN-06). A sound prompt reads a key only with a clear cue, because a key here changes
    // VIBE's key: "in / en / key (of) / tonalidad" before the note, a capital or compact note ("A minor", "Am",
    // "F#m"), or an accidental ("f# minor", "bb minor"). A lowercase "a", "la" or "do" alone is a word, not a key
    // ("a dorian pad", "do minor tweaks", "con la mayor pegada"). A note without a mode keeps VIBE's scale.
    const juce::StringArray& modeWords()
    {
        static const juce::StringArray m { "minor", "major", "menor", "mayor", "dorian", "phrygian", "mixolydian", "lydian",
                                           "harmonic", "pentatonic", "min", "maj", "m" };
        return m;
    }

    bool isNoteWord (const juce::String& w, bool& spelled)   // "f", "f#", "bb", "fa", "fa#", "sol" (lowercase)
    {
        spelled = false;
        for (const char* sol : { "do", "re", "mi", "fa", "sol", "la", "si" })
        {
            const juce::String n (sol);
            if (w == n || w == n + "#" || w == n + "b") { spelled = true; return true; }
        }
        return w.length() >= 1 && w.length() <= 2 && juce::String ("abcdefg").containsChar (w[0])
               && (w.length() == 1 || w[1] == '#' || w[1] == 'b');
    }

    void readMusic (const juce::String& text, ParsedPrompt& out)
    {
        const auto original = juce::StringArray::fromTokens (text.replace (",", " ").replace (".", " "), " ", "");
        juce::StringArray words;
        for (const auto& w : original) words.add (w.toLowerCase());
        for (int i = 0; i < words.size() && out.key < 0; ++i)
        {
            auto w = words[i];
            bool compactMode = false;                                   // "am", "f#m", "cmin", "ebmaj"
            for (const char* suffix : { "maj", "min", "m" })
                if (w.length() > (int) std::strlen (suffix) && w.endsWith (suffix))
                {
                    bool spelledCompact = false;
                    if (isNoteWord (w.dropLastCharacters ((int) std::strlen (suffix)), spelledCompact) && ! spelledCompact)
                    {
                        compactMode = true;
                        break;
                    }
                }
            bool spelled = false;
            if (! compactMode && ! isNoteWord (w, spelled)) continue;

            const auto prev = i > 0 ? words[i - 1] : juce::String();
            const auto prev2 = i > 1 ? words[i - 2] : juce::String();
            const bool cue = prev == "in" || prev == "en" || prev == "key" || (prev == "of" && prev2 == "key")
                          || prev == "tonalidad" || prev == "tono" || (prev == "de" && (prev2 == "tonalidad" || prev2 == "tono"));
            const auto& raw = original[i];
            const bool capital = juce::CharacterFunctions::isUpperCase (raw[0]);
            const bool accidental = w.length() >= 2 && (w[1] == '#' || (w[1] == 'b' && ! spelled)) && ! compactMode;
            // The mode word after the note, past a spelled accidental ("fa sostenido menor", "e flat minor").
            int m = i + 1;
            if (m < words.size() && (words[m] == "sharp" || words[m] == "flat" || words[m] == "sostenido" || words[m] == "bemol")) ++m;
            const bool next = m < words.size() && modeWords().contains (words[m]);
            const bool trusted = cue || (compactMode && (capital || raw.containsChar ('#')))
                              || (capital && ! spelled && (next || w.length() == 2)) || (accidental && next);
            if (! trusted) continue;

            int key = -1;
            auto scale = theory::Scale::Minor;
            // parseKey reads from the cue word on, in the original case ("in F", "Am").
            if (! theory::parseKey (original.joinIntoString (" ", std::max (0, i - 2)), key, scale)) continue;
            out.key = juce::jlimit (0, 11, key);
            out.scale = (next || compactMode) ? (int) scale : -1;       // a bare note keeps VIBE's scale
        }

        for (int i = 0; i < words.size() && out.bpm == 0; ++i)
        {
            const auto& w = words[i];
            int n = 0;
            const auto number = w.dropLastCharacters (3).trimCharactersAtEnd ("-");   // "95bpm", "124-bpm"
            if (w.endsWith ("bpm") && number.isNotEmpty() && number.containsOnly ("0123456789"))
                n = number.getIntValue();
            else if (w == "bpm")
            {
                if (i > 0 && words[i - 1].containsOnly ("0123456789")) n = words[i - 1].getIntValue();
                else if (i + 1 < words.size() && words[i + 1].containsOnly ("0123456789")) n = words[i + 1].getIntValue();
            }
            if (n >= 60 && n <= 200)
                out.bpm = n;
        }
    }
}

ParsedPrompt parse (const juce::String& typed, bool hasCurrentSound)
{
    // ML-4 (D1): a listed artist name goes no further than this; its style goes on as a token.
    const auto text = markArtists (typed);
    const auto& vocab = Vocabulary::get();
    ParsedPrompt out;
    readMusic (typed, out);                             // key and tempo only, as typed ("Move D minor" is still D minor)

    const auto whole = vocab.parse (text, hasCurrentSound);
    if (whole.kind == SoundIntent::Kind::Tweak)
    {
        out.tweak = true;
        out.sounds.push_back (whole);
        return out;
    }

    // Parse each segment; segments that name a role / kit start a new sound, the rest attach.
    std::vector<bool> afterWith;
    const auto parts = segment (text, &afterWith);
    std::vector<SoundIntent> sounds;
    SoundIntent pending;
    bool hasPending = false;

    // Global context: the words before the first sound ("dark techno" in "dark techno bass, pad and
    // lead") and "all ..." segments. Artist references are never shared: they belong to their sound.
    SoundIntent global;
    bool hasGlobal = false;
    {
        const auto first = juce::StringArray::fromTokens (parts.isEmpty() ? juce::String() : parts[0], " ", "");
        for (int n = first.size() - 1; n >= 1 && ! hasGlobal; --n)
        {
            auto p = vocab.parse (first.joinIntoString (" ", 0, n), false);
            if (! p.hasRoleEvidence && ! p.wantsKit)
            {
                if (p.references.empty()) { global = p; hasGlobal = true; }
                break;
            }
        }
    }

    for (int pi = 0; pi < parts.size(); ++pi)
    {
        const auto& part = parts[pi];
        auto s = vocab.parse (part, false);
        s.segmentText = withoutArtists (part);          // the judge reads it: style names, not tokens
        bool startsSound = s.hasRoleEvidence || s.wantsKit;

        // "... bass with acid squelch", "bass with sub": a "with" part naming the same kind of sound describes the
        // sound before it ("808 with a pad" still makes two).
        if (startsSound && afterWith[(size_t) pi] && ! sounds.empty() && ! s.wantsKit
            && sounds.back().hasRoleEvidence && ! sounds.back().wantsKit       // a kit has no role (topRole would read Bass)
            && sameKind (sounds.back().topRole(), s.topRole()))
        {
            mergeInto (sounds.back(), s);
            continue;
        }

        if (! startsSound && isGlobalSegment (part) && s.references.empty())
        {
            if (hasGlobal) mergeInto (global, s); else { global = s; hasGlobal = true; }
            continue;
        }

        if (startsSound)
        {
            if (hasPending) { mergeInto (s, pending); hasPending = false; }
            sounds.push_back (s);
        }
        else if (! sounds.empty())
            mergeInto (sounds.back(), s);
        else if (hasPending)
            mergeInto (pending, s);
        else
        {
            pending = s;
            hasPending = true;
        }
    }

    if (sounds.empty())
    {
        auto s = whole;
        s.segmentText = withoutArtists (text);
        s.label = roleInfo()[(size_t) s.topRole()].display;
        out.sounds.push_back (s);
        expandKits (out);
        return out;
    }

    if (hasPending)
        mergeInto (sounds.back(), pending);

    // Shared context: only the global part (see above) reaches the other sounds.
    for (auto& s : sounds)
    {
        if (hasGlobal && sounds.size() > 1)
        {
            if (! s.hasGenreEvidence && global.hasGenreEvidence)
            {
                s.genre = global.genre;
                s.hasGenreEvidence = true;
                s.genreConfidence = 0.7f;
            }
            if (s.moods.empty())
                for (const auto& [i, v] : global.moods) s.moods.push_back ({ i, v * 0.7f });
            for (int d = 0; d < kNumDims; ++d)
                if (s.dimWeight[(size_t) d] <= 0.0f && global.dimWeight[(size_t) d] > 0.0f)
                {
                    s.dim[(size_t) d] = global.dim[(size_t) d];
                    s.dimWeight[(size_t) d] = global.dimWeight[(size_t) d] * 0.7f;
                    s.negated[(size_t) d] = global.negated[(size_t) d];
                }
        }
        s.label = roleInfo()[(size_t) s.topRole()].display;
    }

    out.sounds = sounds;
    out.multi = sounds.size() > 1;

    expandKits (out);
    return out;
}

} // namespace vf::prompt
