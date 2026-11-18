// VibeForgeDataset (C1, MODELS §C1): the data engine for our own models. Renders labelled examples with the plug-in's own
// engine (OfflineRenderer) and streams them to the trainer in tools/ml over a pipe, so datasets are generated on the fly
// and never stored in full. Same seed = same bytes (each example has its own seed; examples render in parallel and are
// written in order).
//
// Usage:
//   VibeForgeDataset --recipe cutoff --seed S --count N [--seconds 1.0]       stream to stdout
//   VibeForgeDataset --compile <model.mlpackage | .mlmodel> <out dir>         Core ML compile (ModelHost::compile)
//   VibeForgeDataset --check <model.mlmodelc> --seed S --count N              held-out check through ModelHost
//   VibeForgeDataset --make-pool <file> [--factory-only]                       C2: base patches (factory [+ imports])
//   VibeForgeDataset --recipe patch --pool <file> --seed S --count N           C2: sound -> patch examples
//   VibeForgeDataset --check-s2p <model.mlmodelc> --pool <file> --seed S --count N   C2 acceptance (vs the matcher)
//   VibeForgeDataset --blocklist <prompts.jsonl>                               ML-5: the artist blocklist on each prompt
//   VibeForgeDataset --render <request.json> --out <file.wav>                  LLM-01: the agent's render_patch (AgentTools.h)
//   VibeForgeDataset --measure <file.wav> [--clip reference|phrase] [--role r]  LLM-01: the agent's measure
//   VibeForgeDataset --parse <prompts.jsonl>                                   LLM-01: the agent's parse_prompt
//   VibeForgeDataset --compile-pattern <lines.jsonl>                           LLM-01: the agent's compile_pattern
//   VibeForgeDataset --check-theory <requests.jsonl>                           LLM-01: the agent's check_theory
//
// Stream: one JSON header line ({"format":"vfds","version":1,"recipe":..,"count":..,"melBins":..,"melFrames":..,
// "labels":[names]}) then `count` records of float32 little-endian: the labels, then the log-mel [bins][frames].
// The patch recipe (version 2, no "labels") writes "labelCount" labels: the continuous dimensions, the table, the filter
// family, note / 127, then the role (ML-1): its class (index into "roles") and its generator role (index into
// "roleDetails", the last = unknown). The role is the base pool patch's (DatasetPool.h), known from its source, else
// "unknown"; the jitter can move the sound away from it. "poolRoles": pool patches with a known role (0: an old pool).
#include "AgentTools.h"
#include "DatasetPool.h"
#include "../Source/ai/ArtistBlocklist.h"
#include "../Source/ai/PromptParser.h"
#include "../Source/ml/Features.h"
#include "../Source/ml/ModelHost.h"
#include "../Source/analysis/SoundMatcher.h"
#include "../Source/analysis/SoundToPatch.h"
#include "../Source/presets/PresetManager.h"
#include "../Source/render/OfflineRenderer.h"
#include "../Source/params/ParamTable.h"
#include <juce_events/juce_events.h>
#include <atomic>
#include <cstdio>
#include <thread>

using namespace vf;

namespace
{
    // splitmix64: one deterministic stream per example.
    struct Rng
    {
        uint64_t s;
        explicit Rng (uint64_t seed) : s (seed) {}
        uint64_t next() { uint64_t z = (s += 0x9e3779b97f4a7c15ull); z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull; z = (z ^ (z >> 27)) * 0x94d049bb133111ebull; return z ^ (z >> 31); }
        double uniform() { return (double) (next() >> 11) * (1.0 / 9007199254740992.0); }
        int below (int n) { return (int) (uniform() * n); }
    };

    struct Example { std::vector<float> labels, mel; };

    // The toy recipe: one oscillator through one low-pass filter (LP12 or LP24) at a random cutoff, a held note, no
    // effects. Label: the cutoff as log2 (Hz / 20) / log2 (1000) (0 = 20 Hz, 1 = 20 kHz), then the note / 127.
    constexpr double kCutoffMin = 80.0, kCutoffMax = 8000.0;
    const juce::StringArray kCutoffLabels { "cutoff", "note" };

    float cutoffLabel (double hz) { return (float) (std::log2 (hz / 20.0) / std::log2 (1000.0)); }

    Example cutoffExample (uint64_t seed, const ml::MelSpec& mel, double seconds)
    {
        Rng rng (seed);
        Patch p = Patch::defaults();
        const auto tables = (int) spec (P::ATable).choices.size();
        p[P::ATable] = (float) rng.below (std::max (1, std::min (tables, 8)));
        p[P::BLevel] = 0.0f;
        p[P::SubLevel] = 0.0f;
        p[P::NoiseLevel] = 0.0f;
        p[P::FltType] = (float) (rng.uniform() < 0.5 ? FilterType::LP12 : FilterType::LP24);
        const double cutoff = kCutoffMin * std::pow (kCutoffMax / kCutoffMin, rng.uniform());
        p[P::FltCutoff] = (float) cutoff;
        p[P::FltRes] = (float) (0.6 * rng.uniform());
        p[P::FltEnvAmt] = 0.0f;
        p[P::FltKeytrack] = 0.0f;
        p[P::AmpA] = 0.002f;
        p[P::AmpS] = 1.0f;
        const int note = 36 + rng.below (37);
        RenderSpec r;
        r.sampleRate = mel.sampleRate;
        r.seconds = seconds;
        r.fx = false;
        r.seed = (uint32_t) (seed & 0xffffffffu);
        r.notes.push_back ({ 0.0, seconds, note, 0.8f });
        const auto audio = offline::render (p, r);
        const auto mono = ml::monoOf (audio);
        return { { cutoffLabel (cutoff), (float) note / 127.0f }, ml::logMel (mono.data(), (int) mono.size(), mel) };
    }

    uint64_t exampleSeed (uint64_t seed, int index) { return seed * 1000003ull + (uint64_t) index * 7919ull + 1ull; }

    //==========================================================================
    // C2 sound -> patch. The pool: base patches the examples are sampled around (the AST sound-matching paper's
    // advice: near real presets, not uniformly at random) - every factory prompt's 4 sounds and the user's imported
    // presets (our engine's settings; never their audio), time-based effects stripped like the matcher's renders.
    // An example: a pool patch with the matcher's continuous dimensions jittered (sigma 0.12, normalised), the table
    // re-drawn 30 % of the time and the filter 30 %, held at a random note for 1.6 s of a 2 s render at 32 kHz. Its role
    // is the pool patch's.
    Example patchExample (uint64_t seed, const std::vector<dataset::PoolEntry>& pool, Patch* made = nullptr, RenderSpec* specOut = nullptr)
    {
        Rng rng (seed);
        const auto& entry = pool[(size_t) rng.below ((int) pool.size())];
        Patch p = entry.patch;
        matcher::stripTimeFx (p);
        auto x = matcher::toSearchVector (p);
        for (auto& v : x)
        {
            const double g = std::sqrt (-2.0 * std::log (std::max (1.0e-12, rng.uniform()))) * std::cos (6.283185307 * rng.uniform());
            v = (float) juce::jlimit (0.0, 1.0, (double) v + 0.12 * g);
        }
        if (rng.uniform() < 0.3) p[P::ATable] = (float) rng.below ((int) spec (P::ATable).choices.size());
        if (rng.uniform() < 0.3) p[P::FltType] = (float) soundtopatch::filters()[(size_t) rng.below ((int) soundtopatch::filters().size())];
        p[P::FltType] = (float) soundtopatch::filters()[(size_t) soundtopatch::filterClass (p.choice (P::FltType))];
        p = matcher::fromSearchVector (p, x);
        const int note = 36 + rng.below (37);
        RenderSpec r;
        r.sampleRate = 32000.0;
        r.seconds = 2.0;
        r.seed = (uint32_t) (seed & 0xffffffffu);
        r.notes.push_back ({ 0.0, 1.6, note, 0.8f });
        const auto audio = offline::render (p, r);
        Example e;
        e.labels = matcher::toSearchVector (p);
        e.labels.push_back ((float) p.choice (P::ATable));
        e.labels.push_back ((float) soundtopatch::filterClass (p.choice (P::FltType)));
        e.labels.push_back ((float) note / 127.0f);
        dataset::appendRoleLabels (e.labels, entry.role);
        e.mel = ml::soundToPatchFeatures (audio, r.sampleRate);
        if (made != nullptr) *made = p;
        if (specOut != nullptr) *specOut = r;
        return e;
    }

    // Renders [0, count) of `make` on every core, calling `emit` in index order.
    void generateWith (int count, const std::function<Example (int)>& make, const std::function<void (int, const Example&)>& emit)
    {
        const int threads = std::max (1, (int) std::thread::hardware_concurrency());
        const int batch = threads * 4;
        std::vector<Example> slots ((size_t) batch);
        for (int base = 0; base < count; base += batch)
        {
            const int n = std::min (batch, count - base);
            std::atomic<int> next { 0 };
            std::vector<std::thread> pool;
            for (int t = 0; t < std::min (threads, n); ++t)
                pool.emplace_back ([&] { for (int i = next++; i < n; i = next++) slots[(size_t) i] = make (base + i); });
            for (auto& th : pool) th.join();
            for (int i = 0; i < n; ++i) emit (base + i, slots[(size_t) i]);
        }
    }

    // Renders [0, count) on every core, calling `emit` in index order.
    void generate (int count, uint64_t seed, const ml::MelSpec& mel, double seconds, const std::function<void (int, const Example&)>& emit)
    {
        const int threads = std::max (1, (int) std::thread::hardware_concurrency());
        const int batch = threads * 4;
        std::vector<Example> slots ((size_t) batch);
        for (int base = 0; base < count; base += batch)
        {
            const int n = std::min (batch, count - base);
            std::atomic<int> next { 0 };
            std::vector<std::thread> pool;
            for (int t = 0; t < std::min (threads, n); ++t)
                pool.emplace_back ([&]
                {
                    for (int i = next++; i < n; i = next++)
                        slots[(size_t) i] = cutoffExample (exampleSeed (seed, base + i), mel, seconds);
                });
            for (auto& th : pool) th.join();
            for (int i = 0; i < n; ++i) emit (base + i, slots[(size_t) i]);
        }
    }

    juce::String arg (int argc, char** argv, const char* name, const juce::String& fallback = {})
    {
        for (int i = 1; i + 1 < argc; ++i)
            if (juce::String (argv[i]) == name) return argv[i + 1];
        return fallback;
    }

    bool has (int argc, char** argv, const char* name)
    {
        for (int i = 1; i < argc; ++i)
            if (juce::String (argv[i]) == name) return true;
        return false;
    }
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    const juce::String mode = argc > 1 ? argv[1] : "";
    const ml::MelSpec mel;
    const double seconds = arg (argc, argv, "--seconds", "1.0").getDoubleValue();
    const auto seed = (uint64_t) arg (argc, argv, "--seed", "1").getLargeIntValue();
    const int count = arg (argc, argv, "--count", "100").getIntValue();
    const int frames = ml::melFrames ((int) std::lround (seconds * mel.sampleRate), mel);

    if (mode == "--compile" && argc >= 4)
    {
        juce::String error;
        const auto out = ml::ModelHost::compile (juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]),
                                                 juce::File::getCurrentWorkingDirectory().getChildFile (argv[3]), &error);
        std::printf ("%s\n", out == juce::File() ? ("error: " + error).toRawUTF8() : out.getFullPathName().toRawUTF8());
        return out == juce::File() ? 1 : 0;
    }

    if (mode == "--blocklist" && argc >= 3)
    {
        // ML-5 (tools/ml/blocklist_stress.py): the artist blocklist (ML-4) on every prompt of a set, through the parser the
        // plug-in runs. Reads JSON lines; each object with a "text" is one prompt (other lines, such as a header, are
        // skipped). Writes one JSON line per prompt: its "id", the first listed name found ("found", "" if none), every
        // name found in order ("names", from markArtists' tokens) and the text as shown or sent to the judge ("shown").
        const auto file = juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]);
        if (! file.existsAsFile()) { std::fprintf (stderr, "no such file: %s\n", argv[2]); return 1; }
        juce::StringArray lines;
        file.readLines (lines);
        const juce::String prefix (artists::kTokenPrefix);
        int prompts = 0;
        for (const auto& line : lines)
        {
            const auto v = juce::JSON::parse (line);
            if (! v.isObject() || ! v.hasProperty ("text"))
                continue;
            const auto text = v["text"].toString();
            juce::Array<juce::var> names;
            const auto marked = prompt::markArtists (text);
            for (int at = marked.indexOf (prefix); at >= 0; at = marked.indexOf (at + 1, prefix))
            {
                int k = 0, digits = 0;
                for (int i = at + prefix.length(); i < marked.length() && juce::CharacterFunctions::isDigit (marked[i]); ++i, ++digits)
                    k = k * 10 + (int) (marked[i] - '0');
                if (digits > 0 && k < artists::kNumBlocked)
                    names.add (juce::String::fromUTF8 (artists::kBlocked[k]));
            }
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", v["id"]);
            o->setProperty ("found", prompt::findArtist (text));
            o->setProperty ("names", names);
            o->setProperty ("shown", prompt::withoutArtists (text));
            const auto out = juce::JSON::toString (juce::var (o), true) + "\n";
            std::fwrite (out.toRawUTF8(), 1, out.getNumBytesAsUTF8(), stdout);
            ++prompts;
        }
        std::fflush (stdout);
        std::fprintf (stderr, "%d prompts checked against %d listed names\n", prompts, artists::kNumBlocked);
        return 0;
    }

    // LLM-01: the local LLM agent's tools (tools/ml/forge_agent; AgentTools.h).
    {
        const auto file = [&] (int i) { return juce::File::getCurrentWorkingDirectory().getChildFile (argv[i]); };
        if (mode == "--render" && argc >= 3)
        {
            if (arg (argc, argv, "--out").isEmpty()) { agent::emit (agent::error ("--render needs --out <file.wav>")); return 2; }
            return agent::render (file (2), juce::File::getCurrentWorkingDirectory().getChildFile (arg (argc, argv, "--out")));
        }
        if (mode == "--measure" && argc >= 3)
            return agent::measure (file (2), arg (argc, argv, "--clip", "reference"), arg (argc, argv, "--role"));
        if (mode == "--parse" && argc >= 3) return agent::parse (file (2));
        if (mode == "--compile-pattern" && argc >= 3) return agent::compilePattern (file (2));
        if (mode == "--check-theory" && argc >= 3) return agent::checkTheory (file (2));
    }

    if (mode == "--check" && argc >= 3)
    {
        // Held-out renders through the compiled model, as the plug-in would run it: the cutoff error in octaves.
        const ml::ModelRef model { juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]),
                                   arg (argc, argv, "--units", "all") == "cpu" ? ml::ComputeUnits::CpuOnly : ml::ComputeUnits::All };
        std::vector<double> errors;
        double predictMs = 0.0;
        juce::String failure;
        generate (count, seed, mel, seconds, [&] (int, const Example& e)
        {
            if (failure.isNotEmpty()) return;
            ml::Tensor t { { 1, 1, mel.bins, frames }, e.mel };
            const auto r = ml::ModelHost::shared().predictNow (model, { { { "mel", t } } });
            if (! r.ok || r.outputs.empty() || r.outputs[0].count ("cutoff") == 0) { failure = r.ok ? "no output named cutoff" : r.error; return; }
            predictMs += r.predictMs;
            errors.push_back (std::abs ((double) r.outputs[0].at ("cutoff").data[0] - e.labels[0]) * std::log2 (1000.0));
        });
        if (failure.isNotEmpty()) { std::printf ("error: %s\n", failure.toRawUTF8()); return 1; }
        std::sort (errors.begin(), errors.end());
        int within = 0;
        for (double e : errors) within += e <= 1.0 / 3.0;
        std::printf ("{\"count\":%d,\"medianOctaves\":%.4f,\"p90Octaves\":%.4f,\"withinThirdOctave\":%.4f,\"predictMsEach\":%.3f}\n",
                     (int) errors.size(), errors[errors.size() / 2], errors[(size_t) (0.9 * (double) (errors.size() - 1))],
                     (double) within / (double) errors.size(), predictMs / (double) errors.size());
        return 0;
    }

    if (mode == "--make-pool" && argc >= 3)
    {
        // Every factory prompt's sounds (after their guards) and the imported presets in Presets/Imported, with their roles.
        // --factory-only leaves the imports out (OSS-02: the published sound_to_patch is trained on factory sounds only).
        const bool factoryOnly = has (argc, argv, "--factory-only");
        std::vector<dataset::PoolEntry> pool;
        uint32_t s = 1000;
        for (const auto& entry : presets::factoryPrompts())
            for (auto& e : dataset::factoryEntries (entry.first, ++s))
                pool.push_back (e);
        const int generated = (int) pool.size();
        if (! factoryOnly)
            for (const auto& f : juce::RangedDirectoryIterator (presets::rootDir().getChildFile ("Imported"), true, "*.vfpreset", juce::File::findFiles))
                if (auto d = presets::load (f.getFile()))
                    pool.push_back ({ d->patch, dataset::importedRole (*d) });
        std::array<int, dataset::kNumRoleClasses> roles {};
        for (auto& e : pool)
        {
            matcher::stripTimeFx (e.patch);
            ++roles[(size_t) dataset::roleClassOf (e.role)];
        }
        const juce::File file = juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]);
        if (! dataset::savePool (file, pool)) { std::printf ("error: cannot write %s\n", file.getFullPathName().toRawUTF8()); return 1; }
        std::printf ("pool: %d generated + %d imported -> %s\nroles:", generated, (int) pool.size() - generated, file.getFullPathName().toRawUTF8());
        for (size_t c = 0; c < roles.size(); ++c) std::printf (" %s %d", dataset::roleClasses()[c], roles[c]);
        std::printf ("\n");
        return 0;
    }

    if (mode == "--check-s2p" && argc >= 3)
    {
        // C2 acceptance: held-out renders; the network's first guess against the heuristic matcher's first generation
        // (its three starts and one round of 16 candidates each), each re-rendered on the same note and compared with the
        // target by log-mel distance (mean absolute difference of the mid features).
        const auto pool = dataset::loadPool (juce::File::getCurrentWorkingDirectory().getChildFile (arg (argc, argv, "--pool")));
        if (pool.empty()) { std::printf ("error: no pool\n"); return 1; }
        const ml::ModelRef model { juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]), ml::ComputeUnits::All };
        int wins = 0, judged = 0;
        double netSum = 0.0, matcherSum = 0.0, netMs = 0.0, matchMs = 0.0;
        for (int i = 0; i < count; ++i)
        {
            Patch truth;
            RenderSpec rspec;
            const auto e = patchExample (exampleSeed (seed, i), pool, &truth, &rspec);
            const auto target = offline::render (truth, rspec);
            auto distanceTo = [&] (const Patch& guess)
            {
                const auto f = ml::soundToPatchFeatures (offline::render (guess, rspec), rspec.sampleRate);
                double d = 0.0;
                const size_t half = e.mel.size() / 2;
                for (size_t k = 0; k < half; ++k) d += std::abs (f[k] - e.mel[k]);
                return d / (double) half;
            };
            const double t0 = juce::Time::getMillisecondCounterHiRes();
            ml::Tensor t { { 1, 2, ml::soundToPatchSpec().bins, ml::kSoundToPatchFrames }, e.mel };
            const auto r = ml::ModelHost::shared().predictNow (model, { { { "mel", t } } });
            if (! r.ok) { std::printf ("error: %s\n", r.error.toRawUTF8()); return 1; }
            const Patch guess = soundtopatch::fromOutputs (r.outputs[0]);
            netMs += juce::Time::getMillisecondCounterHiRes() - t0;
            const double t1 = juce::Time::getMillisecondCounterHiRes();
            MatchOptions mo;
            mo.maxEvaluations = 3 + 3 * 16;                        // the starts and one generation
            mo.timeBudgetSeconds = 30.0;
            mo.seed = (uint32_t) i + 1;
            mo.useNetwork = false;                                 // the heuristic matcher alone
            const auto m = matcher::match (target, rspec.sampleRate, mo);
            matchMs += juce::Time::getMillisecondCounterHiRes() - t1;
            const double dn = distanceTo (guess), dm = distanceTo (m.patch);
            netSum += dn; matcherSum += dm; ++judged; wins += dn < dm;
        }
        std::printf ("{\"count\":%d,\"networkCloser\":%d,\"meanDistanceNetwork\":%.4f,\"meanDistanceMatcherGen1\":%.4f,\"networkMs\":%.1f,\"matcherGen1Ms\":%.1f}\n",
                     judged, wins, netSum / judged, matcherSum / judged, netMs / judged, matchMs / judged);
        return 0;
    }

    if (arg (argc, argv, "--recipe") == "patch")
    {
        const auto pool = dataset::loadPool (juce::File::getCurrentWorkingDirectory().getChildFile (arg (argc, argv, "--pool")));
        if (pool.empty()) { std::fprintf (stderr, "no pool: run --make-pool first\n"); return 1; }
        const auto spec2 = ml::soundToPatchSpec();
        juce::StringArray roleClasses, roleDetails;
        for (const auto* c : dataset::roleClasses()) roleClasses.add (c);
        for (const auto& r : roleInfo()) roleDetails.add (r.key);
        roleDetails.add ("unknown");
        const int labelCount = matcher::searchDimensions() + 5;
        const auto poolRoles = std::count_if (pool.begin(), pool.end(), [] (const dataset::PoolEntry& e) { return e.role >= 0; });
        if (poolRoles == 0) std::fprintf (stderr, "warning: the pool has no roles (made before ML-1): every row is unknown\n");
        juce::String header;
        header << "{\"format\":\"vfds\",\"version\":2,\"recipe\":\"patch\",\"seed\":" << (juce::int64) seed << ",\"count\":" << count
               << ",\"sampleRate\":32000,\"melChannels\":2,\"melBins\":" << spec2.bins << ",\"melFrames\":" << ml::kSoundToPatchFrames
               << ",\"continuous\":" << matcher::searchDimensions() << ",\"tables\":" << (int) spec (P::ATable).choices.size()
               << ",\"filters\":" << (int) soundtopatch::filters().size() << ",\"pool\":" << (int) pool.size()
               << ",\"labelCount\":" << labelCount << ",\"poolRoles\":" << (int) poolRoles
               << ",\"roles\":[\"" << roleClasses.joinIntoString ("\",\"") << "\"],\"roleDetails\":[\"" << roleDetails.joinIntoString ("\",\"") << "\"]}\n";
        std::fwrite (header.toRawUTF8(), 1, header.getNumBytesAsUTF8(), stdout);
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        std::array<int, dataset::kNumRoleClasses> roles {};
        bool misaligned = false;
        generateWith (count, [&] (int i) { return patchExample (exampleSeed (seed, i), pool); }, [&] (int, const Example& e)
        {
            if (misaligned || (int) e.labels.size() != labelCount) { misaligned = true; return; }
            std::fwrite (e.labels.data(), sizeof (float), e.labels.size(), stdout);
            std::fwrite (e.mel.data(), sizeof (float), e.mel.size(), stdout);
            ++roles[(size_t) e.labels[e.labels.size() - 2]];
        });
        std::fflush (stdout);
        if (misaligned) { std::fprintf (stderr, "error: a row's label count is not labelCount (%d)\n", labelCount); return 1; }
        const double secs = (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0;
        std::fprintf (stderr, "%d examples in %.1f s (%.0f per minute)\nroles:", count, secs, count / secs * 60.0);
        for (size_t c = 0; c < roles.size(); ++c) std::fprintf (stderr, " %s %d", dataset::roleClasses()[c], roles[c]);
        std::fprintf (stderr, "\n");
        return 0;
    }

    if (arg (argc, argv, "--recipe") != "cutoff")
    {
        std::fprintf (stderr, "usage: VibeForgeDataset --recipe cutoff --seed S --count N [--seconds 1.0] | --compile src dir | --check model.mlmodelc --seed S --count N\n");
        return 2;
    }
    juce::String header;
    header << "{\"format\":\"vfds\",\"version\":1,\"recipe\":\"cutoff\",\"seed\":" << (juce::int64) seed << ",\"count\":" << count
           << ",\"sampleRate\":" << (int) mel.sampleRate << ",\"melBins\":" << mel.bins << ",\"melFrames\":" << frames
           << ",\"labels\":[\"" << kCutoffLabels.joinIntoString ("\",\"") << "\"],\"cutoffMinHz\":" << kCutoffMin
           << ",\"cutoffMaxHz\":" << kCutoffMax << "}\n";
    std::fwrite (header.toRawUTF8(), 1, header.getNumBytesAsUTF8(), stdout);
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    generate (count, seed, mel, seconds, [&] (int, const Example& e)
    {
        std::fwrite (e.labels.data(), sizeof (float), e.labels.size(), stdout);
        std::fwrite (e.mel.data(), sizeof (float), e.mel.size(), stdout);
    });
    std::fflush (stdout);
    const double secs = (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0;
    std::fprintf (stderr, "%d examples in %.1f s (%.0f per minute)\n", count, secs, count / secs * 60.0);
    return 0;
}
