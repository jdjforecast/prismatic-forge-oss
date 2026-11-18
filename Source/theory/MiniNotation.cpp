#include "MiniNotation.h"
#include <algorithm>
#include <cmath>
#include <vector>

namespace vf::vibe
{

namespace
{
    struct Node
    {
        enum class Kind { Word, Rest, Seq, Alt, Poly } kind = Kind::Rest;
        int voice = -1, note = 0;                         // Word
        std::vector<Node> children;                       // Seq / Alt / Poly: their steps
        int polySteps = 0;                                // Poly: steps per cycle
        // Step modifiers
        int fast = 1, slow = 1, euK = 0, euN = 0, euR = 0, velocity = -1;
        bool maybe = false;
        float percent = 1.0f;                             // "?NN%" (grammar 2)
    };

    struct Event { double pos; int voice, note, velocity; float probability; };

    class Parser
    {
    public:
        Parser (const juce::String& t, int g) : text (t.toLowerCase()), grammar (g) {}

        bool parse (Node& root)
        {
            root.kind = Node::Kind::Seq;
            if (! pattern (root, 0))
                return false;
            if (pos < text.length())
                return fail ("unexpected '" + juce::String::charToString (text[pos]) + "'");
            if (root.children.empty())
                return fail ("the pattern is empty");
            return true;
        }

        juce::String error;
        int column = 0;

    private:
        bool fail (const juce::String& why)
        {
            if (error.isEmpty()) { error = why; column = pos + 1; }
            return false;
        }
        void skipSpaces() { while (pos < text.length() && (text[pos] == ' ' || text[pos] == '\t')) ++pos; }
        bool at (juce::juce_wchar c) const { return pos < text.length() && text[pos] == c; }

        bool integer (int lo, int hi, const char* what, int& out)
        {
            const int start = pos;
            while (pos < text.length() && juce::CharacterFunctions::isDigit (text[pos])) ++pos;
            if (pos == start)
                return fail (juce::String ("a number is missing after ") + what);
            out = text.substring (start, pos).getIntValue();
            if (out < lo || out > hi)
            {
                pos = start;
                return fail (juce::String (what) + " must be " + juce::String (lo) + ".." + juce::String (hi));
            }
            return true;
        }

        // Steps until `close` (0 = the end of the text).
        bool pattern (Node& into, juce::juce_wchar close)
        {
            for (;;)
            {
                skipSpaces();
                if (pos >= text.length())
                    return close == 0 ? true : fail (juce::String ("'") + juce::String::charToString (close) + "' is missing");
                if (close != 0 && at (close))
                {
                    ++pos;
                    return true;
                }
                if (at (']') || at ('>') || at ('}'))
                    return fail ("'" + juce::String::charToString (text[pos]) + "' closes nothing");
                Node step;
                if (! atom (step) || ! modifiers (step))
                    return false;
                into.children.push_back (std::move (step));
            }
        }

        bool atom (Node& n)
        {
            if (at ('~')) { ++pos; n.kind = Node::Kind::Rest; return true; }
            const int open = pos;
            auto empty = [this, open] (const char* what) { pos = open; return fail (juce::String (what) + " is empty"); };
            if (at ('['))
            {
                if (! enter()) return false;
                ++pos;
                n.kind = Node::Kind::Seq;
                if (! pattern (n, ']')) return false;
                --depth;
                return n.children.empty() ? empty ("[]") : true;
            }
            if (at ('<'))
            {
                if (! enter()) return false;
                ++pos;
                n.kind = Node::Kind::Alt;
                if (! pattern (n, '>')) return false;
                --depth;
                return n.children.empty() ? empty ("<>") : true;
            }
            if (at ('{'))
            {
                if (! enter()) return false;
                ++pos;
                n.kind = Node::Kind::Poly;
                if (! pattern (n, '}')) return false;
                --depth;
                if (n.children.empty()) return empty ("{}");
                if (! at ('%')) return fail ("{...} needs %steps after it");
                ++pos;
                return integer (1, 32, "%", n.polySteps);
            }
            const int start = pos;
            while (pos < text.length() && (juce::CharacterFunctions::isLetterOrDigit (text[pos]) || text[pos] == '#' || text[pos] == '-'))
                ++pos;
            if (pos == start)
                return fail ("unexpected '" + juce::String::charToString (text[pos]) + "'");
            const auto word = text.substring (start, pos);
            n.kind = Node::Kind::Word;
            if (const int v = drumWordVoice (word); v >= 0) { n.voice = v; return true; }
            if (word.containsOnly ("0123456789"))
            {
                n.note = word.getIntValue();
                if (n.note > 127) { pos = start; return fail ("a note number must be 0..127"); }
                return true;
            }
            // Note names: c4, f#2, eb3, c-1 (C4 = 60).
            static const int semis[] { 9, 11, 0, 2, 4, 5, 7 };   // a b c d e f g
            if (word.length() >= 2 && word[0] >= 'a' && word[0] <= 'g')
            {
                int k = 1, note = semis[word[0] - 'a'];
                if (word[k] == '#') { ++note; ++k; }
                else if (word[k] == 'b' && k + 1 < word.length()) { --note; ++k; }
                const auto octave = word.substring (k);
                if (octave.isNotEmpty() && (octave.containsOnly ("0123456789") || (octave[0] == '-' && octave.substring (1).containsOnly ("0123456789"))))
                {
                    note += 12 * (octave.getIntValue() + 1);
                    if (note >= 0 && note <= 127) { n.note = note; return true; }
                }
            }
            pos = start;
            return fail ("unknown word \"" + word + "\"");
        }

        bool modifiers (Node& n)
        {
            for (;;)
            {
                if (at ('*')) { ++pos; if (! integer (1, 16, "*", n.fast)) return false; }
                else if (at ('/')) { ++pos; if (! integer (1, 16, "/", n.slow)) return false; }
                else if (at ('?'))
                {
                    ++pos;
                    const int percent = percentChance (n);
                    if (percent < 0) return false;
                    if (percent == 0) n.maybe = true;
                }
                else if (at (':')) { ++pos; if (! integer (1, 127, ":", n.velocity)) return false; }
                else if (at ('('))
                {
                    ++pos;
                    skipSpaces();
                    if (! integer (0, 32, "(", n.euK)) return false;
                    skipSpaces();
                    if (! at (',')) return fail ("(hits,steps) needs a comma");
                    ++pos;
                    skipSpaces();
                    if (! integer (1, 32, "(hits,", n.euN)) return false;
                    skipSpaces();
                    if (at (','))
                    {
                        ++pos;
                        skipSpaces();
                        if (! integer (0, 31, "(hits,steps,", n.euR)) return false;
                        skipSpaces();
                    }
                    if (! at (')')) return fail ("')' is missing");
                    ++pos;
                    if (n.euK > n.euN) return fail ("more hits than steps in (" + juce::String (n.euK) + "," + juce::String (n.euN) + ")");
                }
                else
                    return true;
            }
        }

        // Grammar 2: "?NN%" right after the '?' (digits, then '%'); anything else leaves '?' as "half the time" and the
        // digits to the next step, as in grammar 1 ("hat?3" is still hat? and note 3). 1 = read, 0 = none, -1 = error.
        int percentChance (Node& n)
        {
            if (grammar < 2)
                return 0;
            int end = pos;
            while (end < text.length() && juce::CharacterFunctions::isDigit (text[end])) ++end;
            if (end == pos || end >= text.length() || text[end] != '%')
                return 0;
            const int value = text.substring (pos, end).getIntValue();
            if (value < 1 || value > 100)
            {
                fail ("?% must be 1..100");
                return -1;
            }
            n.percent = (float) value / 100.0f;
            pos = end + 1;
            return 1;
        }

        // Brackets inside brackets: 12 deep at most (a pasted "[[[[..." must not run the stack out).
        bool enter()
        {
            if (++depth > kMaxDepth) return fail ("more than 12 brackets inside each other");
            return true;
        }

        static constexpr int kMaxDepth = 12;
        juce::String text;
        int grammar = kLineGrammar;
        int pos = 0, depth = 0;
    };

    // k hits spread over n slots by Bjorklund's algorithm (Toussaint's Euclidean rhythms: (3,8) = x..x..x.,
    // (5,8) = x.xx.xx.), rotated left by r.
    std::vector<bool> euclid (int k, int n, int r)
    {
        std::vector<bool> slots ((size_t) n, false);
        if (k >= n)
            std::fill (slots.begin(), slots.end(), true);
        else if (k > 0)
        {
            std::vector<std::vector<bool>> a ((size_t) k, { true }), b ((size_t) (n - k), { false });
            while (b.size() > 1)
            {
                const size_t m = std::min (a.size(), b.size());
                std::vector<std::vector<bool>> joined, rest;
                for (size_t i = 0; i < m; ++i)
                {
                    joined.push_back (a[i]);
                    joined.back().insert (joined.back().end(), b[i].begin(), b[i].end());
                }
                rest.assign (a.size() > m ? a.begin() + (std::ptrdiff_t) m : b.begin() + (std::ptrdiff_t) m,
                             a.size() > m ? a.end() : b.end());
                a = std::move (joined);
                b = std::move (rest);
            }
            size_t i = 0;
            for (const auto* group : { &a, &b })
                for (const auto& part : *group)
                    for (bool hit : part)
                        slots[i++] = hit;
        }
        std::rotate (slots.begin(), slots.begin() + (r % std::max (1, n)), slots.end());
        return slots;
    }

    constexpr int kMaxEvents = 4096;

    // The work a line may take to compile (every atom visited, every hit copied, across the probe's 32 bars): nested
    // repeats multiply, so "[[[kick*16/2]*16/2]*16/2]..." stops here instead of filling memory (review 2026-10-06 I3).
    struct Budget
    {
        int64_t left = 1 << 20;
        bool spend() noexcept { return --left >= 0; }
        bool spent() const noexcept { return left < 0; }
    };

    void evalStep (const Node& s, int64_t cycle, double start, double dur, int velocity, float probability, std::vector<Event>& out, Budget& budget);

    void evalAtom (const Node& n, int64_t cycle, double start, double dur, int velocity, float probability, std::vector<Event>& out, Budget& budget)
    {
        if ((int) out.size() > kMaxEvents || ! budget.spend()) return;
        switch (n.kind)
        {
            case Node::Kind::Rest: break;
            case Node::Kind::Word:
                out.push_back ({ start, n.voice, n.note, velocity, probability });
                break;
            case Node::Kind::Seq:
            {
                const double w = dur / (double) n.children.size();
                for (size_t i = 0; i < n.children.size(); ++i)
                    evalStep (n.children[i], cycle, start + (double) i * w, w, velocity, probability, out, budget);
                break;
            }
            case Node::Kind::Alt:
            {
                const auto m = (int64_t) n.children.size();
                evalStep (n.children[(size_t) (cycle % m)], cycle / m, start, dur, velocity, probability, out, budget);
                break;
            }
            case Node::Kind::Poly:
            {
                const auto m = (int64_t) n.children.size();
                const double w = dur / (double) n.polySteps;
                for (int j = 0; j < n.polySteps; ++j)
                {
                    const int64_t index = cycle * n.polySteps + j;
                    evalStep (n.children[(size_t) (index % m)], index / m, start + j * w, w, velocity, probability, out, budget);
                }
                break;
            }
        }
    }

    // Slow: the atom spans `slow` cycles; this cycle plays its (cycle mod slow)-th part.
    void evalSlowed (const Node& s, int64_t cycle, double start, double dur, int velocity, float probability, std::vector<Event>& out, Budget& budget)
    {
        if (s.slow <= 1)
        {
            evalAtom (s, cycle, start, dur, velocity, probability, out, budget);
            return;
        }
        const auto part = cycle % s.slow;
        std::vector<Event> whole;
        evalAtom (s, cycle / s.slow, 0.0, 1.0, velocity, probability, whole, budget);
        for (const auto& e : whole)
        {
            if ((int) out.size() > kMaxEvents || ! budget.spend()) return;
            const double scaled = e.pos * s.slow - (double) part;
            if (scaled >= -1.0e-9 && scaled < 1.0 - 1.0e-9)
                out.push_back ({ start + scaled * dur, e.voice, e.note, e.velocity, e.probability });
        }
    }

    void evalTimed (const Node& s, int64_t cycle, double start, double dur, int velocity, float probability, std::vector<Event>& out, Budget& budget)
    {
        if (s.fast <= 1)
        {
            evalSlowed (s, cycle, start, dur, velocity, probability, out, budget);
            return;
        }
        const double w = dur / s.fast;
        for (int j = 0; j < s.fast && ! budget.spent(); ++j)
            evalSlowed (s, cycle * s.fast + j, start + j * w, w, velocity, probability, out, budget);
    }

    void evalStep (const Node& s, int64_t cycle, double start, double dur, int velocity, float probability, std::vector<Event>& out, Budget& budget)
    {
        const int vel = s.velocity > 0 ? s.velocity : velocity;
        float prob = s.maybe ? probability * 0.5f : probability;
        if (s.percent < 1.0f)
            prob *= s.percent;                          // grammar 2's "?NN%" (a line without it compiles as before)
        if (s.euN > 0)
        {
            const auto slots = euclid (s.euK, s.euN, s.euR);
            const double w = dur / s.euN;
            for (int i = 0; i < s.euN && ! budget.spent(); ++i)
                if (slots[(size_t) i])
                    evalTimed (s, cycle, start + i * w, w, vel, prob, out, budget);
            return;
        }
        evalTimed (s, cycle, start, dur, vel, prob, out, budget);
    }
}

std::vector<bool> euclidRhythm (int k, int n, int r)
{
    return euclid (juce::jlimit (0, std::max (1, n), k), std::max (1, n), std::max (0, r));
}

int drumWordVoice (const juce::String& w)
{
    if (w == "kick" || w == "bd") return 0;
    if (w == "snare" || w == "sd" || w == "sn") return 1;
    if (w == "clap" || w == "cp") return 2;
    if (w == "hat" || w == "hh" || w == "ch") return 3;
    if (w == "ohat" || w == "oh") return 4;
    if (w == "perc" || w == "rim") return 5;
    return -1;
}

ParseResult compileLine (const juce::String& text, int grammar)
{
    ParseResult r;
    if (text.trim().isEmpty())
    {
        r.ok = true;
        return r;
    }
    const int maxChars = grammar >= 2 ? kLineMaxChars2 : kLineMaxChars;
    if (text.length() > maxChars)
    {
        r.error = "a line holds " + juce::String (maxChars) + " characters at most";
        r.column = maxChars + 1;
        return r;
    }
    Parser parser (text, grammar);
    Node root;
    if (! parser.parse (root))
    {
        r.error = parser.error;
        r.column = parser.column;
        return r;
    }

    // Render 32 cycles; the line repeats with the shortest period (16 bars at most) that matches all of them.
    constexpr int kProbe = 32;
    std::vector<std::vector<Event>> cycles ((size_t) kProbe);
    Budget budget;
    for (int c = 0; c < kProbe; ++c)
    {
        evalStep (root, c, 0.0, 1.0, 100, 1.0f, cycles[(size_t) c], budget);
        if ((int) cycles[(size_t) c].size() > kMaxEvents || budget.spent())
        {
            r.error = "too many hits in one bar";
            r.column = 1;
            return r;
        }
        std::sort (cycles[(size_t) c].begin(), cycles[(size_t) c].end(), [] (const Event& a, const Event& b) { return a.pos < b.pos; });
    }
    auto same = [] (const std::vector<Event>& a, const std::vector<Event>& b)
    {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (std::abs (a[i].pos - b[i].pos) > 1.0e-9 || a[i].voice != b[i].voice || a[i].note != b[i].note
                || a[i].velocity != b[i].velocity || std::abs (a[i].probability - b[i].probability) > 1.0e-6f)
                return false;
        return true;
    };
    int period = 0;
    for (int p = 1; p <= kLineMaxCycles && period == 0; ++p)
    {
        bool fits = true;
        for (int c = p; c < kProbe && fits; ++c)
            fits = same (cycles[(size_t) c], cycles[(size_t) (c % p)]);
        if (fits) period = p;
    }
    if (period == 0)
    {
        r.error = "the pattern repeats after more than 16 bars";
        r.column = 1;
        return r;
    }
    for (int c = 0; c < period; ++c)
        for (const auto& e : cycles[(size_t) c])
        {
            if (r.line.count >= kLineHits)
            {
                r.error = "more than 256 hits before the pattern repeats";
                r.column = 1;
                return r;
            }
            r.line.hits[(size_t) r.line.count++] = { (c + e.pos) * 4.0, (int8_t) e.voice, (uint8_t) e.note,
                                                     (uint8_t) juce::jlimit (1, 127, e.velocity), e.probability };
        }
    r.line.cycles = period;
    r.ok = true;
    return r;
}

} // namespace vf::vibe
