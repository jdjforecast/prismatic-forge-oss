#pragma once

#include "ClapFrontEnd.h"
#include "ModelHost.h"
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_events/juce_events.h>
#include <array>
#include <atomic>
#include <memory>
#include <optional>

// B3: LAION-CLAP from the AI pack (models/clap_audio.mlmodelc, models/clap_text.mlmodelc, clap/vocab.json,
// clap/merges.txt; tools/ml/convert_clap.py). Text and audio embeddings live in one space: their cosine is the prompt
// match the generator ranks candidates by (CTAG, Cherep et al. 2024) and the prompt bar shows.
//
// Everything here runs on worker threads, never the audio thread: every prediction runs on ModelHost's own worker (one
// thread, so a model is never used from two threads at once) while the caller waits or renders. The first use loads
// ~300 MB (about a second); then the models stay cached until macOS reports memory pressure.
namespace vf::ml::clap
{

constexpr int kDim = 512;
using Embedding = std::array<float, kDim>;

// The pack holds both encoders and the tokenizer, every file checked (else why not, e.g. "Needs the ai pack").
bool available (juce::String* why = nullptr);

// The audio encoder's input for a clip at kSampleRate: channels averaged to mono, then logMel().
std::vector<float> melOf (const juce::AudioBuffer<float>& clip);

// One embedding per log-mel, in order (empty and error set when the model could not run, was cancelled or took longer
// than timeoutMs). Runs on ModelHost's worker; the caller waits.
std::vector<Embedding> embedMels (const std::vector<std::vector<float>>& mels, juce::String* error = nullptr,
                                  const std::atomic<bool>* cancel = nullptr, double timeoutMs = 10000.0);

std::optional<Embedding> embedText (const juce::String& text, juce::String* error = nullptr,
                                    const std::atomic<bool>* cancel = nullptr, double timeoutMs = 10000.0);

// An embedding computed on ModelHost's worker while the caller does something else (renders the next candidates):
// wait() returns it - nullopt on an error, after timeoutMs, or once cancel turns true (the job then finishes on its own
// and is dropped).
struct EmbeddingJob
{
    std::optional<Embedding> wait (const std::atomic<bool>* cancel = nullptr, double timeoutMs = 10000.0);
    juce::WaitableEvent done;
    std::optional<Embedding> result;
    juce::String error;
    double ms = 0.0;                                     // queued -> done
    std::shared_ptr<Job> job;
};
std::shared_ptr<EmbeddingJob> startText (const juce::String& text);
std::shared_ptr<EmbeddingJob> startMel (std::vector<float> mel);

// Loads both models on ModelHost's worker (a tiny prediction each), so the first prompt does not wait for the load.
void warmUp();

float cosine (const Embedding& a, const Embedding& b);

// Costs of the last embedMels call (ms), for VibeForgeSQ.
struct Costs { double predictMs = 0.0, loadMs = 0.0; int clips = 0; };
Costs lastAudioCosts();

} // namespace vf::ml::clap
