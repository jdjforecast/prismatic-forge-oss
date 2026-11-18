#pragma once

#include "ModelHost.h"
#include <atomic>
#include <vector>

// Audio -> notes (B2) with Spotify's Basic Pitch (Apache-2.0, ICASSP 2022; its own Core ML model from the AI pack). The
// windowing (2 s windows, 30 frames of overlap) and the note decoding (onset peaks, frame energy, the "melodia" pass)
// follow basic_pitch/inference.py and note_creation.py (Copyright 2022 Spotify AB, Apache License 2.0): see the NOTICE
// in the AI pack and docs/THIRD_PARTY.md. Worker threads only.
namespace vf::ml::transcribe
{

struct Note
{
    double start = 0.0, end = 0.0;     // seconds
    int pitch = 60;                    // MIDI
    float amplitude = 0.0f;            // 0..1 (mean frame activation): velocity = 127 x amplitude
};

// Defaults tuned on our own synth's phrases (VibeForgeSQ --only notes, 2026-10-14): Basic Pitch's own 0.5 / 0.3 / melodia
// read a bright sound's partials and a long note's decay as extra notes (note F 0.73); 0.6 / 0.4 / no melodia pass: 0.84.
struct Options
{
    float onsetThreshold = 0.6f, frameThreshold = 0.4f;
    float minNoteMs = 127.7f;
    int minPitch = 21, maxPitch = 108;
    bool inferOnsets = true, melodiaTrick = false;
    ComputeUnits units = ComputeUnits::All;

    // For chords (AL-05 with the AI pack): recall matters more than a stray note, so Basic Pitch's own settings
    // (0.5 / 0.3 / melodia): 93 % of the bars on the maintainer's 10 loops against 57 % with the note settings.
    static Options forChords() { Options o; o.onsetThreshold = 0.5f; o.frameThreshold = 0.3f; o.melodiaTrick = true; return o; }
};

struct Result
{
    bool ok = false;
    juce::String error;
    std::vector<Note> notes;           // by start time
    double modelMs = 0.0, totalMs = 0.0;
};

// The Basic Pitch model of the installed AI pack ("Needs the AI pack" otherwise).
juce::File basicPitchModel (juce::String* error = nullptr);

// Mono audio at any rate (resampled to 22.05 kHz here).
Result transcribe (const float* mono, int count, double sampleRate, const juce::File& model, const Options& options = {},
                   const std::atomic<bool>* cancel = nullptr);

} // namespace vf::ml::transcribe
