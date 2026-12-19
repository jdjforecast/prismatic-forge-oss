#pragma once

#include "PatchGenerator.h"
#include <atomic>
#include <map>
#include <memory>
#include <optional>

namespace vf
{

// B3: the prompt match of generated sounds, with the AI pack's LAION-CLAP (ml/ClapJudge): the cosine of a sound's audio
// embedding and the prompt's text embedding. The generator ranks its candidates by it (GenerateOptions::judge) and the
// prompt bar shows it per variation. Worker threads only: it renders.
namespace match
{
    // English words for what the parser understood of one sound (CLAP's text encoder knows English only, so a Spanish
    // prompt is judged by these alone): its strongest adjectives, moods, style, genre and sound type,
    // e.g. "dark squelchy acid techno synth bass".
    juce::String describe (const SoundIntent& intent);

    // The text a sound is judged against: describe() for a Spanish prompt; describe() and the words as typed for an
    // English one (their two embeddings averaged).
    struct PromptText { juce::String described, typed; };
    PromptText textFor (const SoundIntent& intent, const juce::String& typed);

    class Judge
    {
    public:
        // Everything the judge does for one generation (text, renders, CLAP, final scores) must finish within this from
        // make(); past it, or once cancelled, the queued predictions are dropped and nothing is scored: A-D stay what the
        // generator makes without a judge. A first prompt loads both models (~0.6-0.9 s on the M4).
        static constexpr double kBudgetMs = 4000.0;

        // Null without the AI pack's CLAP (always in a build without the model code, VF_WITH_ML=0). Starts the
        // single-sound prompt's text embedding on ModelHost's worker at once.
        // engineVersion: the set's engine (the sounds are rendered with it, as the guards do).
        static std::unique_ptr<Judge> make (const ParsedPrompt& prompt, const juce::String& text, float engineVersion,
                                            const std::atomic<bool>* cancel);

        // GenerateOptions::judge: renders each sound's guard test (side by side), takes its diversity features from that
        // render, embeds it, and sets match. Sounds stay unscored (NaN) when CLAP fails or the job is cancelled.
        void score (std::vector<GeneratedPatch>& sounds);

        // The delivered sounds' match, after the guards and loudness matching. A sound scored before whose patch differs
        // only in level keeps its embedding (clips are loudness-normalised before CLAP); the others are rendered again.
        void finish (std::vector<GeneratedPatch>& sounds);

        // Costs of this generation (ms), for VibeForgeSQ.
        struct Timing { double text = 0.0, render = 0.0, embed = 0.0, finish = 0.0; int rendered = 0, reused = 0; };
        Timing timing() const;

    private:
        Judge() = default;
        std::optional<std::array<float, 512>> textEmbedding (const SoundIntent& intent);
        void embed (std::vector<GeneratedPatch*>& sounds, bool setFeatures);
        double remaining() const;                        // ms to the deadline
        bool over() const;                               // past it, cancelled, or a prediction failed

        ParsedPrompt prompt;
        juce::String typed;
        float engine = 0.0f;
        const std::atomic<bool>* cancel = nullptr;
        double deadline = 0.0;
        bool expired = false;
        struct Pending;
        std::shared_ptr<Pending> pending;                    // the single-sound prompt's text, on ModelHost's worker
        std::map<juce::String, std::array<float, 512>> texts;   // by PromptText
        struct Scored { Patch patch; std::array<float, 512> audio; float peakDb; };   // peak at its own Patch Level
        std::vector<Scored> scored;
        Timing costs;
    };
}

} // namespace vf
