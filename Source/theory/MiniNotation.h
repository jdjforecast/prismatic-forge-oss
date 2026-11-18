#pragma once

#include <juce_core/juce_core.h>
#include <array>
#include <cstdint>
#include <vector>

namespace vf::vibe
{

// Pattern language (AL-06): a Tidal-style mini-notation, own parser (Strudel is AGPL). One cycle = one bar (4 beats).
//
//   pattern  := step (" " step)*
//   step     := atom modifier*
//   atom     := word | "~" | "[" pattern "]" | "<" pattern ">" | "{" pattern "}" "%" int
//   modifier := "*" int | "/" int | "(" int "," int ("," int)? ")" | "?" | ":" int
//   word     := kick | snare | hat | ohat | perc | rim | clap | note names | numbers
//
// Steps share their span equally; "[...]" subdivides a step; "<...>" plays one of its steps per cycle, in turn;
// "{...}%n" lays its steps out n per cycle, carrying on across cycles; "*k" repeats a step k times inside it; "/k"
// stretches it over k cycles (each cycle plays the next k-th of it); "(k,n,r)" spreads k hits over n slots (Euclid,
// rotated r); "?" plays a hit half the time; ":v" sets its velocity (1..127). Drum words pick the drum row (bd, sd, cp,
// hh, oh also work); note names (c4, f#2, eb3) and numbers (MIDI notes) are hits of the line's own row.
// Grammar 2 (SEQ-4, the drum editor's Text view) adds "?NN%": the hit plays NN% of the time (1..100). Before it, "?75%"
// was an error, so a line saved with grammar 1 compiles with grammar 1 (an old set's error stays an error).
// Parsing and compiling happen on the message thread; the compiled line is plain data for the audio thread.

constexpr int kLineHits = 256;
constexpr int kLineMaxCycles = 16;
constexpr int kLineMaxChars = 256;               // longer text is refused (and the editor stops there) ...
constexpr int kLineMaxChars2 = 1024;             // ... with grammar 2: a 64-step row written out (SEQ-4's Text view)
constexpr int kLineGrammar = 2;                  // the grammar lines typed now use (1 = AL-06, 2 = SEQ-4 "?NN%")

// Defaulted == compares the floats exactly: "is this the same line", not "is it close".
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wfloat-equal"
struct LineHit
{
    double beat = 0.0;            // in the line's period (0 .. cycles * 4)
    int8_t voice = -1;            // drum row; -1 = the line's own row
    uint8_t note = 0;             // for note names / numbers (MIDI), 0 for drum words
    uint8_t velocity = 100;
    float probability = 1.0f;
    bool operator== (const LineHit&) const = default;
};

struct CompiledLine
{
    int cycles = 0;               // bars before it repeats; 0 = no line (the row plays its grid)
    int count = 0;
    std::array<LineHit, kLineHits> hits {};
    bool active() const noexcept { return cycles > 0 && count > 0; }
    bool operator== (const CompiledLine&) const = default;
};
#pragma clang diagnostic pop

struct ParseResult
{
    bool ok = false;
    juce::String error;           // what is wrong
    int column = 0;               // where (1-based), 0 when ok
    CompiledLine line;
};

// Parses and compiles a line. Empty text compiles to no line (ok).
ParseResult compileLine (const juce::String& text, int grammar = kLineGrammar);

// The drum row a word names (kick 0, snare 1, clap 2, hat 3, ohat 4, perc / rim 5), -1 if none.
int drumWordVoice (const juce::String& word);

// k hits spread over n slots (Bjorklund / Toussaint's Euclidean rhythms: (3,8) = x..x..x.), rotated left by r.
std::vector<bool> euclidRhythm (int k, int n, int r = 0);

} // namespace vf::vibe
