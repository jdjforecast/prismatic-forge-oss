#include "ClapJudge.h"
#include "ModelHost.h"
#include "../packs/Packs.h"
#include <cmath>
#include <map>
#include <mutex>

namespace vf::ml::clap
{

namespace
{
    constexpr const char* kAudioModel = "models/clap_audio.mlmodelc";
    constexpr const char* kTextModel = "models/clap_text.mlmodelc";
    constexpr const char* kVocab = "clap/vocab.json";
    constexpr const char* kMerges = "clap/merges.txt";

    double nowMs() { return juce::Time::getMillisecondCounterHiRes(); }

    // The tokenizer, loaded once per vocabulary file (a pack update moves nothing: the path stays, the hash is checked).
    std::mutex tokenizerLock;
    Tokenizer tokenizer;
    juce::String tokenizerFrom;

    bool loadTokenizer (juce::String* error)
    {
        const auto vocab = packs::fileFor ("ai", kVocab), merges = packs::fileFor ("ai", kMerges);
        if (vocab == juce::File() || merges == juce::File())
        {
            if (error != nullptr) *error = "the AI pack has no CLAP tokenizer";
            return false;
        }
        std::lock_guard<std::mutex> l (tokenizerLock);
        const auto key = vocab.getFullPathName() + "|" + juce::String (vocab.getLastModificationTime().toMilliseconds());
        if (tokenizer.loaded() && tokenizerFrom == key)
            return true;
        tokenizerFrom.clear();
        if (! tokenizer.load (vocab, merges, error))
            return false;
        tokenizerFrom = key;
        return true;
    }

    // CPU only, measured on the M4 (B3, coremltools on the converted models): the audio encoder takes 8 ms per clip on the
    // CPU, 11 ms on the GPU and 73 ms on CPU + Neural Engine (its Swin windows fall back and shuttle data); the text
    // encoder 7 ms on the CPU, 3 ms with the Neural Engine, which takes 2 s instead of 0.8 s to load.
    // A model that failed to load is not tried again until the packs are scanned again (each try would cost a
    // generation its candidates' renders for nothing).
    std::mutex brokenLock;
    std::map<juce::String, int> broken;                  // model path -> the packs' scan generation it failed in

    void noteFailure (const ModelRef& ref, const Result& r)
    {
        if (r.ok || r.cancelled || r.timedOut)
            return;
        std::lock_guard<std::mutex> l (brokenLock);
        broken[ref.compiled.getFullPathName()] = packs::current().generation;
    }

    std::optional<ModelRef> model (const char* path, juce::String* error)
    {
        const auto f = modelInPack ("ai", path, error);
        {
            std::lock_guard<std::mutex> l (brokenLock);
            if (const auto it = broken.find (f.getFullPathName()); f.isDirectory() && it != broken.end())
            {
                if (it->second == packs::current().generation)
                {
                    if (error != nullptr) *error = "the CLAP model in the AI pack could not run (scan the packs to try again)";
                    return std::nullopt;
                }
                broken.erase (it);
            }
        }
        if (! f.isDirectory())
            return std::nullopt;
        return ModelRef { f, ComputeUnits::CpuOnly };
    }

    std::optional<Features> textFeatures (const juce::String& text, juce::String* error)
    {
        if (! loadTokenizer (error))
            return std::nullopt;
        std::vector<int> ids;
        {
            std::lock_guard<std::mutex> l (tokenizerLock);
            ids = tokenizer.encode (text);
        }
        Tensor inputIds, mask;
        padIds (ids, inputIds.data, mask.data);
        inputIds.shape = mask.shape = { 1, kTextLength };
        return Features { { "input_ids", std::move (inputIds) }, { "attention_mask", std::move (mask) } };
    }

    std::optional<Embedding> embeddingOf (const Features& out, juce::String* error)
    {
        const auto it = out.find ("embedding");
        if (it == out.end() || it->second.data.size() != (size_t) kDim)
        {
            if (error != nullptr) *error = "the CLAP model gave no 512-value embedding";
            return std::nullopt;
        }
        Embedding e {};
        std::copy (it->second.data.begin(), it->second.data.end(), e.begin());
        return e;
    }

    std::mutex costsLock;
    Costs costs;

    // Every CLAP prediction runs on ModelHost's single worker, so no model is ever used from two threads at once (Core
    // ML's synchronous predictions are not documented as thread-safe). The caller waits, watching its cancel flag; a
    // job it stops waiting for finishes on its own and is dropped.
    Result onWorker (const ModelRef& ref, std::vector<Features> inputs, const std::atomic<bool>* cancel, double timeoutMs)
    {
        struct State { juce::WaitableEvent done; Result result; };
        auto state = std::make_shared<State>();
        auto job = ModelHost::shared().predict (ref, std::move (inputs), 0.0, [state] (Result r)
        {
            state->result = std::move (r);
            state->done.signal();
        }, false);
        const double start = nowMs();
        while (! state->done.wait (20))
        {
            if ((cancel != nullptr && cancel->load()) || nowMs() - start > timeoutMs)
            {
                job->cancel();
                Result r;
                r.cancelled = cancel != nullptr && cancel->load();
                r.timedOut = ! r.cancelled;
                r.error = r.cancelled ? "cancelled" : "timed out";
                return r;
            }
        }
        return std::move (state->result);
    }
}

bool available (juce::String* why)
{
    juce::String error;
    const bool ok = model (kAudioModel, &error).has_value() && model (kTextModel, &error).has_value()
                    && packs::fileFor ("ai", kVocab) != juce::File() && packs::fileFor ("ai", kMerges) != juce::File();
    if (! ok && why != nullptr)
        *why = error.isNotEmpty() ? error : juce::String ("the AI pack has no CLAP tokenizer");
    return ok;
}

std::vector<float> melOf (const juce::AudioBuffer<float>& clip)
{
    const int n = clip.getNumSamples(), channels = clip.getNumChannels();
    std::vector<float> mono ((size_t) n, 0.0f);
    for (int ch = 0; ch < channels; ++ch)
    {
        const float* src = clip.getReadPointer (ch);
        for (int i = 0; i < n; ++i)
            mono[(size_t) i] += src[i] / (float) channels;
    }
    return logMel (mono.data(), n);
}

std::vector<Embedding> embedMels (const std::vector<std::vector<float>>& mels, juce::String* error,
                                  const std::atomic<bool>* cancel, double timeoutMs)
{
    const auto ref = model (kAudioModel, error);
    if (! ref || mels.empty())
        return {};
    std::vector<Features> inputs;
    for (const auto& m : mels)
    {
        if (m.size() != (size_t) kFrames * kMels)
        {
            if (error != nullptr) *error = "a log-mel has the wrong size";
            return {};
        }
        Tensor t;
        t.shape = { 1, 1, kFrames, kMels };
        t.data = m;
        inputs.push_back ({ { "mel", std::move (t) } });
    }
    const auto r = onWorker (*ref, std::move (inputs), cancel, timeoutMs);
    noteFailure (*ref, r);
    if (! r.ok)
    {
        if (error != nullptr) *error = r.error;
        return {};
    }
    std::vector<Embedding> out;
    for (const auto& o : r.outputs)
    {
        const auto e = embeddingOf (o, error);
        if (! e) return {};
        out.push_back (*e);
    }
    std::lock_guard<std::mutex> l (costsLock);
    costs.predictMs = r.predictMs;
    costs.loadMs = r.loadMs;
    costs.clips = (int) mels.size();
    return out;
}

std::optional<Embedding> embedText (const juce::String& text, juce::String* error, const std::atomic<bool>* cancel,
                                    double timeoutMs)
{
    const auto ref = model (kTextModel, error);
    if (! ref)
        return std::nullopt;
    auto features = textFeatures (text, error);
    if (! features)
        return std::nullopt;
    const auto r = onWorker (*ref, { *features }, cancel, timeoutMs);
    noteFailure (*ref, r);
    if (! r.ok)
    {
        if (error != nullptr) *error = r.error;
        return std::nullopt;
    }
    return embeddingOf (r.outputs.front(), error);
}

std::optional<Embedding> EmbeddingJob::wait (const std::atomic<bool>* cancel, double timeoutMs)
{
    const double start = nowMs();
    while (! done.wait (20))
        if ((cancel != nullptr && cancel->load()) || nowMs() - start > timeoutMs)
        {
            if (job != nullptr) job->cancel();
            return std::nullopt;
        }
    return result;
}

namespace
{
    std::shared_ptr<EmbeddingJob> start (const std::optional<ModelRef>& ref, std::optional<Features> features,
                                         std::shared_ptr<EmbeddingJob> out)
    {
        if (! ref || ! features)
        {
            out->done.signal();
            return out;
        }
        const double t0 = nowMs();
        out->job = ModelHost::shared().predict (*ref, { std::move (*features) }, 0.0, [out, t0, m = *ref] (Result r)
        {
            noteFailure (m, r);
            if (r.ok)
                out->result = embeddingOf (r.outputs.front(), &out->error);
            else
                out->error = r.error;
            out->ms = nowMs() - t0;
            out->done.signal();
        }, false);
        return out;
    }
}

std::shared_ptr<EmbeddingJob> startText (const juce::String& text)
{
    auto out = std::make_shared<EmbeddingJob>();
    const auto ref = model (kTextModel, &out->error);
    return start (ref, ref ? textFeatures (text, &out->error) : std::nullopt, out);
}

std::shared_ptr<EmbeddingJob> startMel (std::vector<float> mel)
{
    auto out = std::make_shared<EmbeddingJob>();
    const auto ref = model (kAudioModel, &out->error);
    std::optional<Features> features;
    if (mel.size() != (size_t) kFrames * kMels)
        out->error = "a log-mel has the wrong size";
    else
    {
        Tensor t;
        t.shape = { 1, 1, kFrames, kMels };
        t.data = std::move (mel);
        features = Features { { "mel", std::move (t) } };
    }
    return start (ref, std::move (features), out);
}

void warmUp()
{
    juce::String error;
    if (const auto text = model (kTextModel, &error); text && ! ModelHost::shared().isLoaded (*text))
        if (auto f = textFeatures ("warm up", &error))
            ModelHost::shared().predict (*text, { *f }, 0.0, nullptr, false);
    if (const auto audio = model (kAudioModel, &error); audio && ! ModelHost::shared().isLoaded (*audio))
    {
        Tensor t;
        t.shape = { 1, 1, kFrames, kMels };
        t.data.assign ((size_t) kFrames * kMels, -100.0f);
        ModelHost::shared().predict (*audio, { { { "mel", std::move (t) } } }, 0.0, nullptr, false);
    }
}

float cosine (const Embedding& a, const Embedding& b)
{
    double dot = 0.0, na = 0.0, nb = 0.0;
    for (int i = 0; i < kDim; ++i)
    {
        dot += (double) a[(size_t) i] * b[(size_t) i];
        na += (double) a[(size_t) i] * a[(size_t) i];
        nb += (double) b[(size_t) i] * b[(size_t) i];
    }
    return na > 0.0 && nb > 0.0 ? (float) (dot / std::sqrt (na * nb)) : 0.0f;
}

Costs lastAudioCosts()
{
    std::lock_guard<std::mutex> l (costsLock);
    return costs;
}

} // namespace vf::ml::clap
