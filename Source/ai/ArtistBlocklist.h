#pragma once

#include <iterator>

// ML-4 (decision D1): the artist names a prompt may contain but nothing downstream may see. prompt::markArtists swaps
// each one for its style's token before the parser reads the prompt, so "deadmau5 bass" still makes a Pumping Electro
// Progressive bass; prompt::withoutArtists swaps it for the style's name in any text shown or sent to the judge.
//
// Where the list comes from: every alias of the 96 artist entries (kind "artist") in Resources/styles.json as of main
// b08fab0 (2026-11-03): 369 aliases, less each entry's own style name (96, the entry's "display") and the 25 kNotNames
// below, gives these 248 names: artists, groups, their other names and misspellings, and their record labels (in catalog
// order). Tests/ArtistBlocklistTests.cpp fails when the catalog gains an artist alias that is in neither list.
namespace vf::artists
{
    inline constexpr const char* kBlocked[] {
        "deadmau5", "deadmaus", "deadmau", "dead mau5", "deadmouse", "deadmau5s", "joel zimmerman", "mau5", "deadma5",
        "eric prydz", "prydz", "pryda", "cirez d",
        "avicii", "avici", "tim bergling",
        "swedish house mafia", "shm", "axwell", "ingrosso", "steve angello",
        "martin garrix", "garrix",
        "calvin harris",
        "fisher", "paul fisher",
        "chris lake",
        "john summit",
        "dom dolla", "domdolla",
        "disclosure",
        "mk", "marc kinchen",
        "fred again", "fred again..", "fredagain",
        "kerri chandler", "kerri",
        "larry heard", "mr fingers", "mr. fingers",
        "black coffee", "blackcoffee",
        "keinemusik", "&me", "rampa", "adam port", "move d", "andme",
        "solomun",
        "purple disco machine", "pdm",
        "daft punk", "daftpunk", "thomas bangalter",
        "justice", "gaspard auge",
        "kaytranada", "kaytra",
        "lane 8", "lane8",
        "ben bohmer", "ben boehmer", "bohmer",
        "rufus du sol", "rufus", "rufus dusol",
        "bicep",
        "peggy gou", "peggy",
        "kygo",
        "charlotte de witte", "de witte", "cdw",
        "amelie lens", "amelie",
        "funk tribu", "funktribu", "funk tribe", "funk tribo", "phonky tribu",
        "adam beyer", "drumcode",
        "richie hawtin", "plastikman", "hawtin",
        "jeff mills", "the wizard",
        "carl cox",
        "reinier zonneveld", "zonneveld", "reinier",
        "i hate models", "ihm", "ihatemodels",
        "sara landry", "landry",
        "indira paganotto", "indira", "paganotto",
        "boris brejcha", "brejcha",
        "stephan bodzin", "bodzin",
        "tale of us", "afterlife", "taleofus",
        "anyma", "matteo milleri",
        "artbat", "art bat",
        "maceo plex", "maceo",
        "nina kraviz", "kraviz",
        "enrico sangiuliano", "sangiuliano",
        "armin van buuren", "armin", "van buuren", "avb", "armin van buren", "arminvanbuuren",
        "above and beyond", "above & beyond", "anjunabeats", "a&b", "above beyond",
        "tiesto", "ti\xc3\xabsto",
        "paul van dyk", "pvd",
        "ferry corsten", "system f", "gouryella",
        "darude",
        "vini vici", "infected mushroom", "astrix",
        "skrillex", "sonny moore",
        "excision", "subtronics", "virtual riot", "zomboy",
        "flume", "harley streten",
        "illenium", "seven lions", "said the sky",
        "porter robinson", "madeon", "porter",
        "marshmello", "marsh",
        "noisia", "vision recordings",
        "pendulum", "knife party", "rob swire",
        "sub focus", "subfocus", "wilkinson", "culture shock",
        "netsky", "high contrast", "calibre", "ltj bukem", "hospital records",
        "goldie", "metalheadz",
        "metro boomin", "metroboomin", "metro",
        "travis scott", "la flame", "cactus jack",
        "southside", "808 mafia", "tm88", "wheezy", "tay keith",
        "pierre bourne", "pi erre bourne",
        "pop smoke", "central cee",
        "j dilla", "dilla", "jay dee",
        "nujabes", "lofi girl",
        "dr dre",
        "kanye", "kanye west",
        "kordhell", "dvrst",
        "tainy",
        "bad bunny", "benito", "badbunny",
        "ovy on the drums", "ovyonthedrums",
        "sky rompiendo", "rompiendo",
        "feid", "ferxxo", "karol g", "j balvin", "balvin",
        "daddy yankee", "luny tunes", "don omar", "wisin y yandel", "wisin yandel",
        "rauw alejandro", "rauw",
        "el alfa", "rochy rd",
        "burna boy", "wizkid", "rema",
        "kabza de small", "kabza", "dj maphorisa", "maphorisa", "uncle waffles",
        "kavinsky", "the midnight", "carpenter brut", "perturbator", "gunship",
        "vangelis",
        "boards of canada", "boc",
        "aphex twin", "aphex", "richard d james",
        "hans zimmer", "zimmer",
        "mike dean",
        "alchemist", "the alchemist",
        "bizarrap", "biza",
        "808melo", "808 melo",
        "axl beats", "axl",
    };

    // Aliases of artist entries that are not names, so prompts keep them as typed: genre and scene words, song and film
    // titles, a synth model, the DIMENSION effect's name, and "and me" (ordinary words; "&me" and "andme" are blocked).
    inline constexpr const char* kNotNames[] {
        "animals", "losing it", "and me", "sandstorm", "riddim", "dimension", "uk drill", "g funk", "gfunk", "g-funk",
        "west coast", "phonk drift", "old school reggaeton", "reggaeton viejo", "dembow dominicano", "guaracha", "aleteo",
        "zapateo", "tribal colombiano", "afrobeats", "nightcall", "blade runner", "cs80", "cs 80", "interstellar",
    };

    // ML-6: ordinary words one edit from a listed name of 6 letters or more (or its words joined) that Resources/notypo.txt
    // (generated from the system word list) lacks; the typo match leaves them as typed. Every such word the macOS English
    // or Spanish spell checker accepted (all 78,270 one-edit letter strings, 2026-12-02), less names (DeWitt, Rainier,
    // Burnaby, Whizkid: in a prompt more likely a misspelt artist) and strings it passes unchecked (roman-numeral letters,
    // split compounds like "virtualiot");
    // with inflections and words found by probes and review (fishes, goodie, drumcore). The vocabulary's own typo
    // tolerance still reads them as the artist's style.
    inline constexpr const char* kNotTypos[] {
        "ballin", "bendito", "bento", "besito", "bizarra", "bizarras", "brecha", "buenito", "calibra", "calibren", "calibro",
        "drumcore", "fishes", "fishier", "garrid", "garrir", "goodie", "indica", "indina", "indiza", "jadee", "justicie",
        "metalhead", "metalheads", "perturbador", "portar", "porte", "portea", "portear", "portee", "porten", "porteo",
        "portera", "portero", "portes", "subtonics", "testo", "tiento", "tieso", "tiesta", "tuesto",
    };

    inline constexpr int kNumBlocked = (int) std::size (kBlocked);

    // prompt::artistToken (k) is this followed by k: one word the parser and the vocabulary pass around, never shown.
    inline constexpr const char* kTokenPrefix = "vfartist";
}
