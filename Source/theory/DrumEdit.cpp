#include "DrumEdit.h"
#include "VibeEngine.h"
#include <algorithm>
#include <numeric>
#include <vector>

namespace vf::vibe
{

namespace
{
    constexpr double kEps = 1.0e-6;                       // in steps: compiled beats are exact sums of fractions
    constexpr int kChances[] { 100, 75, 50, 25 };         // the grid's chances (the step menu's)

    struct Cell
    {
        uint8_t vel = 0, roll = 0, chance = 100;
        bool operator== (const Cell&) const = default;
    };

    struct StepHit { int target = 0; double pos = 0.0; uint8_t vel = 100; float prob = 1.0f; };   // pos in steps

    bool exactChance (float p, int& out) noexcept
    {
        for (int c : kChances)
            if (std::abs (p - (float) c / 100.0f) < 1.0e-4f) { out = c; return true; }
        return false;
    }

    int nearestChance (float p) noexcept
    {
        int best = 100;
        for (int c : kChances)
            if (std::abs (p - (float) c / 100.0f) < std::abs (p - (float) best / 100.0f)) best = c;
        return best;
    }

    juce::String rowName (int row) { return drumVoiceName (row); }

    // How loud a roll's repeats play (DrumMachine: the hit's velocity x kRollRepeat, no groove).
    uint8_t rollRepeat (uint8_t vel) noexcept { return (uint8_t) juce::jlimit (1, 127, (int) std::lround ((float) vel * kRollRepeat)); }

    // The line as grid cells over its own length (bars x steps per bar), per row it plays. `exact` is false as soon as a hit
    // or a step's hits are not what a cell holds; with `round` they are placed at the nearest step instead (and counted).
    struct Laid
    {
        int steps = 0;
        std::array<std::vector<Cell>, kDrumVoices> cells;
        std::array<bool, kDrumVoices> used {};
        bool exact = true;
        juce::String why;
        int moved = 0, dropped = 0;
    };

    Laid layOut (const DrumLane& d, int row, const CompiledLine& line, bool round)
    {
        Laid out;
        const double sb = drumStepBeats (d);
        out.steps = std::max (1, line.cycles) * drumStepsPerBar (d);
        for (auto& c : out.cells)
            c.assign ((size_t) out.steps, Cell {});
        auto notExact = [&out] (const juce::String& why)
        {
            if (out.exact) out.why = why;
            out.exact = false;
        };

        std::vector<StepHit> hits;
        for (int i = 0; i < line.count; ++i)
        {
            const auto& h = line.hits[(size_t) i];
            const int target = h.voice >= 0 ? juce::jlimit (0, kDrumVoices - 1, (int) h.voice) : row;
            if (target != row && d.lines[(size_t) target].active())
            {
                notExact ("it has hits for " + rowName (target) + ", which plays its own line");
                ++out.dropped;
                continue;
            }
            hits.push_back ({ target, h.beat / sb, h.velocity, h.probability });
        }
        std::stable_sort (hits.begin(), hits.end(), [] (const StepHit& a, const StepHit& b)
                          { return a.target != b.target ? a.target < b.target : a.pos < b.pos; });

        std::vector<StepHit> loose;                       // hits no cell holds as they are (round places them one by one)
        for (size_t i = 0; i < hits.size();)
        {
            const int target = hits[i].target;
            const int step = (int) std::floor (hits[i].pos + kEps);
            size_t j = i;
            while (j < hits.size() && hits[j].target == target && (int) std::floor (hits[j].pos + kEps) == step)
                ++j;
            const int count = (int) (j - i);
            const auto& first = hits[i];
            // One hit on the step, or 2 / 3 / 4 evenly inside it with one chance (a roll). A roll's repeats must be typed as
            // the grid plays them (kRollRepeat as loud as its hit: [hat hat:88 hat:88]); hat*3 is three equal hits, a line.
            bool even = count <= 4 && step < out.steps, rollVelocity = true;
            for (size_t m = i; m < j && even; ++m)
            {
                even = std::abs (hits[m].pos - (double) step - (double) (m - i) / (double) count) < kEps
                    && std::abs (hits[m].prob - first.prob) < 1.0e-6f;
                rollVelocity = rollVelocity && hits[m].vel == (m == i ? first.vel : rollRepeat (first.vel));
            }
            int chance = 100;
            const bool chanceOk = exactChance (first.prob, chance);
            const auto bar = juce::String (step / drumStepsPerBar (d) + 1);
            if (! even)
            {
                notExact (count > 4 ? "more than 4 " + rowName (target).toLowerCase() + " hits in one step (bar " + bar + ")"
                                    : "a " + rowName (target).toLowerCase() + " hit between two steps (bar " + bar + ")");
                loose.insert (loose.end(), hits.begin() + (std::ptrdiff_t) i, hits.begin() + (std::ptrdiff_t) j);
            }
            else
            {
                if (! rollVelocity)
                {
                    notExact ("a " + rowName (target).toLowerCase() + " roll with equal hits (bar " + bar + "): the grid plays a roll's repeats "
                              + juce::String (juce::roundToInt (kRollRepeat * 100.0f)) + "% as loud");
                    out.moved += count - 1;
                }
                if (! chanceOk)
                {
                    notExact ("a " + juce::String (first.prob * 100.0f, 1) + "% chance (the grid has 100, 75, 50 and 25%)");
                    chance = nearestChance (first.prob);
                    out.moved += count;
                }
                out.cells[(size_t) target][(size_t) step] = { first.vel, (uint8_t) (count >= 2 ? count : 0), (uint8_t) chance };
                out.used[(size_t) target] = true;
            }
            i = j;
        }
        if (round)
            for (const auto& h : loose)
            {
                const int step = (int) std::floor (h.pos + 0.5) % out.steps;
                auto& c = out.cells[(size_t) h.target][(size_t) step];
                if (c.vel == 0)
                {
                    c = { h.vel, 0, (uint8_t) nearestChance (h.prob) };
                    out.used[(size_t) h.target] = true;
                    if (std::abs (h.pos - (double) step) > kEps) ++out.moved;
                }
                else
                {
                    c.vel = std::max (c.vel, h.vel);      // two hits on one step: the louder one stays
                    ++out.dropped;
                }
            }
        return out;
    }

    // The shortest number of steps the laid-out line repeats in (it divides its length).
    int periodOf (const Laid& l)
    {
        for (int q = 1; q < l.steps; ++q)
        {
            if (l.steps % q != 0)
                continue;
            bool same = true;
            for (int t = 0; t < kDrumVoices && same; ++t)
                if (l.used[(size_t) t])
                    for (int s = q; s < l.steps && same; ++s)
                        same = l.cells[(size_t) t][(size_t) s] == l.cells[(size_t) t][(size_t) (s % q)];
            if (same)
                return q;
        }
        return l.steps;
    }

    void clearLine (DrumLane& d, int row)
    {
        d.lineText[(size_t) row] = {};
        d.lines[(size_t) row] = {};
        d.lineGrammar[(size_t) row] = (uint8_t) kLineGrammar;
    }

    void clearRow (DrumLane& d, int row)
    {
        d.vel[(size_t) row].fill (0);
        d.roll[(size_t) row].fill (0);
        d.chance[(size_t) row].fill (100);
    }
}

double drumStepBeats (const DrumLane& d) noexcept
{
    return d.rate >= 0 ? VibeEngine::rateToBeats (d.rate) : 0.25;
}

int drumStepsPerBar (const DrumLane& d) noexcept
{
    return std::max (1, (int) std::lround (4.0 / drumStepBeats (d)));
}

const char* drumWord (int row) noexcept
{
    static const char* words[kDrumVoices] { "kick", "snare", "clap", "hat", "ohat", "perc" };
    return words[juce::jlimit (0, kDrumVoices - 1, row)];
}

LineFit lineFit (const DrumLane& d, int row, const CompiledLine& line)
{
    LineFit f;
    row = juce::jlimit (0, kDrumVoices - 1, row);
    if (! line.active())
    {
        f.why = "the line has no hits";
        return f;
    }
    f.bars = line.cycles;
    const auto laid = layOut (d, row, line, false);
    if (! laid.exact)
    {
        f.why = laid.why;
        return f;
    }
    const int length = juce::jlimit (1, kMaxSteps, d.length);
    const int need = std::lcm (length, periodOf (laid));
    if (need > kMaxSteps)
    {
        f.why = juce::String (line.cycles) + (line.cycles == 1 ? " bar" : " bars") + " against the " + juce::String (length)
              + "-step pattern needs " + juce::String (need) + " steps (the grid holds 64)";
        return f;
    }
    f.fits = true;
    f.length = need;
    return f;
}

GridResult putLineOnGrid (DrumLane& d, int row, const CompiledLine& line, bool round)
{
    GridResult r;
    row = juce::jlimit (0, kDrumVoices - 1, row);
    if (! line.active())
        return r;
    const auto laid = layOut (d, row, line, round);
    if (! laid.exact && ! round)
        return r;
    const int oldLength = juce::jlimit (1, kMaxSteps, d.length);
    int length = std::lcm (oldLength, periodOf (laid));
    if (length > kMaxSteps)
    {
        if (! round)
            return r;
        length = (kMaxSteps / oldLength) * oldLength;     // the line's first bars; the other rows still repeat whole
        r.shortened = true;
        for (int t = 0; t < kDrumVoices; ++t)
            if (laid.used[(size_t) t])
                for (int s = length; s < laid.steps; ++s)
                    if (laid.cells[(size_t) t][(size_t) s].vel > 0) ++r.dropped;
    }

    // The other rows repeat to the new length (they sound the same: the grid already repeated every oldLength steps).
    for (int k = oldLength; k < length; ++k)
        for (int v = 0; v < kDrumVoices; ++v)
        {
            d.vel[(size_t) v][(size_t) k] = d.vel[(size_t) v][(size_t) (k % oldLength)];
            d.roll[(size_t) v][(size_t) k] = d.roll[(size_t) v][(size_t) (k % oldLength)];
            d.chance[(size_t) v][(size_t) k] = d.chance[(size_t) v][(size_t) (k % oldLength)];
        }
    // The line's row: exactly its hits. Other rows: the line's hits join theirs.
    clearRow (d, row);
    for (int t = 0; t < kDrumVoices; ++t)
    {
        if (t != row && ! laid.used[(size_t) t])
            continue;
        for (int k = 0; k < length; ++k)
        {
            const auto& c = laid.cells[(size_t) t][(size_t) (k % laid.steps)];
            if (c.vel == 0)
                continue;
            auto& vel = d.vel[(size_t) t][(size_t) k];
            if (vel > 0)
            {
                ++r.dropped;                              // a hit was there already: the louder one stays
                if (c.vel <= vel)
                    continue;
            }
            vel = c.vel;
            d.roll[(size_t) t][(size_t) k] = c.roll;
            d.chance[(size_t) t][(size_t) k] = c.chance;
        }
    }
    d.length = length;
    clearLine (d, row);
    d.edited = true;
    r.done = true;
    r.moved = laid.moved;
    r.dropped += laid.dropped;
    r.length = length;
    return r;
}

juce::String rowText (const DrumLane& d, int row)
{
    row = juce::jlimit (0, kDrumVoices - 1, row);
    const int length = juce::jlimit (1, kMaxSteps, d.length);
    const juce::String word (drumWord (row));
    juce::StringArray tokens;
    bool any = false;
    for (int s = 0; s < length; ++s)
    {
        const int vel = d.vel[(size_t) row][(size_t) s];
        const int chance = d.chance[(size_t) row][(size_t) s];
        if (vel == 0 || chance == 0)
        {
            tokens.add ("~");
            continue;
        }
        any = true;
        auto hit = [&word] (int v) { return v != 100 ? word + ":" + juce::String (v) : word; };
        auto token = hit (vel);
        if (const int roll = d.roll[(size_t) row][(size_t) s]; roll >= 2)   // a roll as it plays: [hat:90 hat:79 hat:79]
        {
            juce::StringArray repeats { token };
            for (int k = 1; k < roll; ++k)
                repeats.add (hit (rollRepeat ((uint8_t) vel)));
            token = "[" + repeats.joinIntoString (" ") + "]";
        }
        if (chance < 100)
            token << (chance == 50 ? juce::String ("?") : "?" + juce::String (chance) + "%");
        tokens.add (token);
    }
    if (! any)
        return {};
    const int perBar = drumStepsPerBar (d);
    const auto body = tokens.joinIntoString (" ");
    return length == perBar ? body : "{" + body + "}%" + juce::String (perBar);
}

TextResult applyRowText (DrumLane& d, int row, const juce::String& textIn)
{
    TextResult r;
    row = juce::jlimit (0, kDrumVoices - 1, row);
    const auto text = textIn.trim();
    const bool lineRow = d.lines[(size_t) row].active();
    if (text == (lineRow ? d.lineText[(size_t) row] : rowText (d, row)))
        return r;
    auto clear = [&]
    {
        clearRow (d, row);
        clearLine (d, row);
        d.edited = true;
        r.changed = true;
        return r;
    };
    if (text.isEmpty())
        return clear();
    const auto compiled = compileLine (text, kLineGrammar);
    if (! compiled.ok)
    {
        r.ok = false;
        r.error = compiled.error;
        r.column = compiled.column;
        return r;
    }
    if (! compiled.line.active())                         // rests only
        return clear();
    const auto fit = lineFit (d, row, compiled.line);
    if (fit.fits)
    {
        r.grid = putLineOnGrid (d, row, compiled.line, false);
        r.changed = r.converted = r.grid.done;
        return r;
    }
    d.lineText[(size_t) row] = text;
    d.lines[(size_t) row] = compiled.line;
    d.lineGrammar[(size_t) row] = (uint8_t) kLineGrammar;
    d.edited = true;
    r.changed = true;
    r.why = fit.why;
    return r;
}

bool fillRow (DrumLane& d, int row, DrumFill fill, int k, int n)
{
    row = juce::jlimit (0, kDrumVoices - 1, row);
    const int length = juce::jlimit (1, kMaxSteps, d.length);
    if (fill == DrumFill::CopyBar1)
    {
        const int perBar = drumStepsPerBar (d);
        if (length <= perBar || d.lines[(size_t) row].active())          // a line row's grid is not what plays
            return false;
        for (int s = perBar; s < length; ++s)
        {
            d.vel[(size_t) row][(size_t) s] = d.vel[(size_t) row][(size_t) (s % perBar)];
            d.roll[(size_t) row][(size_t) s] = d.roll[(size_t) row][(size_t) (s % perBar)];
            d.chance[(size_t) row][(size_t) s] = d.chance[(size_t) row][(size_t) (s % perBar)];
        }
        d.edited = true;
        return true;
    }
    clearRow (d, row);
    clearLine (d, row);
    d.edited = true;
    const double sb = drumStepBeats (d);
    // A step whose time is offset + a whole number of `every` beats.
    auto on = [sb] (int s, double every, double offset)
    {
        const double q = ((double) s * sb - offset) / every;
        return q > -kEps && std::abs (q - std::round (q)) < kEps;
    };
    std::vector<bool> spread;
    if (fill == DrumFill::Spread)
    {
        n = juce::jlimit (1, 32, n);
        spread = euclidRhythm (juce::jlimit (0, n, k), n);
    }
    for (int s = 0; s < length; ++s)
    {
        bool hit = false;
        switch (fill)
        {
            case DrumFill::EveryBeat: hit = on (s, 1.0, 0.0); break;
            case DrumFill::Backbeat:  hit = on (s, 2.0, 1.0); break;          // beats 2 and 4
            case DrumFill::OffBeats:  hit = on (s, 1.0, 0.5); break;          // the "and" between beats
            case DrumFill::Every8th:  hit = on (s, 0.5, 0.0); break;
            case DrumFill::Every16th: hit = on (s, 0.25, 0.0); break;
            case DrumFill::Spread:    hit = spread[(size_t) (s % n)]; break;
            case DrumFill::CopyBar1:
            case DrumFill::Clear:     break;
        }
        if (hit)
            d.vel[(size_t) row][(size_t) s] = 100;
    }
    return true;
}

bool paintCell (DrumLane& d, int row, int step, bool erase)
{
    row = juce::jlimit (0, kDrumVoices - 1, row);
    step = juce::jlimit (0, kMaxSteps - 1, step);
    const int vel = d.vel[(size_t) row][(size_t) step];
    if (d.lines[(size_t) row].active() || (erase ? vel == 0 : vel > 0))
        return false;
    setCell (d, row, step, erase ? 0 : 100);
    return true;
}

void setCell (DrumLane& d, int row, int step, uint8_t velocity)
{
    row = juce::jlimit (0, kDrumVoices - 1, row);
    step = juce::jlimit (0, kMaxSteps - 1, step);
    auto& vel = d.vel[(size_t) row][(size_t) step];
    if (velocity == 0 || vel == 0)
    {
        d.roll[(size_t) row][(size_t) step] = 0;
        d.chance[(size_t) row][(size_t) step] = 100;
    }
    vel = velocity;
    d.edited = true;
}

} // namespace vf::vibe
