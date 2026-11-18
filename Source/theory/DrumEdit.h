#pragma once

#include "Pattern.h"

namespace vf::vibe
{

// The drum editor's operations on a drum lane (SEQ-4, spec 2026-10-14 §4.5). Message thread; the editor records each as
// one undo step.

double drumStepBeats (const DrumLane& d) noexcept;     // the lane's step in beats (1/16 unless its Rate says otherwise)
int drumStepsPerBar (const DrumLane& d) noexcept;      // 16 at 1/16, 12 at 1/8T ...
const char* drumWord (int row) noexcept;               // the pattern-language word of a row: kick, snare, clap, hat, ohat, perc

// ---- Pattern lines and the grid ---------------------------------------------------------------------------------------
// A line typed on `row`, as the grid would hold it. It fits when every hit sits on a step or is an even 2 / 3 / 4 roll
// inside one (one chance; its repeats kRollRepeat as loud, as the grid plays them), every chance is 100 / 75 / 50 / 25 %, no hit is for another row that plays its
// own line, and the pattern it needs is at most 64 steps long.
struct LineFit
{
    bool fits = false;
    int length = 0;               // the pattern's length with it (a whole number of the old length: the other rows repeat)
    int bars = 0;                 // the line's own length in bars before it repeats
    juce::String why;             // why not, in a few words ("a hit between two steps (Kick, bar 1)")
};
LineFit lineFit (const DrumLane& d, int row, const CompiledLine& line);

// Puts `line`, typed on `row`, on the grid: its own row's hits replace that row, hits for other rows join theirs (the louder
// one stays where both have a hit), the other rows repeat to the new length, and the row's line is cleared. Without `round`
// the line must fit (lineFit); the compiled hit times stay the same. With `round` any line goes: a hit off the grid moves to
// the nearest step, a chance to the nearest of 100 / 75 / 50 / 25 %, and a line longer than 64 steps keeps its first bars.
struct GridResult
{
    bool done = false;
    int moved = 0;                // hits that moved to a step or took the nearest chance (round only)
    int dropped = 0;              // hits the grid could not keep: on another hit, past 64 steps, or for a row with its own line
    int length = 0;               // the pattern's length after it
    bool shortened = false;       // the line was longer than 64 steps allow: the grid repeats its first bars sooner
};
GridResult putLineOnGrid (DrumLane& d, int row, const CompiledLine& line, bool round);

// The Text view's line for a grid row: one token per step - "~" a rest, "hat" a hit, ":80" its velocity (100 is left out),
// "[hat:90 hat:79 hat:79]" a roll as it plays (its repeats kRollRepeat as loud), "?" a 50 % chance and "?75%" any other - for
// the pattern's length (a pattern that is not one bar long is written {...}%<steps per bar>, so it repeats as the grid does).
// Empty for a row without hits. A very dense row can give a line compileLine refuses (too long, or more than kLineHits hits).
juce::String rowText (const DrumLane& d, int row);

// Typing on a row in the Text view: empty text clears the row (and its line); text equal to rowText changes nothing; a line
// that fits goes on the grid; any other line stays a line row (it plays instead of the row's grid, as before SEQ-4).
struct TextResult
{
    bool ok = true;               // false: the text does not compile (error, column)
    bool changed = false;
    bool converted = false;       // it went on the grid
    juce::String error;
    int column = 0;
    juce::String why;             // a line row: why the grid cannot hold it
    GridResult grid;
};
TextResult applyRowText (DrumLane& d, int row, const juce::String& text);

// ---- Fills, cells ------------------------------------------------------------------------------------------------------
enum class DrumFill { EveryBeat, Backbeat, OffBeats, Every8th, Every16th, Spread, CopyBar1, Clear };
// Replaces the row (velocity 100, no rolls, chance 100) and clears its line; Spread lays k hits over every n steps (Euclid);
// Copy bar 1 copies the row's first bar (its rolls and chances too) to every bar. Returns false when it does nothing: Copy
// bar 1 on a one-bar pattern or on a row that plays a line (its grid is not what plays).
bool fillRow (DrumLane& d, int row, DrumFill fill, int k = 0, int n = 0);
// A hit on a cell (velocity 0 clears it); a new hit has no roll and chance 100.
void setCell (DrumLane& d, int row, int step, uint8_t velocity);
// A chip painting (or the Eraser erasing) one cell, or a chip dropped on it: a new hit at velocity 100 where there is none
// (a hit already there stays as it is), the Eraser clears a hit; a row that plays a line refuses. Returns whether it changed.
bool paintCell (DrumLane& d, int row, int step, bool erase);

} // namespace vf::vibe
