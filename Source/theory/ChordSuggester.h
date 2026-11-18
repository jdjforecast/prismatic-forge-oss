#pragma once

#include "Theory.h"
#include "../ai/SoundIntent.h"

namespace vf::theory
{

// Next-chord guide: diatonic + common borrowed chords, scored by functional harmony, a small genre
// progression corpus and voice-leading distance, each with plain-word tags for people who don't
// read theory ("resolve", "tension", "lift", "dark turn", "classic reggaeton move").
struct Suggestion
{
    Chord chord;
    float score = 0.0f;
    juce::StringArray tags;
    juce::String name, roman;
};

// Recognises the chord in a pitch-class mask (the notes currently played). Returns false if the
// notes don't form a triad-based chord.
bool identifyChord (uint16_t mask, int lowestNote, Chord& out);

// history: chords played so far (oldest first). genre shapes which moves are favoured.
std::vector<Suggestion> suggestNext (int key, Scale scale, const std::vector<Chord>& history, Genre genre, int count = 6);

// A 4- or 8-chord progression template for a genre / mood (degrees, may include borrowed chords
// encoded as degree + 10 for bVI, bVII in major).
std::vector<Chord> progressionFor (int key, Scale scale, Genre genre, int length, uint32_t seed);

} // namespace vf::theory
