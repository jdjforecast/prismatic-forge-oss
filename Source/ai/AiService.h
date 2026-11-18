#pragma once

#include "PatchGenerator.h"
#include "PromptMatch.h"
#include <juce_events/juce_events.h>
#include <atomic>
#include <functional>

namespace vf
{

// Async façade for everything AI (message-thread API, worker-thread jobs). Owned by the processor
// so generation and history survive the editor being closed. Runs 100% on this Mac: no network.
class AiService final : public juce::ChangeBroadcaster
{
public:
    struct Host
    {
        std::function<Patch()> getPatch;                    // message thread
        std::function<void (const Patch&, bool resetMacros)> applyPatch;   // message thread (click-free apply)
        // Re-runs a non-prompt source (sample match, dice); title = the history entry's title.
        std::function<bool (uint32_t seed, const juce::String& title)> rerollExternal;
        // A key / scale named in the prompt ("dark reggaeton in F# minor") sets VIBE Key / Scale (GEN-06).
        std::function<void (int key, int scale)> setVibeKey;
    };

    // The Local AI badge: Ready (green dot) or Working (magenta, pulsing).
    enum class Status { Ready, Working };

    explicit AiService (Host host);
    ~AiService() override;

    // ---- generation (message thread) -----------------------------------------------------
    void generate (const juce::String& prompt, float mutate, uint32_t locks);
    void reroll (float mutate, uint32_t locks);
    void choose (int index);                                // applies variants()[index]
    bool historyBack();
    bool historyForward();
    bool canGoBack() const noexcept    { return historyIndex > 0; }
    bool canGoForward() const noexcept { return historyIndex + 1 < (int) history.size(); }
    // A preset / restored session is now playing; its prompt (if any) becomes the Reroll prompt.
    void noteSoundLoaded (const juce::String& name, const juce::String& summary, Role role, const juce::String& promptText = {},
                          Genre genre = Genre::Generic);
    // Results that did not come from a prompt (sample matching): joins the history, applies the
    // first variant, and makes Reroll call Host::rerollExternal.
    void addExternalResult (const juce::String& title, std::vector<GeneratedPatch> variants,
                            const juce::String& understanding);

    const std::vector<GeneratedPatch>& variants() const noexcept;
    int selected() const noexcept;
    // Changes whenever a different set of variations is current (new result, Back / Forward).
    uint32_t currentSerial() const noexcept;
    bool isBusy() const noexcept { return busy; }
    bool isMultiSound() const noexcept;
    Status status() const noexcept { return currentStatus; }
    juce::String statusText() const;
    juce::String understanding() const noexcept { return understandingText; }
    juce::String lastPrompt() const noexcept { return prompt; }
    juce::String currentSoundName() const noexcept { return currentName; }
    // What the current sound is (Jam mode picks lanes and patterns from it).
    Role soundRole() const noexcept { return currentRole; }
    Genre soundGenre() const noexcept { return currentGenre; }

    // ---- presets ---------------------------------------------------------------------------
    void ensureFactoryPresets (std::function<void (int written)> done);

    // ---- synchronous core (worker threads, tests) ------------------------------------------
    struct Request
    {
        juce::String prompt;
        Patch current;
        bool hasCurrentSound = false;
        juce::String currentSummary;
        Role currentRole = Role::Lead;
        float mutate = 0.35f;
        uint32_t locks = 0;
        uint32_t seed = 1;
        bool normaliseLoudness = true;
        bool guards = true;           // spectral guards on generated sounds (GEN-04; not on tweaks)
        bool reroll = false;          // vary even the first variation
        // B3: with the AI pack's CLAP, A-D are the best prompt matches of 12 candidates and every sound gets its match
        // (GeneratedPatch::match). Off, or without the pack: the generator before B3, bit for bit.
        bool clap = true;
    };

    struct Result
    {
        std::vector<GeneratedPatch> variants;
        ParsedPrompt parsed;
        juce::String understanding;
        bool tweak = false;
        bool reroll = false;          // a reroll keeps VIBE's key (the user may have changed it since the prompt)
        bool judged = false;          // B3: CLAP scored the delivered sounds (every one has a match)
        match::Judge::Timing clapCosts;
    };

    static Result run (const Request& request, const std::atomic<bool>* cancel = nullptr);

   #if VIBEFORGE_TESTS
    void deliverForTests (Result result, const juce::String& text) { deliver (std::move (result), jobCounter, text); }
   #endif

    // Process-wide background pool (created on first use, deleted when the plugin module unloads):
    // AI jobs and offline renders. Jobs must watch a cancel flag so unloading never waits long.
    static juce::ThreadPool& pool();

    // B3: loads the AI pack's CLAP on a worker when it is installed and not loaded (the prompt bar calls it as the user
    // types, so the first prompt does not wait about a second for it). Message thread; returns at once.
    static void warmUpJudge();

    // Runs job (0 .. count-1) on this thread and, when the pool has a thread free, on it too; returns when all are done.
    // A helper that starts late finds the work done and leaves: the caller never waits for a busy pool.
    static void parallel (int count, const std::function<void (int)>& job);

private:
    struct HistoryEntry
    {
        juce::String prompt;
        std::vector<GeneratedPatch> variants;
        int selected = 0;
        juce::String understanding;
        bool external = false;
        bool tweak = false;
        uint32_t serial = 0;
        bool userChose = false;       // the user picked a chip since it arrived
    };

    struct WorkerPool;   // process-wide, shared by every instance, destroyed at module unload

    void startJob (const juce::String& text, uint32_t seed, float mutate, uint32_t locks, bool isReroll);
    void deliver (Result result, int jobId, juce::String text);
    void pushHistory (HistoryEntry entry);
    void applySelected();

    Host host;
    std::vector<HistoryEntry> history;
    int historyIndex = -1;
    int jobCounter = 0;
    uint32_t nextSerial = 1;
    bool busy = false;
    uint32_t rerollCount = 0;
    Status currentStatus = Status::Ready;
    juce::String prompt, understandingText, currentName, currentSummary;
    Role currentRole = Role::Lead;
    Genre currentGenre = Genre::Generic;
    bool hasSound = false;
    std::shared_ptr<std::atomic<bool>> cancelFlag = std::make_shared<std::atomic<bool>> (false);

    JUCE_DECLARE_WEAK_REFERENCEABLE (AiService)
};

} // namespace vf
