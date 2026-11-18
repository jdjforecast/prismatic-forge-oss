// LISTEN-01: the A / B order of every blind listening pack (tools/ListeningOrder.h). Within a pack today's sound is A in
// half of the pairs and B in the other half (an odd pack's extra pair goes to whichever the seed picks), the pairs that
// get each are shuffled by the seed, and the same seed gives the same pack on any machine.
#include "../tools/ListeningOrder.h"
#include <array>
#include <set>

using namespace vf;

namespace
{
    int countTodayAsA (const std::vector<bool>& order)
    {
        int n = 0;
        for (const bool a : order) n += a ? 1 : 0;
        return n;
    }

    juce::String letters (const std::vector<bool>& order)
    {
        juce::String s;
        for (const bool a : order) s << (a ? "A" : "B");
        return s;
    }
}

class ListeningOrderTests final : public juce::UnitTest
{
public:
    ListeningOrderTests() : juce::UnitTest ("Listening pack A / B order (LISTEN-01)", "Listening") {}

    void runTest() override
    {
        beginTest ("every pack is balanced: today's sound is A in half of its pairs");
        {
            int checked = 0, unbalanced = 0, oddToA = 0, oddToB = 0;
            for (int pairs = 1; pairs <= 40; ++pairs)
                for (uint32_t seed = 0; seed < 200; ++seed)
                {
                    const auto order = listening::todayIsA (pairs, seed);
                    expectEquals ((int) order.size(), pairs);
                    const int a = countTodayAsA (order);
                    if (a != pairs / 2 && a != (pairs + 1) / 2) ++unbalanced;
                    if (pairs % 2 == 1) (a > pairs / 2 ? oddToA : oddToB) += 1;
                    ++checked;
                }
            logMessage ("    " + juce::String (checked) + " packs (1-40 pairs x 200 seeds), " + juce::String (unbalanced)
                        + " unbalanced; odd packs' extra pair: " + juce::String (oddToA) + " A, " + juce::String (oddToB) + " B");
            expectEquals (unbalanced, 0);
            // The extra pair of an odd pack is not always the same letter.
            expect (oddToA > 0 && oddToB > 0);
            expect (listening::todayIsA (0, 1).empty());
        }

        beginTest ("the same seed gives the same pack; other seeds shuffle which pairs get A");
        {
            for (int pairs : { 8, 10, 12 })
                for (uint32_t seed : { 1234u, 2026u, 2027u, 2028u })
                    expect (listening::todayIsA (pairs, seed) == listening::todayIsA (pairs, seed));

            // 8 pairs, 1,000 seeds: every pair position plays today's sound as A in roughly half of the packs (no fixed
            // pattern such as the first half A), and the packs are not all one order.
            std::array<int, 8> perPosition {};
            std::set<juce::String> distinct;
            for (uint32_t seed = 0; seed < 1000; ++seed)
            {
                const auto order = listening::todayIsA (8, seed);
                for (size_t i = 0; i < 8; ++i) perPosition[i] += order[i] ? 1 : 0;
                distinct.insert (letters (order));
            }
            juce::String spread;
            for (const int n : perPosition) spread << n << " ";
            logMessage ("    8 pairs x 1000 seeds: today's sound as A per position " + spread + "; " + juce::String ((int) distinct.size())
                        + " of the 70 balanced orders seen");
            for (const int n : perPosition) expect (n > 400 && n < 600, "position A count " + juce::String (n));
            expectEquals ((int) distinct.size(), 70);    // 8 choose 4: every balanced order occurs

            // Pinned: the order depends only on std::mt19937's raw output (fixed by the standard), not on std::shuffle or
            // a distribution, so these packs are the same on any machine and compiler.
            expectEquals (letters (listening::todayIsA (8, 2027)), juce::String ("BBBABAAA"));
            expectEquals (letters (listening::todayIsA (10, 2028)), juce::String ("BBABAABABA"));
            expectEquals (letters (listening::todayIsA (12, 1234)), juce::String ("BBBBABAAABAA"));
        }

        beginTest ("the README sentence says the order is randomized, with the real counts and the seed");
        {
            const auto order = listening::todayIsA (8, 2027);
            const auto note = listening::orderNote (order, 2027, "before");
            expect (note.contains ("randomized"), note);
            expect (note.contains ("\"before\" is A in 4 of the 8 pairs and B in the other 4"), note);
            expect (note.contains ("seed 2027"), note);
            const auto odd = listening::orderNote (listening::todayIsA (9, 5), 5, "today");
            expect (odd.contains (juce::String (countTodayAsA (listening::todayIsA (9, 5))) + " of the 9 pairs"), odd);
        }

        beginTest ("a pack with unscored pairs (B3's Same) is balanced over the scored pairs only");
        {
            int checked = 0, unbalanced = 0;
            for (uint32_t seed = 0; seed < 500; ++seed)
                for (uint32_t mask = 0; mask < 1024; mask += 37)     // which of 10 pairs are unscored
                {
                    std::vector<bool> unscored;
                    for (int i = 0; i < 10; ++i) unscored.push_back (((mask >> i) & 1u) != 0);
                    const auto order = listening::todayIsAScored (unscored, seed);
                    const auto scored = listening::scoredOnly (order, unscored);
                    const int n = (int) scored.size(), a = countTodayAsA (scored);
                    if ((int) order.size() != 10 || (a != n / 2 && a != (n + 1) / 2)) ++unbalanced;
                    for (size_t i = 0; i < 10; ++i)
                        if (unscored[i] && ! order[i]) ++unbalanced;     // an unscored pair plays today's sound as A
                    ++checked;
                }
            logMessage ("    " + juce::String (checked) + " packs of 10 with 0-10 unscored pairs, " + juce::String (unbalanced) + " unbalanced");
            expectEquals (unbalanced, 0);
        }

        beginTest ("the default seed changes with the pack and the date; --seed and --replace-pack");
        {
            expect (listening::seedFor ("B3", "2026-11-05") == listening::seedFor ("B3", "2026-11-05"));
            expect (listening::seedFor ("B3", "2026-11-05") != listening::seedFor ("B3", "2026-11-06"));
            expect (listening::seedFor ("B3", "2026-11-05") != listening::seedFor ("A3", "2026-11-05"));
            // Ten sittings of the same 10-pair pack on ten days: not all the same layout.
            std::set<juce::String> layouts;
            for (int day = 1; day <= 10; ++day)
                layouts.insert (letters (listening::todayIsA (10, listening::seedFor ("B3", "2026-12-" + juce::String (day).paddedLeft ('0', 2)))));
            logMessage ("    10 days of B3: " + juce::String ((int) layouts.size()) + " distinct layouts");
            expect (layouts.size() >= 8);

            auto& opts = listening::options();
            const auto saved = opts;
            opts.seed = 77u;
            expect (listening::packSeed ("A3") == 77u);
            opts.seed.reset();
            expect (listening::packSeed ("A3") == listening::seedFor ("A3", juce::Time::getCurrentTime().formatted ("%Y-%m-%d")));

            // A folder that already holds a pack is kept unless --replace-pack.
            const auto dir = juce::File::createTempFile ("listen01");
            expect (listening::mayWrite (dir));                                   // does not exist
            dir.createDirectory();
            expect (listening::mayWrite (dir));                                   // empty
            dir.getChildFile ("README.txt").replaceWithText ("x");
            expect (listening::mayWrite (dir));                                   // no key, no audio
            dir.getChildFile (".key.csv").replaceWithText ("pair,A,B\n");
            expect (! listening::mayWrite (dir));
            dir.getChildFile (".key.csv").deleteFile();
            dir.getChildFile ("01 pad - x C.wav").replaceWithText ("x");        // GEN-07: no key, named audio
            expect (! listening::mayWrite (dir));
            opts.replace = true;
            expect (listening::mayWrite (dir));
            opts = saved;
            dir.deleteRecursively();
        }
    }
};

static ListeningOrderTests listeningOrderTests;
