#pragma once

#include "Pattern.h"
#include "../ai/SoundIntent.h"

namespace vf::jam
{

// Jam mode: play chords on the keyboard and the sequencer lanes follow the sound and the tempo.
// The lane that suits the current sound plays the synth (a pad gets the chord lane, a bass the bass
// lane, a pluck the arp lane); one companion lane goes to MIDI out for another instrument.
// Slow sounds get notes they can speak in: leads play long notes, pads hold the chord, and a sound
// whose attack is too slow for the step gets a slower lane.

enum class Band { Slow, Mid, House, Techno, HalfTime, DnB };

Band bandFor (double bpm) noexcept;
const char* bandName (Band b) noexcept;

// Lane that the current sound should play (0 Chords, 1 Bass, 2 Arp, 3 Free).
int laneForRole (Role role) noexcept;

// How slow the sound's amp attack is: 0 instant ... 3 very slow (re-planning only when it changes).
int attackBucket (float attackSeconds) noexcept;

struct Context
{
    Role role = Role::Pad;
    Genre genre = Genre::Generic;
    double bpm = 120.0;
    float attack = 0.003f;                  // amp attack of the current sound, seconds
    int globalRate = 3;                     // the Rate parameter (1/16) - used, but no re-plan on change

    bool operator== (const Context& o) const noexcept
    {
        return role == o.role && genre == o.genre && bandFor (bpm) == bandFor (o.bpm)
            && attackBucket (attack) == attackBucket (o.attack);
    }
};

struct Result
{
    int synthLane = 0;
    int companionLane = 1;                  // -1 = none
    int styles[vibe::kLanes] {};            // style chosen for every lane
    int rates[vibe::kLanes] { -1, -1, -1, -1 };        // lane rate (-1 = the global Rate)
    float minGates[vibe::kLanes] {};                    // lane "long notes" (fraction of a step)
    int drumStyle = 0;                                  // drum lane style (vibe::drumStyleNames order)
    juce::String summary;                   // "Jam · 124 BPM House · synth: Chords (Chord Pump) · MIDI ch 2: Bass (Offbeat Bass)"
};

// Picks the styles for the context (no side effects).
Result plan (const Context& c);

// Applies the plan: lane grids (lanes the user edited keep their grid), enables, outputs, rates.
Result configure (vibe::Sequencer& seq, const Context& c);

} // namespace vf::jam
