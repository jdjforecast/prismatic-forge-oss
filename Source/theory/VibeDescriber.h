#pragma once

#include "Pattern.h"
#include "Theory.h"
#include "../ai/SoundIntent.h"

namespace vf::theory
{

// "dark reggaeton in F# minor", "happy house chords", "trance arp in A": text -> vibe settings.
// Offline (vocabulary + key parsing); the result is applied to the Vibe parameters and the pattern.
struct VibeDescription
{
    int key = 9;
    Scale scale = Scale::Minor;
    bool keyFromText = false;          // the text named a key; otherwise chosen from the mood
    Genre genre = Genre::Generic;
    Voicing voicing = Voicing::Seventh;
    int chordMode = 2;                 // white keys = degrees: no theory needed
    int patternStyle = -1;             // -1 = no pattern
    int rate = 3;                      // "1/16"
    float swing = 0.0f;
    int source = 0;                    // held keys / chord track
    std::vector<Chord> progression;    // chord track
    vibe::Pattern pattern;             // the style + chord track, ready to publish
    juce::String summary;              // "A minor · Reggaeton · Am F C G · Dembow"
    int bpmHint = 0;                   // suggested tempo (the host owns the tempo)
};

VibeDescription describeVibe (const juce::String& text, uint32_t seed = 1);

} // namespace vf::theory
