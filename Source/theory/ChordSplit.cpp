#include "ChordSplit.h"
#include <algorithm>
#include <climits>
#include <cstdlib>

namespace vf::theory
{

namespace
{
    // Total movement from the previous voicing: voice by voice when both have as many notes, otherwise every note to
    // its nearest previous note (and back, so a dropped or added voice counts too).
    int movement (const int* a, int na, const int* b, int nb) noexcept
    {
        if (na == nb)
        {
            int sum = 0;
            for (int i = 0; i < na; ++i) sum += std::abs (a[i] - b[i]);
            return sum;
        }
        auto nearest = [] (int x, const int* v, int n)
        {
            int best = INT_MAX;
            for (int i = 0; i < n; ++i) best = std::min (best, std::abs (x - v[i]));
            return best;
        };
        int sum = 0;
        for (int i = 0; i < na; ++i) sum += nearest (a[i], b, nb);
        for (int i = 0; i < nb; ++i) sum += nearest (b[i], a, na);
        return sum;
    }
}

ChordSplit splitChord (const int* notesIn, int count, const int* previous, int previousCount, SplitRange range, bool withSub) noexcept
{
    ChordSplit out;
    int notes[16];
    int n = 0;
    for (int i = 0; i < count && n < 16; ++i)
        if (notesIn[i] >= 0 && notesIn[i] < 128)
            notes[n++] = notesIn[i];
    std::sort (notes, notes + n);
    n = (int) (std::unique (notes, notes + n) - notes);
    if (n == 0)
        return out;

    out.bass = notes[0];
    if (withSub && out.bass >= 12)
        out.sub = out.bass - 12;
    int top = n;
    if (n >= 3 && notes[n - 1] - notes[n - 2] > 12)
    {
        out.lead = notes[n - 1];
        top = n - 1;
    }

    // The chord's pitch classes, in the order they were held from the bottom: the notes between bass and lead, or all
    // of them when fewer than two classes are left there.
    int pcs[ChordSplit::kMax];
    int np = 0;
    auto addPc = [&] (int note)
    {
        const int pc = note % 12;
        for (int i = 0; i < np; ++i) if (pcs[i] == pc) return;
        if (np < ChordSplit::kMax) pcs[np++] = pc;
    };
    for (int i = 1; i < top; ++i) addPc (notes[i]);
    if (np < 2)
    {
        np = 0;
        for (int i = 0; i < n; ++i) addPc (notes[i]);
    }
    std::sort (pcs, pcs + np);

    // Candidates: each inversion as a close voicing (ascending, under an octave between neighbours), at every octave
    // whose lowest note is inside the range. Pick the least movement from the previous chord; without one, the voicing
    // whose middle is nearest the middle of the range. A range too narrow for the chord keeps the lowest placement.
    // The bass stays the lowest voice: the chord starts above it.
    const int lo = std::clamp (std::max (range.lo, out.bass + 1), 0, 127), hi = std::clamp (std::max (range.hi, lo), 0, 127);
    int best[ChordSplit::kMax], candidate[ChordSplit::kMax];
    int bestCost = INT_MAX, bestOverflow = INT_MAX;
    for (int inv = 0; inv < np; ++inv)
    {
        const int firstPc = pcs[inv];
        int start = lo + ((firstPc - lo % 12) + 12) % 12;          // lowest note of this class at or above lo
        for (; start <= hi; start += 12)
        {
            candidate[0] = start;
            for (int i = 1; i < np; ++i)
            {
                const int pc = pcs[(inv + i) % np];
                int note = candidate[i - 1] + ((pc - candidate[i - 1] % 12) + 12) % 12;
                if (note == candidate[i - 1]) note += 12;
                candidate[i] = note;
            }
            const int overflow = std::max (0, candidate[np - 1] - hi);
            int cost;
            if (previousCount > 0)
                cost = movement (candidate, np, previous, previousCount);
            else
                cost = std::abs ((candidate[0] + candidate[np - 1]) - (lo + hi));
            // Inside the range first; then least movement; ties keep the lower voicing.
            if (overflow < bestOverflow || (overflow == bestOverflow && cost < bestCost))
            {
                bestOverflow = overflow;
                bestCost = cost;
                std::copy (candidate, candidate + np, best);
            }
        }
    }
    if (bestCost == INT_MAX)                                          // range under one note: the classes from lo up
    {
        for (int i = 0; i < np; ++i)
            best[i] = lo + ((pcs[i] - lo % 12) + 12) % 12;
        std::sort (best, best + np);
    }
    std::copy (best, best + np, out.chord);
    out.chordCount = np;
    return out;
}

} // namespace vf::theory
