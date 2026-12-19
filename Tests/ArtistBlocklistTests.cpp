// ML-4 (D1): the artist blocklist in the prompt parser (Source/ai/ArtistBlocklist.h). A listed name never reaches the
// generator, a sound's name, summary or the judge's text, or the UI; its style still comes through.
#include <juce_core/juce_core.h>
#include "ai/AiService.h"
#include "ai/ArtistBlocklist.h"
#include "ai/PatchGenerator.h"
#include "ai/PromptMatch.h"
#include "ai/PromptParser.h"
#include "ai/StyleCatalog.h"
#include "ai/Vocabulary.h"
#include "presets/PresetManager.h"

using namespace vf;

namespace
{
    juce::String listedName (int k) { return juce::String::fromUTF8 (artists::kBlocked[k]); }

    bool hasRef (const SoundIntent& s, int ref)
    {
        for (auto [i, w] : s.references)
            if (i == ref && w > 0.0f) return true;
        return false;
    }

    // The catalog entry an alias belongs to (-1 if none), compared as the vocabulary compares them.
    int referenceOf (const juce::String& alias)
    {
        const auto& refs = StyleCatalog::get().references();
        const auto n = Vocabulary::normalise (alias);
        for (int i = 0; i < (int) refs.size(); ++i)
            for (const auto& a : refs[(size_t) i].aliases)
                if (Vocabulary::normalise (a) == n) return i;
        return -1;
    }

    juce::String titleCase (const juce::String& s)
    {
        auto words = juce::StringArray::fromTokens (s, " ", "");
        for (auto& w : words)
            w = w.substring (0, 1).toUpperCase() + w.substring (1);
        return words.joinIntoString (" ");
    }

    // A name as people type it: as listed, in capitals, in title case, between punctuation, possessive, hyphenated, dotted.
    juce::StringArray spellings (const juce::String& name)
    {
        juce::StringArray s { name, name.toUpperCase(), titleCase (name), "(" + name + "),", "\"" + titleCase (name) + "\"!",
                              name + "'s", titleCase (name) + juce::String::fromUTF8 ("\xe2\x80\x99s") };
        if (name.containsChar (' '))
        {
            s.add (name.replace (" ", "-"));
            s.add (titleCase (name).replace (" ", ". "));
        }
        return s;
    }

    // A check that does not use the blocklist's own matcher: the listed names as the vocabulary normalises them (joined
    // by protectNames and not; less a form a kept word shares: "&me" reads "and me"), searched as whole words.
    const juce::StringArray& normalisedNames()
    {
        static const juce::StringArray forms = []
        {
            juce::StringArray kept, f;
            for (const auto* n : artists::kNotNames) kept.add (Vocabulary::normalise (juce::String::fromUTF8 (n)));
            for (const auto* n : artists::kBlocked)
            {
                const auto raw = juce::String::fromUTF8 (n);
                for (const auto& form : { Vocabulary::normalise (raw), Vocabulary::normalise (prompt::protectNames (" " + raw.toLowerCase() + " ")) })
                {
                    const auto words = juce::StringArray::fromTokens (form, " ", "");
                    const bool letters = words.size() > 1 && std::all_of (words.begin(), words.end(), [] (const juce::String& w)
                                                                          { return w.length() <= 1 || w == "and" || w == "y"; });
                    if (form.isNotEmpty() && ! kept.contains (form) && ! letters) f.addIfNotAlreadyThere (form);   // "a and b": ordinary
                }
            }
            return f;
        }();
        return forms;
    }

    juce::String normalisedName (const juce::String& text)
    {
        for (const auto& t : { Vocabulary::normalise (text), Vocabulary::normalise (prompt::protectNames (" " + text.toLowerCase() + " ")) })
            for (const auto& f : normalisedNames())
                if ((" " + t + " ").contains (" " + f + " ")) return f;
        return {};
    }

    // What a text must never hold: a listed name (by the blocklist's matcher or the check above) or a parser token.
    juce::String leak (const juce::String& text)
    {
        if (text.containsIgnoreCase (artists::kTokenPrefix)) return "token in \"" + text + "\"";
        if (const auto name = prompt::findArtist (text); name.isNotEmpty()) return name + " in \"" + text + "\"";
        if (const auto name = normalisedName (text); name.isNotEmpty()) return name + " (normalised) in \"" + text + "\"";
        return {};
    }

    // The vocabulary reads a name and its token alike (references, genres, dimensions, flags), as a prompt segment holds
    // them (protectNames): the token finds a genre or a classic sound naming the artist too ("anyma" in Melodic Techno).
    // Sound types inside a name are not compared.
    juce::String readsAlike (const juce::String& name)
    {
        const auto& vocab = Vocabulary::get();
        const auto a = vocab.parse (prompt::protectNames (" " + name.toLowerCase() + " ")), b = vocab.parse (prompt::markArtists (name));
        auto refs = [] (const SoundIntent& s) { std::vector<int> r; for (auto [i, w] : s.references) if (w > 0.0f) r.push_back (i); std::sort (r.begin(), r.end()); return r; };
        if (refs (a) != refs (b)) return "references";
        for (int g = 0; g < kNumGenres; ++g)
            if (std::abs (a.genre[(size_t) g] - b.genre[(size_t) g]) > 1.0e-4f)
                return juce::String ("genre ") + genreInfo()[(size_t) g].display + " " + juce::String (a.genre[(size_t) g], 3) + " vs " + juce::String (b.genre[(size_t) g], 3);
        for (int d = 0; d < kNumDims; ++d)
            if (std::abs (a.dimWeight[(size_t) d] - b.dimWeight[(size_t) d]) > 1.0e-4f
                || (a.dimWeight[(size_t) d] > 0.0f && std::abs (a.dim[(size_t) d] - b.dim[(size_t) d]) > 1.0e-4f)) return "dimension " + juce::String (d);
        for (int f = 0; f < kNumFlags; ++f)
            if (std::abs (a.flag[(size_t) f] - b.flag[(size_t) f]) > 1.0e-4f) return "flag " + juce::String (f);
        return {};
    }
}

class ArtistBlocklistTests final : public juce::UnitTest
{
public:
    ArtistBlocklistTests() : juce::UnitTest ("Artist blocklist", "ML-4") {}

    void runTest() override
    {
        const auto& catalog = StyleCatalog::get();

        beginTest ("the blocklist is the style catalog's artist names: every other alias is a style name or listed as not a name (ML-4)");
        {
            juce::StringArray blocked, notNames;
            for (const auto* n : artists::kBlocked)   blocked.add (Vocabulary::normalise (juce::String::fromUTF8 (n)));
            for (const auto* n : artists::kNotNames) notNames.add (Vocabulary::normalise (juce::String::fromUTF8 (n)));
            expectEquals (artists::kNumBlocked, 248);
            juce::StringArray listedAsTyped;
            for (const auto* n : artists::kBlocked)
            {
                expect (! listedAsTyped.contains (juce::String::fromUTF8 (n)), juce::String ("listed twice: ") + n);
                listedAsTyped.add (juce::String::fromUTF8 (n));
            }
            for (const auto* n : artists::kNotNames)        // ("and me" and "&me" normalise alike, but only "&me" is found)
                expect (prompt::findArtist (juce::String::fromUTF8 (n)).isEmpty(), juce::String ("found although not a name: ") + n);

            int aliases = 0, styleNames = 0;
            for (const auto& r : catalog.references())
                if (r.kind == "artist")
                    for (const auto& a : r.aliases)
                    {
                        ++aliases;
                        const auto n = Vocabulary::normalise (a);
                        if (n == Vocabulary::normalise (r.display)) { ++styleNames; continue; }
                        expect (blocked.contains (n) || notNames.contains (n),
                                r.key + "'s alias \"" + a + "\" is in neither list (ArtistBlocklist.h)");
                    }
            logMessage ("artist aliases " + juce::String (aliases) + ", style names " + juce::String (styleNames));
            expectEquals (aliases, 369);
            expectEquals (styleNames, 96);

            // Every listed name and every kept word is an artist alias: a name finds its style; nothing is listed stale.
            for (const auto& list : { std::make_pair (artists::kBlocked, artists::kNumBlocked),
                                      std::make_pair (artists::kNotNames, (int) std::size (artists::kNotNames)) })
                for (int k = 0; k < list.second; ++k)
                {
                    const auto name = juce::String::fromUTF8 (list.first[k]);
                    const int ref = referenceOf (name);
                    expect (ref >= 0 && catalog.references()[(size_t) ref].kind == "artist", "not an artist alias: " + name);
                }

            // Our own names never contain one: styles, moods, sound types, genres, factory prompts.
            for (const auto& r : catalog.references()) expect (leak (r.display).isEmpty(), "style " + leak (r.display));
            for (const auto& m : catalog.moods())
                for (const auto& t : { m.display, m.description }) expect (leak (t).isEmpty(), "mood " + leak (t));
            for (const auto& list : { std::vector<NamedItem> (roleInfo().begin(), roleInfo().end()),
                                      std::vector<NamedItem> (genreInfo().begin(), genreInfo().end()) })
                for (const auto& i : list)
                    for (const auto* t : { i.display, i.description }) expect (leak (t).isEmpty(), "sound type or genre " + leak (t));
            for (const auto& [text, category] : presets::factoryPrompts())
                expect (leak (text).isEmpty(), "factory prompt " + leak (text));

            // Tokens are never typo targets.
            for (const auto& t : Vocabulary::get().fuzzyTermList())
                expect (juce::String (t).startsWith (artists::kTokenPrefix) == false, "typo target " + juce::String (t));
        }

        beginTest ("ordinary style words keep their text, so they parse as before (ML-4)");
        {
            juce::StringArray ordinary { "acid techno bass", "uplifting trance pad", "lo-fi keys", "lofi warm rhodes", "deep house stab",
                                         "drum and bass reese", "drum & bass reese", "hip hop keys", "boom bap drums", "r&b keys",
                                         "dark rolling techno bass with acid squelch", "dreamy reggaeton pluck", "a pad with dimension",
                                         "a lead that moved me", "pad and me", "a pad & me", "make me a pad and a bass", "metronome click",
                                         "marshmallow pad", "justified lead", "a 909 kick plus an 808", "trap 808 slide",
                                         "dark acid techno bass in F# minor, 130 bpm", "make it darker", "too bright", "more reverb",
                                         // a name never spans a separator; spaced words are not joined (review I1, M1)
                                         "groovy pad that makes you move, D minor, 122 bpm", "dub bass for a big sound system, F minor, 140 bpm",
                                         "deep rolling bass with sub, focus on the low end", "drum code techno kick", "a lead made on a juno",
                                         "balance osc a and b", "detune osc a & b" };
            for (const auto& [text, category] : presets::factoryPrompts()) ordinary.add (text);
            for (const auto* n : artists::kNotNames)                       ordinary.add (juce::String::fromUTF8 (n) + " pad");
            for (const auto& r : catalog.references())                     ordinary.add (r.display.toLowerCase() + " bass");
            for (const auto& m : catalog.moods())                          ordinary.add (m.display + " pad");
            for (const auto& i : genreInfo())                              ordinary.add (juce::String (i.display) + " lead");
            for (const auto& t : ordinary)
            {
                // markArtists returning the text itself means parse() reads it exactly as it did before ML-4.
                expect (prompt::markArtists (t) == t, "changed: \"" + t + "\" -> \"" + prompt::markArtists (t) + "\"");
                expect (prompt::withoutArtists (t) == t, "changed for display: \"" + t + "\"");
                expect (prompt::findArtist (t).isEmpty(), "\"" + t + "\" names " + prompt::findArtist (t));
            }
            logMessage ("ordinary prompts checked: " + juce::String (ordinary.size()));

            // And they still mean what they meant.
            auto first = [] (const char* text) { return prompt::parse (text, false).sounds.front(); };
            expect (first ("acid techno bass").flag[(size_t) Flag::AcidResonance] > 0.0f, "acid");
            expect (first ("acid techno bass").topGenre() == Genre::AcidTechno, "acid techno");
            expect (first ("uplifting trance pad").topGenre() == Genre::Trance && first ("uplifting trance pad").topRole() == Role::Pad, "trance pad");
            expect (first ("lo-fi keys").topGenre() == Genre::LoFi && first ("lo-fi keys").topRole() == Role::Keys, "lo-fi keys");
            expect (first ("afrobeats bright pluck").topGenre() == Genre::Afrobeats, "afrobeats");
            const auto keyed = prompt::parse ("dark acid techno bass in F# minor, 130 bpm", false);
            expect (keyed.key == 6 && keyed.bpm == 130, "F# minor 130");
            const auto moving = prompt::parse ("groovy pad that makes you move, D minor, 122 bpm", false);
            expect (moving.key == 2 && moving.bpm == 122 && moving.sounds.front().references.empty(), "move, D minor");
            const auto system = prompt::parse ("dub bass for a big sound system, F minor, 140 bpm", false);
            expect (system.key == 5 && system.bpm == 140, "system, F minor");   // (its text is unchanged: main's parse, style included)
            expect (first ("deep rolling bass with sub, focus on the low end").references.empty(), "sub, focus");
            expect (first ("drum code techno kick").topRole() == Role::Kick,
                    "drum code: " + juce::String (roleInfo()[(size_t) first ("drum code techno kick").topRole()].display));
        }

        // One test per listed name.
        for (int k = 0; k < artists::kNumBlocked; ++k)
        {
            const auto name = listedName (k);
            beginTest ("blocked: " + name);

            const int ref = referenceOf (name);
            expect (ref >= 0, name + " has no style");
            const auto alike = readsAlike (name);
            expect (alike.isEmpty(), name + " and its token read differently: " + alike);
            const auto style = ref >= 0 ? catalog.references()[(size_t) ref].display.toLowerCase() : juce::String();
            expect (leak (style).isEmpty(), name + "'s style " + leak (style));

            for (const auto& spelt : spellings (name))
                for (const auto& text : { spelt + " bass", "a dark " + spelt + "-style pad, with delay" })
                {
                    expect (prompt::findArtist (text).isNotEmpty(), "not found in \"" + text + "\"");
                    const auto marked = prompt::markArtists (text);
                    expect (prompt::findArtist (marked).isEmpty() && marked.contains (artists::kTokenPrefix),
                            "\"" + text + "\" read as \"" + marked + "\"");
                    const auto shown = prompt::withoutArtists (text);
                    expect (leak (shown).isEmpty() && shown.contains (style), "\"" + text + "\" shown as \"" + shown + "\"");

                    // D1: the style comes through, the name does not.
                    const auto parsed = prompt::parse (text, false);
                    expect (! parsed.sounds.empty() && hasRef (parsed.sounds.front(), ref), "\"" + text + "\" lost its style");
                    for (const auto& s : parsed.sounds)
                        expect (leak (s.segmentText).isEmpty(), "\"" + text + "\": segment " + leak (s.segmentText));
                }

            // Generated sounds: name, chip label, summary, and the text CLAP judges them by.
            const auto text = name + " bass";
            for (const auto& g : generator::generate (prompt::parse (text, false), {}))
            {
                const auto judged = match::textFor (g.intent, text);
                for (const auto& shown : { g.name, g.label, g.summary, g.intent.segmentText, judged.described, judged.typed })
                    expect (leak (shown).isEmpty(), "\"" + text + "\" made " + leak (shown));
                expect (judged.typed.isEmpty() || judged.typed.contains (style), "judged by \"" + judged.typed + "\"");
            }
        }

        beginTest ("the whole path: understanding text, sound names and summaries of prompts full of artists (ML-4)");
        {
            const std::pair<const char*, bool> prompts[] {
                { "deadmau5 bass, skrillex lead, flume pad, avicii pluck", false },
                { "Charlotte de Witte's acid bass in F# minor, 130 bpm", false },
                { "drums like Metro Boomin", false },
                { "ABOVE & BEYOND pads with a Tiësto pluck", false },
                { "make it more like daft punk", true } };
            for (const auto& [text, current] : prompts)
            {
                AiService::Request req;
                req.prompt = text;
                req.current = Patch::defaults();
                req.hasCurrentSound = current;
                req.clap = false;
                req.guards = false;
                const auto result = AiService::run (req);
                expect (! result.variants.empty(), text);
                expect (leak (result.understanding).isEmpty(), juce::String (text) + ": understanding " + leak (result.understanding));
                for (const auto& g : result.variants)
                    for (const auto& shown : { g.name, g.label, g.summary })
                        expect (leak (shown).isEmpty(), juce::String (text) + ": " + leak (shown));
            }

            // The key and tempo next to a name are read from the text as typed.
            const auto keyed = prompt::parse ("Charlotte de Witte's acid bass in F# minor, 130 bpm", false);
            expect (keyed.key == 6 && keyed.bpm == 130 && hasRef (keyed.sounds.front(), catalog.findReference ("charlotte_de_witte")));
            const auto moveD = prompt::parse ("Move D minor pad", false);
            expect (moveD.key == 2 && hasRef (moveD.sounds.front(), catalog.findReference ("keinemusik")));
            expectEquals (prompt::parse ("sound system F minor bass", false).key, 5);

            // Spellings the vocabulary joins or reads apart (review I3), and what names an artist besides its style (I2).
            const std::pair<const char*, const char*> spelt[] {
                { "Above&Beyond pads", "above_and_beyond" }, { "Lo-Fi Girl study keys", "nujabes" }, { "Wisin & Yandel bass", "daddy_yankee" },
                { "A.V.B pad", "armin_van_buuren" }, { "C.D.W acid bass", "charlotte_de_witte" } };
            for (const auto& [text, key] : spelt)
            {
                expect (prompt::findArtist (text).isNotEmpty(), text);
                expect (leak (prompt::withoutArtists (text)).isEmpty(), juce::String (text) + " shown as " + prompt::withoutArtists (text));
                const auto parsed = prompt::parse (text, false);
                expect (hasRef (parsed.sounds.front(), catalog.findReference (key)), juce::String (text) + " lost its style");
                for (const auto& s : parsed.sounds)
                    expect (leak (s.segmentText).isEmpty(), juce::String (text) + ": " + leak (s.segmentText));
            }
            expect (hasRef (prompt::parse ("vangelis brass", false).sounds.front(), catalog.findReference ("cs80")));
            expect (prompt::parse ("anyma lead", false).sounds.front().topGenre() == Genre::MelodicTechno);
            expect (prompt::parse ("afterlife techno lead", false).sounds.front().topGenre() == Genre::MelodicTechno);
            const auto multi = prompt::parse ("deadmau5 bass, funk tribu pluck, armin van buuren pads", false);
            expectEquals ((int) multi.sounds.size(), 3);
        }

        // ML-6: ML-5's 7 listed names the parser missed (tools/ml/blocklist_stress/prompts.jsonl, as the model wrote them),
        // and the same rules on names the set did not test: a typed word may join a name's words, and a typed "&" may sit
        // between them.
        beginTest ("listed names written joined, split differently or with an \"&\" are found (ML-5's misses, ML-6)");
        {
            struct Case { const char* text; const char* key; std::initializer_list<const char*> gone; };
            const Case cases[] {
                { "NinaKraviz - sharp acidic lead", "nina_kraviz", { "NinaKraviz" } },
                { "Pluck string texture by BorisBrejcha", "boris_brejcha", { "BorisBrejcha" } },
                { "Bouncy drum groove from AxlBeats, very energetic sound.", "axl_beats", { "AxlBeats" } },
                { "Plucky plunk pluck arpeggio with sharp attack by Charlotte DeWitte", "charlotte_de_witte", { "Charlotte", "DeWitte" } },
                { "Warm analog pads from the legendary Charlotte Dewitte style", "charlotte_de_witte", { "Charlotte", "Dewitte" } },
                { "Basslines similar to Lane & 8", "lane_8", { "Lane" } },
                { "Lead synth similar to Paul Van Dyk style, spelled Paul Vandyk", "paul_van_dyk", { "Paul", "Vandyk", "Dyk" } },
                // not in the set: the same rules on other names
                { "PurpleDiscoMachine funky bass", "purple_disco_machine", { "PurpleDiscoMachine" } },
                { "BoardsOfCanada hazy pad", "boards_of_canada", { "BoardsOfCanada" } },
                { "808 & Mafia style trap bells", "southside", { "Mafia" } } };
            for (const auto& c : cases)
            {
                const int ref = catalog.findReference (c.key);
                expect (ref >= 0, c.key);
                if (ref < 0) continue;
                const auto style = catalog.references()[(size_t) ref].display.toLowerCase();
                const juce::String text (c.text);

                expect (prompt::findArtist (text).isNotEmpty(), "not found in \"" + text + "\"");
                const auto marked = prompt::markArtists (text), shown = prompt::withoutArtists (text);
                expect (marked.contains (artists::kTokenPrefix), "\"" + text + "\" read as \"" + marked + "\"");
                expect (shown.contains (style) && leak (shown).isEmpty(), "\"" + text + "\" shown as \"" + shown + "\"");
                for (const auto* word : c.gone)
                {
                    expect (! marked.containsIgnoreCase (word), "\"" + text + "\" read as \"" + marked + "\"");
                    expect (! shown.containsIgnoreCase (word), "\"" + text + "\" shown as \"" + shown + "\"");
                }

                // D1: the style comes through, the name does not.
                const auto parsed = prompt::parse (text, false);
                bool styled = false;
                for (const auto& s : parsed.sounds)
                {
                    styled = styled || hasRef (s, ref);
                    expect (leak (s.segmentText).isEmpty(), "\"" + text + "\": segment " + leak (s.segmentText));
                    for (const auto* word : c.gone)
                        expect (! s.segmentText.containsIgnoreCase (word), "\"" + text + "\": segment \"" + s.segmentText + "\"");
                }
                expect (styled, "\"" + text + "\" lost its style");
            }

            // Not names: a joined single letter makes another word ("move d" is not "moved"), and a typed "and" or "&" joins
            // ordinary words ("sub and focus", "sub & focus": the "&" only sits inside a name with a number, "Lane & 8").
            // (Spaced words never join into a one-word name: "drum code", "made on" in the ordinary prompts above.)
            for (const auto* text : { "a lead that moved me", "big sub and focus on the low end", "high and contrast pad",
                                      "big sub & focus on the low end", "high & contrast pad", "black & coffee groove" })
            {
                expect (prompt::markArtists (text) == juce::String (text), juce::String ("changed: \"") + text + "\" -> \"" + prompt::markArtists (text) + "\"");
                expect (prompt::findArtist (text).isEmpty(), juce::String ("\"") + text + "\" names " + prompt::findArtist (text));
            }
        }

        // ML-6 (Jaime 2026-11-05: "Keep all four"): mk, metro, fisher and justice stay blocked as whole words; only "mk"
        // before a roman numeral from II to IX is a gear version ("Rhodes Mk II"), never the artist.
        beginTest ("the short aliases stay; a gear version (\"Mk II\") is not MK (ML-6)");
        {
            const int mk = catalog.findReference ("mk");
            expect (mk >= 0);
            for (const auto* text : { "Warm electric piano like a Rhodes Mk II with heavy reverb", "Prophet Mk III brass lead",
                                      "rhodes mk-iv keys", "a Mk.II string pad", "an old MK VII organ" })
            {
                expect (prompt::markArtists (text) == juce::String (text), juce::String ("changed: \"") + text + "\" -> \"" + prompt::markArtists (text) + "\"");
                expect (prompt::withoutArtists (text) == juce::String (text), juce::String ("changed for display: \"") + text + "\"");
                expect (prompt::findArtist (text).isEmpty(), juce::String ("\"") + text + "\" names " + prompt::findArtist (text));
                // ... and the vocabulary does not read it as his style either (the parser, a VIBE description, an import).
                for (const auto& s : prompt::parse (text, false).sounds)
                    expect (! hasRef (s, mk), juce::String ("\"") + text + "\" has MK's style");
                expect (! hasRef (Vocabulary::get().parse (text), mk), juce::String ("vocabulary: \"") + text + "\" has MK's style");
            }
            expect (prompt::parse ("rhodes mk-iv keys", false).sounds.front().topRole() == Role::Keys, "Mk-IV keys");
            // Still the artist: the (a) set's own lines, and a digit or a single letter after MK ("MK 2 step" is the
            // artist's 2-step; "I", "V" and "X" are also words: "MK x Dom Dolla").
            const std::pair<const char*, const char*> named[] {
                { "Make it sound like MK, the French producer.", "mk" }, { "mk-style: deep dubstep bass with gritty textures", "mk" },
                { "un sonido tipo mk con bajos profundos y atmosferas oscuras", "mk" }, { "MK 2 step bass", "mk" },
                { "MK x Dom Dolla style groove", "mk" }, { "MK I think, warm organ bass", "mk" },
                { "a metro pad", "metro" }, { "Fisher-style tech house bass", "fisher" }, { "justice distorted lead", "justice" } };
            for (const auto& [text, name] : named)
            {
                expectEquals (prompt::findArtist (text), juce::String (name), text);
                expect (leak (prompt::withoutArtists (text)).isEmpty(), juce::String (text) + " shown as " + prompt::withoutArtists (text));
                if (juce::String (name) == "mk")
                    expect (hasRef (prompt::parse (text, false).sounds.front(), mk), juce::String (text) + " lost MK's style");
            }
        }

        // ML-6: one edit (a letter added, dropped or changed) from a name of 6 letters or more, its first letter kept, reads
        // as that name, as the vocabulary's typo tolerance already reads it ("skrilex" is Skrillex's style). The (a) set's
        // own misspellings, as the model wrote them.
        beginTest ("a one-edit typo of a name of 6 letters or more is found (ML-6)");
        {
            struct Case { const char* text; const char* key; const char* typed; };
            const Case cases[] {
                { "Ethereal plucks inspired by Avicci, with major chords.", "avicii", "Avicci" },
                { "Cinematic textures from Alchmist", "alchemist", "Alchmist" },
                { "Deep bass pluck by BorisBrejha", "boris_brejcha", "BorisBrejha" },
                { "Warm bass by Ben Bohmr, please.", "ben_bohmer", "Bohmr" },
                { "Create a dark trap beat similar to 808m3lo.", "808_melo", "808m3lo" },
                // not in the set: the commonest misspelling of a name (no dictionary has it), and a surname one edit away
                { "Marshmellow future bass lead", "marshmello", "Marshmellow" },
                { "Charlotte DeWitt acid bass", "charlotte_de_witte", "DeWitt" } };
            for (const auto& c : cases)
            {
                const int ref = catalog.findReference (c.key);
                expect (ref >= 0, c.key);
                if (ref < 0) continue;
                const juce::String text (c.text);
                const auto shown = prompt::withoutArtists (text);
                expect (prompt::findArtist (text).isNotEmpty(), "not found in \"" + text + "\"");
                expect (! shown.containsIgnoreCase (c.typed) && shown.contains (catalog.references()[(size_t) ref].display.toLowerCase()),
                        "\"" + text + "\" shown as \"" + shown + "\"");
                bool styled = false;
                for (const auto& s : prompt::parse (text, false).sounds)
                {
                    styled = styled || hasRef (s, ref);
                    expect (! s.segmentText.containsIgnoreCase (c.typed), "\"" + text + "\": segment \"" + s.segmentText + "\"");
                }
                expect (styled, "\"" + text + "\" lost its style");
            }

            // Not typos: a dictionary word one edit from a name (Resources/notypo.txt: bonito, laundry), an ordinary word
            // that list lacks (kNotTypos: fishes, bizarra, perturbador, brecha ...), a name of 5 letters or fewer (tainy,
            // aphex), another first letter (illenium), two edits (goldie, zomboy).
            for (const auto* text : { "un pad bonito con reverb", "laundry machine noise texture", "swimming fishes ambience pad",
                                      "una textura bizarra para un pad", "texturas bizarras con mucho reverb", "un pad bendito y brillante",
                                      "bajo del portero", "metalheads riff lead", "goodie bag pluck", "un pad perturbador y oscuro",
                                      "una brecha de silencio en el pad", "como indica el nombre, un pad oscuro", "un bajo tieso y seco",
                                      "metalhead riff lead", "chords that fall to the subtonics", "drumcore beat with a rolling bass",
                                      "a tiny pluck", "a lead at the apex of the drop", "a pad for the new millenium",
                                      "a golden shimmer pad", "zombie horror drone" })
            {
                expect (prompt::markArtists (text) == juce::String (text), juce::String ("changed: \"") + text + "\" -> \"" + prompt::markArtists (text) + "\"");
                expect (prompt::findArtist (text).isEmpty(), juce::String ("\"") + text + "\" names " + prompt::findArtist (text));
            }

            // kNotTypos holds only what it is for: words one edit from a listed name of 6 letters or more (or its words
            // joined), its first letter kept, that Resources/notypo.txt lacks.
            for (const auto* word : artists::kNotTypos)
            {
                const std::string w (word);
                bool near = false;
                for (const auto* n : artists::kBlocked)
                {
                    const auto spaced = Vocabulary::normalise (juce::String::fromUTF8 (n));
                    for (const auto& name : { spaced.toStdString(), spaced.removeCharacters (" ").toStdString() })
                        near = near || (name.size() >= 6 && name[0] == w[0] && Vocabulary::levenshtein (w, name, 1) == 1);
                }
                expect (near, juce::String ("kNotTypos: ") + word + " is not one edit from a listed name");
                expect (! Vocabulary::isNotTypo (w), juce::String ("kNotTypos: ") + word + " is already in notypo.txt");
            }

            // No word the vocabulary knows (styles, sound types, genres: its typo targets) reads as a name it does not hold.
            int terms = 0;
            for (const auto& t : Vocabulary::get().fuzzyTermList())
            {
                const juce::String term (t);
                if (term.startsWith (artists::kTokenPrefix)) continue;
                ++terms;
                expect (prompt::findArtist (term).isEmpty() || normalisedName (term).isNotEmpty(),
                        "vocabulary term \"" + term + "\" reads as " + prompt::findArtist (term));
            }
            logMessage ("vocabulary terms checked: " + juce::String (terms));
        }
    }
};

static ArtistBlocklistTests artistBlocklistTests;
