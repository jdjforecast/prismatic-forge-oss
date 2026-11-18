#include "ChordSuggester.h"
#include <map>
#include <random>

namespace vf::theory
{

namespace
{
    int pc (int n) noexcept { return ((n % 12) + 12) % 12; }

    bool minorKey (Scale s) noexcept
    {
        return s == Scale::Minor || s == Scale::Dorian || s == Scale::Phrygian || s == Scale::HarmonicMinor || s == Scale::PentMinor;
    }

    enum class Fn { Tonic, Sub, Dom, Other };

    // Function of a chord from its root, relative to the tonic.
    Fn functionOf (int rel, bool isMinorChord, bool keyIsMinor)
    {
        switch (rel)
        {
            case 0: return Fn::Tonic;
            case 3: return keyIsMinor ? Fn::Tonic : Fn::Other;           // relative major in minor keys
            case 4: return keyIsMinor ? Fn::Other : Fn::Tonic;           // iii in major
            case 9: return keyIsMinor ? Fn::Sub : Fn::Tonic;             // vi (major keys) is a tonic substitute
            case 2: case 5: case 8: case 1: return Fn::Sub;
            case 7: case 11: case 10: return Fn::Dom;
            default: (void) isMinorChord; return Fn::Other;
        }
    }

    float functionalWeight (Fn from, Fn to)
    {
        static const float w[4][4] {
            //            T     S     D     O
            /* T */ { 0.15f, 0.40f, 0.30f, 0.15f },
            /* S */ { 0.20f, 0.15f, 0.50f, 0.15f },
            /* D */ { 0.60f, 0.12f, 0.12f, 0.16f },
            /* O */ { 0.30f, 0.30f, 0.30f, 0.10f },
        };
        return w[(int) from][(int) to];
    }

    // Genre progression corpus: (semitones above the tonic, minor?) sequences.
    struct Prog { std::vector<std::pair<int, bool>> chords; bool minorMode; };

    const std::vector<Prog>& corpus (Genre g)
    {
        static const std::map<int, std::vector<Prog>> byGenre {
            { (int) Genre::Reggaeton, { { { { 0, true }, { 8, false }, { 3, false }, { 10, false } }, true },
                                        { { { 0, true }, { 5, true }, { 10, false }, { 3, false } }, true },
                                        { { { 8, false }, { 10, false }, { 0, true }, { 0, true } }, true } } },
            { (int) Genre::Dembow,    { { { { 0, true }, { 8, false }, { 3, false }, { 10, false } }, true },
                                        { { { 0, true }, { 10, false }, { 8, false }, { 10, false } }, true } } },
            { (int) Genre::DeepHouse, { { { { 0, true }, { 5, true }, { 0, true }, { 5, true } }, true },
                                        { { { 2, true }, { 7, false }, { 0, false }, { 9, true } }, false },
                                        { { { 0, true }, { 10, false }, { 8, false }, { 10, false } }, true } } },
            { (int) Genre::TechHouse, { { { { 0, true }, { 0, true }, { 5, true }, { 5, true } }, true } } },
            { (int) Genre::MelodicTechno, { { { { 0, true }, { 8, false }, { 0, true }, { 10, false } }, true },
                                            { { { 0, true }, { 3, false }, { 10, false }, { 8, false } }, true } } },
            { (int) Genre::Trance,    { { { { 0, true }, { 8, false }, { 3, false }, { 10, false } }, true },
                                        { { { 0, true }, { 8, false }, { 10, false }, { 7, true } }, true } } },
            { (int) Genre::ProgressiveHouse, { { { { 9, true }, { 5, false }, { 0, false }, { 7, false } }, false },
                                               { { { 0, true }, { 8, false }, { 3, false }, { 10, false } }, true } } },
            { (int) Genre::BigRoom,   { { { { 9, true }, { 5, false }, { 0, false }, { 7, false } }, false } } },
            { (int) Genre::FutureBass,{ { { { 5, false }, { 7, false }, { 4, true }, { 9, true } }, false },
                                        { { { 0, false }, { 7, false }, { 9, true }, { 5, false } }, false } } },
            { (int) Genre::Trap,      { { { { 0, true }, { 8, false }, { 0, true }, { 7, true } }, true },
                                        { { { 0, true }, { 1, false }, { 0, true }, { 1, false } }, true } } },
            { (int) Genre::Drill,     { { { { 0, true }, { 8, false }, { 7, true }, { 8, false } }, true } } },
            { (int) Genre::BoomBap,   { { { { 2, true }, { 7, false }, { 0, false }, { 0, false } }, false },
                                        { { { 0, true }, { 5, true }, { 0, true }, { 7, true } }, true } } },
            { (int) Genre::LoFi,      { { { { 5, false }, { 4, true }, { 2, true }, { 0, false } }, false },
                                        { { { 2, true }, { 7, false }, { 0, false }, { 9, true } }, false } } },
            { (int) Genre::LiquidDnB, { { { { 0, true }, { 8, false }, { 3, false }, { 10, false } }, true },
                                        { { { 2, true }, { 7, false }, { 0, false }, { 9, true } }, false } } },
            { (int) Genre::Afrobeats, { { { { 0, false }, { 9, true }, { 2, true }, { 7, false } }, false } } },
            { (int) Genre::Amapiano,  { { { { 2, true }, { 7, false }, { 0, false }, { 9, true } }, false },
                                        { { { 0, true }, { 5, true }, { 0, true }, { 5, true } }, true } } },
            { (int) Genre::Ambient,   { { { { 0, false }, { 5, false }, { 0, false }, { 2, false } }, false },
                                        { { { 0, true }, { 8, false }, { 3, false }, { 8, false } }, true } } },
        };
        static const std::vector<Prog> generic {
            { { { 0, false }, { 5, false }, { 7, false }, { 0, false } }, false },
            { { { 0, true }, { 5, true }, { 7, false }, { 0, true } }, true },
            { { { 0, true }, { 8, false }, { 3, false }, { 10, false } }, true },
            { { { 0, false }, { 7, false }, { 9, true }, { 5, false } }, false },
            { { { 9, true }, { 5, false }, { 0, false }, { 7, false } }, false },
        };
        const auto it = byGenre.find ((int) g);
        return it != byGenre.end() ? it->second : generic;
    }

    const char* genreMoveName (Genre g)
    {
        switch (g)
        {
            case Genre::Reggaeton: case Genre::Dembow: return "classic reggaeton move";
            case Genre::DeepHouse: return "deep house move";
            case Genre::Trance: case Genre::ProgressiveHouse: case Genre::BigRoom: return "anthem move";
            case Genre::MelodicTechno: return "melodic techno move";
            case Genre::FutureBass: return "future bass move";
            case Genre::Trap: case Genre::Drill: return "trap move";
            case Genre::LoFi: case Genre::BoomBap: return "jazzy hip-hop move";
            case Genre::LiquidDnB: return "liquid move";
            default: return "common move";
        }
    }

    // Tonic the corpus is expressed against: relative major / minor when the modes differ.
    int corpusTonic (int key, Scale s, bool corpusMinor)
    {
        const bool keyMinor = minorKey (s);
        if (corpusMinor == keyMinor) return key;
        return corpusMinor ? pc (key + 9) : pc (key + 3);
    }

    int movement (const Chord& a, const Chord& b)
    {
        int va[8], vb[8];
        const int na = voice (a, Voicing::Triad, 60, nullptr, 0, va, 8);
        const int nb = voice (b, Voicing::Triad, 60, va, na, vb, 8);
        int m = 0;
        for (int i = 0; i < std::min (na, nb); ++i) m += std::abs (va[i] - vb[i]);
        return m;
    }
}

bool identifyChord (uint16_t mask, int lowestNote, Chord& out)
{
    struct T { std::array<int, 4> iv; int n; bool minor, dim; };
    static const T templates[] {
        { { 0, 4, 7, 0 }, 3, false, false }, { { 0, 3, 7, 0 }, 3, true, false }, { { 0, 3, 6, 0 }, 3, true, true },
        { { 0, 5, 7, 0 }, 3, false, false }, { { 0, 2, 7, 0 }, 3, false, false }, { { 0, 4, 10, 0 }, 3, false, false },
        { { 0, 3, 10, 0 }, 3, true, false }, { { 0, 4, 11, 0 }, 3, false, false }, { { 0, 7, 0, 0 }, 2, false, false },
    };
    int bestScore = -1;
    for (int root = 0; root < 12; ++root)
    {
        if (((mask >> root) & 1) == 0) continue;
        for (const auto& t : templates)
        {
            bool fits = true;
            for (int i = 0; i < t.n; ++i) fits = fits && ((mask >> pc (root + t.iv[(size_t) i])) & 1);
            if (! fits) continue;
            int score = t.n * 10 + (lowestNote >= 0 && pc (lowestNote) == root ? 5 : 0);
            if (&t == &templates[0] || &t == &templates[1]) score += 3;     // plain triads first
            if (score > bestScore)
            {
                bestScore = score;
                out = makeChord (root, t.minor, t.dim);
            }
        }
    }
    return bestScore >= 0;
}

std::vector<Suggestion> suggestNext (int key, Scale scale, const std::vector<Chord>& history, Genre genre, int count)
{
    const bool keyMinor = minorKey (scale);

    // Candidates: diatonic triads + common borrowed chords.
    std::vector<Chord> candidates;
    for (int d = 0; d < 7; ++d) candidates.push_back (diatonicChord (key, scale, d));
    if (keyMinor)
    {
        candidates.push_back (makeChord (key + 7, false));          // V (harmonic minor pull)
        candidates.push_back (makeChord (key + 5, false));          // IV (dorian lift)
        candidates.push_back (makeChord (key + 1, false));          // bII (phrygian / dark)
    }
    else
    {
        candidates.push_back (makeChord (key + 5, true));           // iv (borrowed minor)
        candidates.push_back (makeChord (key + 8, false));          // bVI
        candidates.push_back (makeChord (key + 10, false));         // bVII
        candidates.push_back (makeChord (key + 3, false));          // bIII
    }
    // Remove duplicates (diatonic chords that equal a borrowed one) and diminished chords in
    // positions producers rarely want as a suggestion.
    std::vector<Chord> unique;
    for (const auto& c : candidates)
    {
        bool dup = false;
        for (const auto& u : unique) dup = dup || (u.root == c.root && u.isMinor() == c.isMinor() && u.isDiminished() == c.isDiminished());
        if (! dup) unique.push_back (c);
    }

    const bool haveLast = ! history.empty();
    const Chord last = haveLast ? history.back() : diatonicChord (key, scale, 0);
    const Fn lastFn = functionOf (pc (last.root - key), last.isMinor(), keyMinor);

    // Genre bigrams (and trigrams when two chords are known).
    const auto& progs = corpus (genre);

    std::vector<Suggestion> out;
    for (const auto& c : unique)
    {
        const int rel = pc (c.root - key);
        const Fn fn = functionOf (rel, c.isMinor(), keyMinor);
        const bool same = c.root == last.root && c.isMinor() == last.isMinor();

        float functional = haveLast ? functionalWeight (lastFn, fn) : (rel == 0 ? 0.6f : 0.25f);
        if (fn == Fn::Tonic && rel != 0) functional *= 0.7f;       // a substitute resolves less than home
        if (same && haveLast) functional *= 0.25f;
        if (c.isDiminished()) functional *= 0.4f;
        if (c.borrowed) functional *= 0.7f;

        // Corpus: does "last -> c" (or "prev, last -> c") appear in this genre's progressions?
        float corpusScore = 0.0f;
        bool genreMove = false;
        for (const auto& pr : progs)
        {
            const int tonic = corpusTonic (key, scale, pr.minorMode);
            const int n = (int) pr.chords.size();
            for (int i = 0; i < n; ++i)
            {
                const auto [fromRel, fromMinor] = pr.chords[(size_t) i];
                const auto [toRel, toMinor] = pr.chords[(size_t) ((i + 1) % n)];
                if (fromRel == toRel && fromMinor == toMinor)
                    continue;                                   // a held chord is padding, not a move
                const bool fromMatch = haveLast && pc (tonic + fromRel) == last.root && fromMinor == last.isMinor();
                const bool toMatch = pc (tonic + toRel) == c.root && toMinor == c.isMinor();
                if (toMatch && (fromMatch || ! haveLast))
                {
                    float w = haveLast ? 1.0f : 0.3f;
                    if (history.size() >= 2)
                    {
                        const auto [prevRel, prevMinor] = pr.chords[(size_t) ((i - 1 + n) % n)];
                        if (pc (tonic + prevRel) == history[history.size() - 2].root && prevMinor == history[history.size() - 2].isMinor())
                            w += 0.5f;
                    }
                    corpusScore = std::max (corpusScore, w);
                    genreMove = genreMove || (haveLast && fromMatch);
                }
            }
        }

        const int move = haveLast ? movement (last, c) : 6;
        const float smooth = 1.0f / (1.0f + (float) move / 4.0f);

        Suggestion s;
        s.chord = c;
        s.score = 0.45f * functional + 0.35f * std::min (1.0f, corpusScore) + 0.2f * smooth;
        s.name = c.nameIn (key, scale);
        s.roman = c.roman (key, scale);

        // Plain-word tags.
        if (rel == 0) s.tags.add (haveLast ? "resolve" : "home");
        if (fn == Fn::Dom && rel != 10) s.tags.add ("tension");
        if (rel == 10) s.tags.add (keyMinor ? "lift" : "epic");
        if ((rel == 5 || rel == 2) && ! c.isMinor()) s.tags.add ("lift");
        if ((rel == 5 || rel == 2) && c.isMinor()) s.tags.add ("soft");
        if (! keyMinor && (rel == 8 || (rel == 5 && c.isMinor()))) s.tags.add ("dark turn");
        if (rel == 1) s.tags.add ("dark turn");
        if (keyMinor && rel == 3) s.tags.add ("brighter");
        if (! keyMinor && rel == 9) s.tags.add ("emotional");
        if (keyMinor && rel == 8) s.tags.add ("emotional");
        if (keyMinor && rel == 7 && ! c.isMinor()) s.tags.add ("strong pull home");
        if (haveLast && move <= 3 && ! same) s.tags.add ("smooth");
        if (genreMove) s.tags.insert (0, genreMoveName (genre));
        if (same && haveLast) s.tags.add ("stay");
        out.push_back (s);
    }

    std::sort (out.begin(), out.end(), [] (const Suggestion& a, const Suggestion& b) { return a.score > b.score; });
    if ((int) out.size() > count) out.resize ((size_t) count);
    return out;
}

std::vector<Chord> progressionFor (int key, Scale scale, Genre genre, int length, uint32_t seed)
{
    const auto& progs = corpus (genre);
    std::mt19937 rng (seed);
    // Prefer progressions in the same mode as the key (no borrowed notes against the scale lock).
    std::vector<const Prog*> sameMode, any;
    for (const auto& p : progs)
    {
        any.push_back (&p);
        if (p.minorMode == minorKey (scale)) sameMode.push_back (&p);
    }
    const auto& pool = sameMode.empty() ? any : sameMode;
    const auto* prog = pool[(size_t) (rng() % pool.size())];
    const int tonic = corpusTonic (key, scale, prog->minorMode);

    std::vector<Chord> out;
    for (int i = 0; i < length; ++i)
    {
        const auto [rel, minor] = prog->chords[(size_t) (i % (int) prog->chords.size())];
        const int root = pc (tonic + rel);
        // Use the diatonic chord when the root is a scale degree (keeps 7ths / quality consistent).
        const int degree = degreeOf (root, key, scale);
        auto c = degree >= 0 ? diatonicChord (key, scale, degree) : makeChord (root, minor);
        if (degree >= 0 && c.isMinor() != minor && ! c.isDiminished())
            c = makeChord (root, minor);
        out.push_back (c);
    }
    return out;
}

} // namespace vf::theory
