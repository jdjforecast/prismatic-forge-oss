#include "PromptMatch.h"
#include "StyleCatalog.h"
#include "../ml/ClapJudge.h"
#include "../render/Guards.h"
#include "../render/OfflineRenderer.h"
#include <cmath>
#include <cstring>
#include <mutex>

namespace vf::match
{

namespace
{
    double nowMs() { return juce::Time::getMillisecondCounterHiRes(); }

    constexpr float kSoftClipDb = -1.0f;                 // the output's soft clip starts at -0.92 dBFS

    // What CLAP should hear for each sound type, in its own (English, everyday) words.
    const char* soundWords (Role r)
    {
        switch (r)
        {
            case Role::Bass:         return "synth bass";
            case Role::Sub808:       return "808 bass";
            case Role::Reese:        return "reese bass";
            case Role::AcidBass:     return "acid bass line";
            case Role::Hoover:       return "hoover synth";
            case Role::Growl:        return "growl bass";
            case Role::Rumble:       return "rumble bass";
            case Role::LogDrum:      return "log drum";
            case Role::OrganBass:    return "organ bass";
            case Role::Lead:         return "synth lead";
            case Role::SupersawLead: return "supersaw lead";
            case Role::Pad:          return "synth pad";
            case Role::Pluck:        return "synth pluck";
            case Role::Stab:         return "chord stab";
            case Role::Keys:         return "electric piano keys";
            case Role::Bell:         return "bell";
            case Role::Arp:          return "arpeggiated synth";
            case Role::Atmos:        return "ambient atmosphere";
            case Role::VocalChop:    return "vocal chop";
            case Role::Drone:        return "drone";
            case Role::Kick:         return "kick drum";
            case Role::Snare:        return "snare drum";
            case Role::Clap:         return "hand clap";
            case Role::HiHat:        return "hi-hat";
            case Role::Perc:         return "percussion";
            case Role::Count:        break;
        }
        return "synth";
    }

    std::vector<std::pair<int, float>> strongest (std::vector<std::pair<int, float>> v, size_t n)
    {
        std::stable_sort (v.begin(), v.end(), [] (auto& a, auto& b) { return a.second > b.second; });
        if (v.size() > n) v.resize (n);
        return v;
    }

    bool samePatchButLevel (const Patch& a, const Patch& b)
    {
        for (size_t i = 0; i < a.v.size(); ++i)
            if (i != (size_t) idx (P::PatchLevel) && std::memcmp (&a.v[i], &b.v[i], sizeof (float)) != 0)
                return false;
        return true;
    }

    // The candidates' renders (12 per prompt, ~36 ms each) run on the calling thread and on this pool's three low-priority
    // threads, besides the AI pool's two (B3: on two threads alone the judge took the slowest prompt to ~1.14 s). Created
    // on first use, deleted when the plug-in module unloads; its jobs watch the generation's cancel flag.
    std::mutex renderPoolLock;

    struct RenderPool : public juce::DeletedAtShutdown
    {
        juce::ThreadPool pool { juce::ThreadPoolOptions{}
                                    .withThreadName ("Prismatic Forge CLAP")
                                    .withNumberOfThreads (3)
                                    .withDesiredThreadPriority (juce::Thread::Priority::low) };
        ~RenderPool() override
        {
            std::lock_guard<std::mutex> l (renderPoolLock);
            instance = nullptr;
            closing = true;                               // a generation still running finishes on its own thread
        }
        static inline RenderPool* instance = nullptr;
        static inline bool closing = false;
    };

    // Runs job (0 .. count-1) here and on up to three helpers; returns when all are done (a helper that starts late
    // finds the work done and leaves, as in AiService::parallel). Once the module is unloading: here only.
    void parallel (int count, const std::function<void (int)>& job)
    {
        juce::ThreadPool* pool = nullptr;
        {
            std::lock_guard<std::mutex> l (renderPoolLock);
            if (RenderPool::instance == nullptr && ! RenderPool::closing)
                RenderPool::instance = new RenderPool();
            pool = RenderPool::instance != nullptr ? &RenderPool::instance->pool : nullptr;
        }
        struct State
        {
            std::atomic<int> next { 0 }, done { 0 };
            int count = 0;
            const std::function<void (int)>* job = nullptr;
            juce::WaitableEvent finished;
        };
        auto state = std::make_shared<State>();
        state->count = count;
        state->job = &job;
        auto work = [] (State& st)
        {
            for (int i = st.next++; i < st.count; i = st.next++)
            {
                (*st.job) (i);
                if (++st.done == st.count)
                    st.finished.signal();
            }
        };
        for (int h = 0; pool != nullptr && h < std::min (3, count - 1); ++h)
            pool->addJob ([state, work] { work (*state); });
        work (*state);
        if (count > 0)
            state->finished.wait();
    }

    std::array<float, 512> normalised (std::array<float, 512> e)
    {
        double n = 0.0;
        for (float x : e) n += (double) x * x;
        const float k = n > 0.0 ? (float) (1.0 / std::sqrt (n)) : 0.0f;
        for (auto& x : e) x *= k;
        return e;
    }
}

juce::String describe (const SoundIntent& in)
{
    juce::StringArray words;
    auto add = [&words] (const juce::String& phrase)
    {
        for (const auto& w : juce::StringArray::fromTokens (phrase.toLowerCase(), " ", ""))
            if (w.isNotEmpty() && ! words.contains (w))
                words.add (w);
    };

    // The strongest specified dimensions (as SoundIntent::summary), then the flags, moods, style and genre.
    std::vector<std::pair<float, int>> strength;
    for (int d = 0; d < kNumDims; ++d)
        if (in.dimWeight[(size_t) d] > 0.2f)
            strength.push_back ({ std::abs (in.dim[(size_t) d] - 0.5f) * in.dimWeight[(size_t) d], d });
    std::stable_sort (strength.begin(), strength.end(), [] (auto& a, auto& b) { return a.first > b.first; });
    for (size_t i = 0; i < std::min<size_t> (3, strength.size()); ++i)
        if (strength[i].first >= 0.05f)
        {
            const auto adj = dimAdjectives ((Dim) strength[i].second);
            add (in.dim[(size_t) strength[i].second] >= 0.5f ? adj.second : adj.first);
        }
    if (in.flag[(size_t) Flag::AcidResonance] > 0.5f) add ("squelchy acid");
    if (in.flag[(size_t) Flag::Glide] > 0.5f) add ("gliding");
    if (in.flag[(size_t) Flag::Vocal] > 0.5f) add ("vocal");

    const auto& cat = StyleCatalog::get();
    for (const auto& [m, w] : strongest (in.moods, 2))
        if (m >= 0 && m < (int) cat.moods().size())
            add (cat.moods()[(size_t) m].display);
    // A style's name (D1: style names, never an artist's).
    for (const auto& [r, w] : strongest (in.references, 1))
        if (r >= 0 && r < (int) cat.references().size())
            add (cat.references()[(size_t) r].display);
    if (in.hasGenreEvidence && in.topGenre() != Genre::Generic)
        add (genreInfo()[(size_t) in.topGenre()].display);
    add (soundWords (in.topRole()));
    if (in.flag[(size_t) Flag::PitchDrop] > 0.5f) add ("with a pitch drop");
    return words.joinIntoString (" ");
}

PromptText textFor (const SoundIntent& in, const juce::String& typed)
{
    // CLAP handles negation badly (it hears "distorted" in "not too distorted"): a prompt that negates something is
    // judged by the description alone, which says it the other way round ("clean", "dry"), like a Spanish one.
    const auto words = juce::StringArray::fromTokens (typed.toLowerCase(), " ,.;:!?-", "");
    const bool negates = std::any_of (in.negated.begin(), in.negated.end(), [] (bool b) { return b; })
                      || std::any_of (words.begin(), words.end(), [] (const juce::String& w)
                                      { return w == "no" || w == "not" || w == "without" || w == "non" || w == "never"; })
                      || typed.containsIgnoreCase ("n't");
    // A listed artist name reaches CLAP as its style's name (ML-4, D1).
    PromptText t { describe (in), in.spanish || negates ? juce::String() : prompt::withoutArtists (typed).trim() };
    if (t.typed.equalsIgnoreCase (t.described))
        t.typed.clear();
    return t;
}

//==============================================================================
struct Judge::Pending
{
    juce::String key;
    std::shared_ptr<ml::clap::EmbeddingJob> described, typed;
};

std::unique_ptr<Judge> Judge::make (const ParsedPrompt& parsed, const juce::String& text, float engineVersion,
                                    const std::atomic<bool>* cancel)
{
    if (parsed.tweak || parsed.sounds.empty() || ! ml::clap::available())
        return nullptr;
    std::unique_ptr<Judge> j (new Judge());
    j->prompt = parsed;
    j->typed = text;
    j->engine = engineVersion;
    j->cancel = cancel;
    j->deadline = nowMs() + kBudgetMs;
    if (! parsed.multi)
    {
        const auto t = textFor (parsed.sounds.front(), text);
        j->pending = std::make_shared<Pending>();
        j->pending->key = t.described + "\n" + t.typed;
        j->pending->described = ml::clap::startText (t.described);
        if (t.typed.isNotEmpty())
            j->pending->typed = ml::clap::startText (t.typed);
    }
    return j;
}

std::optional<std::array<float, 512>> Judge::textEmbedding (const SoundIntent& in)
{
    const auto t = textFor (in, prompt.multi ? in.segmentText : typed);
    const auto key = t.described + "\n" + t.typed;
    if (const auto it = texts.find (key); it != texts.end())
        return it->second;
    const double t0 = nowMs();
    std::optional<ml::clap::Embedding> a, b;
    if (pending != nullptr && pending->key == key)
    {
        a = pending->described->wait (cancel, remaining());
        if (pending->typed != nullptr)
            b = a ? pending->typed->wait (cancel, remaining()) : std::nullopt;
        if (! a || (pending->typed != nullptr && ! b))
            for (const auto& job : { pending->described, pending->typed })
                if (job != nullptr && job->job != nullptr)
                    job->job->cancel();
    }
    else if (! over())
    {
        a = ml::clap::embedText (t.described, nullptr, cancel, remaining());
        if (a && t.typed.isNotEmpty())
            b = ml::clap::embedText (t.typed, nullptr, cancel, remaining());
    }
    costs.text += nowMs() - t0;
    if (! a || (t.typed.isNotEmpty() && ! b))
    {
        expired = true;                                  // no text: nothing can be scored
        return std::nullopt;
    }
    auto e = *a;
    if (b)
        for (size_t i = 0; i < e.size(); ++i) e[i] += (*b)[i];
    texts[key] = normalised (e);
    return texts[key];
}

void Judge::embed (std::vector<GeneratedPatch*>& sounds, bool setFeatures)
{
    // Each sound's embedding is queued on ModelHost's worker as soon as its log-mel is ready, so CLAP runs while the
    // next sounds render.
    auto stopped = [this] { return over(); };
    if (stopped() || sounds.empty())
        return;
    const double t0 = nowMs();
    std::vector<std::shared_ptr<ml::clap::EmbeddingJob>> jobs (sounds.size());
    std::vector<Patch> rendered (sounds.size());
    std::vector<float> peaks (sounds.size(), 0.0f);
    parallel ((int) sounds.size(), [&] (int i)
    {
        if (stopped()) return;
        auto& g = *sounds[(size_t) i];
        Patch p = g.patch;
        p[P::EngineVersion] = engine;
        auto spec = guards::testSpec (g.role);
        spec.cancel = cancel;
        auto audio = offline::render (p, spec);
        if (setFeatures)
            if (const auto m = guards::measure (audio, spec); m.finite)
                g.features = { m.logOnset, std::log2 (std::max (20.0f, m.centroidHz)), m.flux, m.logDecay };
        peaks[(size_t) i] = offline::peakDb (audio);
        // Loudness-normalised (the target loudness), so the match does not move with Patch Level.
        if (const float loud = offline::loudnessDb (audio, spec.sampleRate); loud > -70.0f)
            audio.applyGain (juce::Decibels::decibelsToGain (juce::jlimit (-40.0f, 40.0f, offline::kTargetLoudness - loud)));
        jobs[(size_t) i] = ml::clap::startMel (ml::clap::melOf (audio));
        rendered[(size_t) i] = p;
    });
    costs.render += nowMs() - t0;
    costs.rendered += (int) sounds.size();

    const auto text = stopped() ? std::nullopt : textEmbedding (sounds.front()->intent);
    const double t1 = nowMs();
    std::vector<std::optional<ml::clap::Embedding>> audio;
    for (const auto& job : jobs)
    {
        audio.push_back (job != nullptr && ! stopped() ? job->wait (cancel, remaining()) : std::nullopt);
        if (job != nullptr && ! audio.back())
            expired = true;
    }
    costs.embed += nowMs() - t1;                         // what was left once the renders were done
    if (stopped())
    {
        // Out of time or cancelled: the queued predictions are dropped and nothing is scored (A-D stay today's).
        for (const auto& job : jobs)
            if (job != nullptr && job->job != nullptr) job->job->cancel();
        return;
    }
    for (size_t i = 0; i < sounds.size(); ++i)
    {
        if (! audio[i])
            continue;
        scored.push_back ({ rendered[i], *audio[i], peaks[i] });
        const auto t = prompt.multi ? textEmbedding (sounds[i]->intent) : text;
        if (t)
            sounds[i]->match = ml::clap::cosine (*audio[i], *t);
    }
}

void Judge::score (std::vector<GeneratedPatch>& sounds)
{
    std::vector<GeneratedPatch*> all;
    for (auto& g : sounds) all.push_back (&g);
    embed (all, true);
}

void Judge::finish (std::vector<GeneratedPatch>& sounds)
{
    const double t0 = nowMs();
    std::vector<GeneratedPatch*> again;
    for (auto& g : sounds)
    {
        g.match = std::numeric_limits<float>::quiet_NaN();
        Patch p = g.patch;
        p[P::EngineVersion] = engine;
        // Patch Level is a plain gain under the output's soft clip: an embedding is kept only when the judge's render
        // stayed under it, and stays under it at the delivered level.
        const auto it = std::find_if (scored.begin(), scored.end(), [&p] (const Scored& s)
        {
            return samePatchButLevel (s.patch, p) && s.peakDb < kSoftClipDb
                   && s.peakDb + (p[P::PatchLevel] - s.patch[P::PatchLevel]) < kSoftClipDb;
        });
        const auto text = it != scored.end() ? textEmbedding (g.intent) : std::nullopt;
        if (it != scored.end() && text)
        {
            g.match = ml::clap::cosine (it->audio, *text);
            ++costs.reused;
        }
        else
            again.push_back (&g);
    }
    if (! again.empty() && ! over())
        embed (again, false);
    if (over())                                          // all or nothing: a half-scored set shows no numbers
        for (auto& g : sounds) g.match = std::numeric_limits<float>::quiet_NaN();
    costs.finish += nowMs() - t0;
}

Judge::Timing Judge::timing() const
{
    return costs;
}

double Judge::remaining() const
{
    return std::max (0.0, deadline - nowMs());
}

bool Judge::over() const
{
    return expired || (cancel != nullptr && cancel->load()) || nowMs() > deadline;
}

} // namespace vf::match
