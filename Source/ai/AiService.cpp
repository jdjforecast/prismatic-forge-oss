#include "AiService.h"
#include "../ml/ModelHost.h"
#include "../ml/ClapJudge.h"
#include "StyleCatalog.h"
#include "../presets/PresetManager.h"
#include "../render/Guards.h"
#include "../render/OfflineRenderer.h"
#include <cmath>
#include <limits>
#include <mutex>

namespace vf
{

// One small, low-priority pool shared by every plugin instance in the process. It is never joined
// when an instance goes away (that could block the message thread on a long render); JUCE deletes
// it when the plugin module unloads. Jobs watch their cancel flags.
struct AiService::WorkerPool : public juce::DeletedAtShutdown
{
    juce::ThreadPool pool { juce::ThreadPoolOptions{}
                                .withThreadName ("Prismatic Forge AI")
                                .withNumberOfThreads (2)
                                .withDesiredThreadPriority (juce::Thread::Priority::low) };
    ~WorkerPool() override { instance = nullptr; }
    static inline WorkerPool* instance = nullptr;
};

juce::ThreadPool& AiService::pool()
{
    static std::mutex m;
    std::lock_guard<std::mutex> lock (m);
    if (WorkerPool::instance == nullptr)
        WorkerPool::instance = new WorkerPool();
    return WorkerPool::instance->pool;
}

void AiService::parallel (int count, const std::function<void (int)>& job)
{
    if (count <= 0)
        return;
    struct State
    {
        std::atomic<int> next { 0 }, done { 0 };
        int count = 0;
        const std::function<void (int)>* job = nullptr;   // only called for a claimed index, while the caller waits
        juce::WaitableEvent finished;
    };
    auto state = std::make_shared<State>();
    state->count = count;
    state->job = &job;
    auto work = [] (State& s)
    {
        for (int i = s.next++; i < s.count; i = s.next++)
        {
            (*s.job) (i);
            if (++s.done == s.count)
                s.finished.signal();
        }
    };
    if (count > 1)
        pool().addJob ([state, work] { work (*state); });
    work (*state);
    state->finished.wait();                               // items the helper is still on
}

namespace
{

    const std::vector<GeneratedPatch>& emptyVariants()
    {
        static const std::vector<GeneratedPatch> none;
        return none;
    }

    // "A minor · 95 BPM" when the prompt names them.
    juce::String musicText (const ParsedPrompt& p)
    {
        juce::StringArray parts;
        const auto& keys = spec (P::VibeKey).choices;
        const auto& scales = spec (P::VibeScale).choices;
        if (p.key >= 0 && p.key < keys.size())
            parts.add (keys[p.key] + (p.scale >= 0 && p.scale < scales.size() ? " " + scales[p.scale].toLowerCase() : juce::String()));
        if (p.bpm > 0)
            parts.add (juce::String (p.bpm) + " BPM");
        return parts.joinIntoString (juce::String::fromUTF8 (" \xc2\xb7 "));
    }

    juce::String describeSounds (const ParsedPrompt& p, const std::vector<GeneratedPatch>& v);

    juce::String describe (const ParsedPrompt& p, const std::vector<GeneratedPatch>& v)
    {
        const auto sounds = describeSounds (p, v);
        const auto music = musicText (p);
        if (music.isEmpty()) return sounds;
        return sounds.isEmpty() ? music : sounds + juce::String::fromUTF8 (" \xc2\xb7 ") + music;
    }

    juce::String describeSounds (const ParsedPrompt& p, const std::vector<GeneratedPatch>& v)
    {
        if (p.tweak && ! p.sounds.empty())
            return p.sounds.front().summary();
        if (p.kit)
            return "Drum kit: " + juce::String ((int) v.size()) + " pieces";
        if (p.multi)
        {
            juce::StringArray names;
            for (const auto& g : v)
                if (! g.label.endsWith (" 2")) names.add (g.name);
            return juce::String ((int) names.size()) + " sounds: " + names.joinIntoString (juce::String::fromUTF8 (" \xc2\xb7 "));
        }
        return p.sounds.empty() ? juce::String() : p.sounds.front().summary();
    }
}

AiService::AiService (Host h) : host (std::move (h))
{
    // The model host first, then the pool: JUCE deletes them in reverse, so at shutdown the pool's jobs (which may be
    // inside ModelHost::predictNow) finish before the model host goes (review 2026-10-14 I2).
    ml::ModelHost::shared();
    pool();   // created on the message thread
}

AiService::~AiService()
{
    cancelFlag->store (true);      // running jobs stop early; their results are dropped (weak ref)
}

//==============================================================================
AiService::Result AiService::run (const Request& req, const std::atomic<bool>* cancel)
{
    Result result;
    result.reroll = req.reroll;
    result.parsed = prompt::parse (req.prompt, req.hasCurrentSound);

    if (result.parsed.tweak && ! result.parsed.sounds.empty())
    {
        const auto& t = result.parsed.sounds.front();
        GeneratedPatch g;
        g.patch = generator::tweak (req.current, t.tweakDim, t.tweakDirection, t.tweakAmount, req.currentRole);
        g.role = req.currentRole;
        g.intent = t;
        g.label = "Tweak";
        g.summary = t.summary();
        g.name = juce::String (t.tweakDirection > 0 ? "More " : "Less ") + juce::String (dimInfo()[(size_t) t.tweakDim].display).toLowerCase();
        if (req.normaliseLoudness)
        {
            // Brighter / grittier / wetter changes loudness: the tweak lands where the current sound plays (a variant
            // lowered to its siblings' level stays there), never above the target.
            const auto phrase = offline::phraseFor (g.role);
            const float now = offline::loudnessDb (offline::render (req.current, phrase), phrase.sampleRate);
            offline::matchLoudness (g.patch, g.role, now > -60.0f ? std::min (offline::kTargetLoudness, now) : offline::kTargetLoudness);
        }
        result.variants.push_back (g);
        result.tweak = true;
    }
    else
    {
        // B3: the AI pack's CLAP judges the candidates (single-sound prompts) and scores what is delivered.
        auto judge = req.clap ? match::Judge::make (result.parsed, req.prompt, req.current[P::EngineVersion], cancel) : nullptr;
        GenerateOptions options;
        options.mutate = req.mutate;
        options.seed = req.seed;
        options.reroll = req.reroll;
        options.locks = req.locks;
        options.current = &req.current;
        // Spectral guards (GEN-04): silence, NaN, mud, piercing, transient, kick attack, sub mono, fixed where they fail;
        // a silent or broken sound is made again.
        if (req.guards)
        {
            options.check = [&req, cancel] (GeneratedPatch& g, int)   // thread-safe: reads req, writes only g
            {
                g.patch[P::EngineVersion] = req.current[P::EngineVersion];
                return (cancel != nullptr && cancel->load()) || ! guards::run (g, req.locks, cancel).reject();
            };
            options.parallel = [] (int count, const std::function<void (int)>& job) { parallel (count, job); };
        }
        if (judge != nullptr && ! result.parsed.multi)
            options.judge = [&judge] (std::vector<GeneratedPatch>& sounds) { judge->score (sounds); };
        result.variants = generator::generate (result.parsed, options);
        for (auto& g : result.variants)                 // loudness is matched with the set's engine (a Session setting)
            g.patch[P::EngineVersion] = req.current[P::EngineVersion];

        if (req.normaliseLoudness)
        {
            // Each sound at the target (peak at -3 dBFS at most), then the clip guard. For A-D, also the loudest level each
            // may take: the target, or -1 dBFS on its phrase and on its guard render (Patch Level is a plain gain below
            // the output's soft clip, so a peak measured there moves with it; NaN: unknown, no higher than now).
            constexpr float softClipDb = -0.92f, ceiling = guards::kPeakMaxDb - 0.1f;   // the clip guard's margin
            const auto count = result.variants.size();
            std::vector<float> loudAt0 (count, std::numeric_limits<float>::quiet_NaN()), highest (count, 0.0f);
            auto level = [&] (int index)                  // one variation; side by side on the pool's threads
            {
                auto& g = result.variants[(size_t) index];
                if (cancel != nullptr && cancel->load()) return;
                float phrasePeak = 0.0f;
                const float measured = offline::matchLoudness (g.patch, g.role, offline::kTargetLoudness, &phrasePeak);
                if (req.guards)                          // clip: the guard render peaks at -1 dBFS at most
                    guards::limitPeak (g, cancel);
                float top = std::min (offline::kTargetLoudness - measured, vf::spec (P::PatchLevel).max);
                // The phrase's peak as it would be at 0 dB, known when measured under the soft clip.
                bool phraseKnown = phrasePeak < softClipDb - 0.05f;
                if (! phraseKnown && ! result.parsed.multi && measured > -90.0f)
                {
                    // Soft-clipped at 0 dB: measure it again at the level it got.
                    const float now = offline::peakDb (offline::render (g.patch, offline::phraseFor (g.role)));
                    phraseKnown = now < softClipDb - 0.05f;
                    phrasePeak = now - g.patch[P::PatchLevel];
                }
                top = phraseKnown ? std::min (top, ceiling - phrasePeak) : g.patch[P::PatchLevel];
                if (const float guardPeak = g.guardPeakAt (g.patch[P::PatchLevel]); std::isfinite (guardPeak))
                    top = std::min (top, g.patch[P::PatchLevel] + ceiling - guardPeak);
                else if (req.guards)                     // unknown or soft-clipped: no higher than limitPeak left it
                    top = std::min (top, g.patch[P::PatchLevel]);
                loudAt0[(size_t) index] = measured < -90.0f ? std::numeric_limits<float>::quiet_NaN() : measured;
                highest[(size_t) index] = std::max (top, g.patch[P::PatchLevel]);
            };
            parallel ((int) count, level);
            // A-D are compared by ear, so B-D play at A's loudness (GEN-05, generator_rules: within 1 dB of A; louder always
            // sounds better in A/B). A plays as loud as it can; a spiky one held back by the -3 dBFS ceiling may go up to
            // -1.1 dBFS for it (GEN-03 review: a transient A lost 2-4 dB to driven B-D), and so may B-D to reach A. A
            // sibling that cannot reach A stays quieter rather than pulling A down; a broken A more than 8 dB under the
            // target does not pull the others down either.
            if (! result.parsed.multi && count > 0 && ! (cancel != nullptr && cancel->load()) && std::isfinite (loudAt0[0]))
            {
                const float common = std::max (loudAt0[0] + highest[0], offline::kTargetLoudness - 8.0f);
                for (size_t i = 0; i < loudAt0.size(); ++i)
                    if (std::isfinite (loudAt0[i]))
                        result.variants[i].patch[P::PatchLevel] = vf::spec (P::PatchLevel).clamp (std::min (common - loudAt0[i], highest[i]));
            }
        }
        if (judge != nullptr && ! (cancel != nullptr && cancel->load()))
        {
            judge->finish (result.variants);
            result.judged = std::any_of (result.variants.begin(), result.variants.end(),
                                         [] (const GeneratedPatch& g) { return std::isfinite (g.match); });
            result.clapCosts = judge->timing();
        }
    }

    result.understanding = describe (result.parsed, result.variants);
    return result;
}

void AiService::warmUpJudge()
{
    static std::atomic<double> last { -1.0e9 };
    const double now = juce::Time::getMillisecondCounterHiRes();
    if (now - last.load() < 10000.0)
        return;
    last = now;
    pool().addJob ([] { if (ml::clap::available()) ml::clap::warmUp(); });
}

//==============================================================================
void AiService::generate (const juce::String& text, float mutate, uint32_t locks)
{
    prompt = text;
    rerollCount = 0;
    startJob (text, (uint32_t) text.hashCode(), mutate, locks, false);
}

void AiService::reroll (float mutate, uint32_t locks)
{
    if (historyIndex >= 0 && history[(size_t) historyIndex].external && host.rerollExternal)
    {
        ++rerollCount;
        if (host.rerollExternal (rerollCount + 1, history[(size_t) historyIndex].prompt))
            return;
    }
    if (prompt.isEmpty())
        return;
    ++rerollCount;
    startJob (prompt, (uint32_t) prompt.hashCode() + rerollCount * 7919u, mutate, locks, true);
}

void AiService::startJob (const juce::String& text, uint32_t seed, float mutate, uint32_t locks, bool isReroll)
{
    Request req;
    req.prompt = text;
    req.current = host.getPatch ? host.getPatch() : Patch::defaults();
    req.hasCurrentSound = hasSound;
    req.currentSummary = currentSummary;
    req.currentRole = currentRole;
    req.mutate = mutate;
    req.locks = locks;
    req.seed = seed == 0 ? 1 : seed;
    req.reroll = isReroll;

    const int jobId = ++jobCounter;
    busy = true;
    currentStatus = Status::Working;
    sendChangeMessage();

    // Everything runs on this Mac: parse, generate and loudness-match on the worker pool.
    juce::WeakReference<AiService> weak (this);
    auto cancel = cancelFlag;
    pool().addJob ([weak, req, jobId, cancel, text]
    {
        auto result = run (req, cancel.get());
        if (cancel->load())
            return;
        juce::MessageManager::callAsync ([weak, r = std::move (result), jobId, text]() mutable
        {
            if (auto* self = weak.get())
                self->deliver (std::move (r), jobId, text);
        });
    });
}

void AiService::deliver (Result result, int jobId, juce::String text)
{
    if (jobId != jobCounter)
        return;                                     // a newer request superseded this one
    busy = false;
    currentStatus = Status::Ready;

    if (result.variants.empty())
    {
        understandingText = "Couldn't understand that - try naming a sound (bass, pad, pluck...) or a mood.";
        sendChangeMessage();
        return;
    }

    understandingText = result.understanding;
    if (result.parsed.key >= 0 && ! result.reroll && host.setVibeKey)
        host.setVibeKey (result.parsed.key, result.parsed.scale);
    pushHistory ({ text, std::move (result.variants), 0, understandingText, false, result.tweak, nextSerial++ });
}

void AiService::pushHistory (HistoryEntry entry)
{
    if (historyIndex + 1 < (int) history.size())
        history.erase (history.begin() + historyIndex + 1, history.end());
    history.push_back (std::move (entry));
    if (history.size() > 32)
        history.erase (history.begin());
    historyIndex = (int) history.size() - 1;

    applySelected();
    sendChangeMessage();
}

void AiService::addExternalResult (const juce::String& title, std::vector<GeneratedPatch> variants,
                                   const juce::String& understanding)
{
    if (variants.empty())
        return;
    ++jobCounter;                                   // a prompt job still in flight must not override this
    busy = false;
    currentStatus = Status::Ready;
    understandingText = understanding;
    pushHistory ({ title, std::move (variants), 0, understanding, true, false, nextSerial++ });
}

void AiService::applySelected()
{
    if (historyIndex < 0 || historyIndex >= (int) history.size())
        return;
    const auto& entry = history[(size_t) historyIndex];
    if (entry.variants.empty())
        return;
    const auto& g = entry.variants[(size_t) juce::jlimit (0, (int) entry.variants.size() - 1, entry.selected)];
    if (host.applyPatch)
        host.applyPatch (g.patch, ! entry.tweak);   // a tweak keeps the user's macro positions
    currentName = g.name;
    currentSummary = g.name + ": " + g.summary;
    currentRole = g.role;
    currentGenre = g.genre;
    hasSound = true;
}

void AiService::choose (int index)
{
    if (historyIndex < 0)
        return;
    auto& entry = history[(size_t) historyIndex];
    if (index < 0 || index >= (int) entry.variants.size())
        return;
    entry.selected = index;
    entry.userChose = true;
    applySelected();
    sendChangeMessage();
}

bool AiService::historyBack()
{
    if (! canGoBack()) return false;
    --historyIndex;
    understandingText = history[(size_t) historyIndex].understanding;
    prompt = history[(size_t) historyIndex].prompt;
    applySelected();
    sendChangeMessage();
    return true;
}

bool AiService::historyForward()
{
    if (! canGoForward()) return false;
    ++historyIndex;
    understandingText = history[(size_t) historyIndex].understanding;
    prompt = history[(size_t) historyIndex].prompt;
    applySelected();
    sendChangeMessage();
    return true;
}

void AiService::noteSoundLoaded (const juce::String& name, const juce::String& summary, Role role, const juce::String& promptText,
                                 Genre genre)
{
    if (promptText.isNotEmpty())
    {
        prompt = promptText;          // Reroll now varies this sound's own description
        rerollCount = 0;
    }
    currentName = name;
    currentSummary = summary.isNotEmpty() ? summary : name;
    currentRole = role;
    currentGenre = genre;
    hasSound = true;
    sendChangeMessage();
}

const std::vector<GeneratedPatch>& AiService::variants() const noexcept
{
    return historyIndex >= 0 ? history[(size_t) historyIndex].variants : emptyVariants();
}

int AiService::selected() const noexcept
{
    return historyIndex >= 0 ? history[(size_t) historyIndex].selected : -1;
}

uint32_t AiService::currentSerial() const noexcept
{
    return historyIndex >= 0 ? history[(size_t) historyIndex].serial : 0u;
}

bool AiService::isMultiSound() const noexcept
{
    const auto& v = variants();
    return ! v.empty() && v.front().label != "A" && v.front().label != "Tweak";
}

juce::String AiService::statusText() const
{
    return currentStatus == Status::Working ? "Local AI - working" : "Local AI - ready";
}

//==============================================================================
void AiService::ensureFactoryPresets (std::function<void (int)> done)
{
    auto cancel = cancelFlag;
    pool().addJob ([done, cancel]
    {
        const int written = presets::ensureFactoryPresets (cancel.get());
        juce::MessageManager::callAsync ([done, written] { if (done) done (written); });
    });
}

} // namespace vf
