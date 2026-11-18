// F-03: the Core ML model host - golden input (the tiny fixture model, tools/ml/make_test_model.py), caching, compute
// units, async jobs with progress, cancel and timeout, errors, and models handed out from a pack (F-02) only when checked.
#include "ml/ModelHost.h"
#include "packs/Packs.h"
#include "ml/Features.h"
#include "ml/NoteTranscriber.h"
#include "analysis/SoundMatcher.h"
#include "analysis/SoundToPatch.h"
#include "params/ParamTable.h"
#include "render/OfflineRenderer.h"
#include <juce_events/juce_events.h>

using namespace vf;

namespace
{
    juce::File fixtures() { return juce::File (VIBEFORGE_FIXTURES_DIR).getChildFile ("ml"); }

    ml::Features input (std::vector<float> x)
    {
        ml::Tensor t;
        t.shape = { (int) x.size() };
        t.data = std::move (x);
        return { { "x", std::move (t) } };
    }

    juce::File noPacks()
    {
        return juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("vf-tests-no-packs");
    }
}

class MlTests final : public juce::UnitTest
{
public:
    MlTests() : juce::UnitTest ("Model host (F-03)", "Prismatic") {}

    void runTest() override
    {
        juce::TemporaryFile tmp ("mltests");
        const auto dir = tmp.getFile();
        dir.createDirectory();
        auto& host = ml::ModelHost::shared();
        host.unloadAll();

        beginTest ("the fixture compiles to a .mlmodelc");
        juce::String error;
        const auto compiled = ml::ModelHost::compile (fixtures().getChildFile ("tiny_dense.mlmodel"), dir, &error);
        expect (compiled.isDirectory(), error);
        if (! compiled.isDirectory())
            return;

        beginTest ("golden input: CPU exact, every compute unit within half-float tolerance");
        {
            const auto golden = fixtures().getChildFile ("tiny_dense.golden.json");
            const auto cpu = ml::checkGolden ({ compiled, ml::ComputeUnits::CpuOnly }, golden, 1.0e-5);
            expect (cpu.ok && cpu.cases == 3, cpu.error + " max " + juce::String (cpu.maxError));
            for (auto units : { ml::ComputeUnits::CpuAndGpu, ml::ComputeUnits::CpuAndNeuralEngine, ml::ComputeUnits::All })
            {
                const auto r = ml::checkGolden ({ compiled, units }, golden, 2.0e-2);
                expect (r.ok, "units " + juce::String ((int) units) + ": " + r.error + " max " + juce::String (r.maxError));
            }
        }

        beginTest ("loaded once per model and compute units, unloaded on request");
        {
            host.unloadAll();
            const ml::ModelRef ref { compiled, ml::ComputeUnits::CpuOnly };
            const auto first = host.predictNow (ref, { input ({ 1.0f, -2.0f, 0.5f, 3.0f }) });
            expect (first.ok && first.loadMs > 0.0, first.error);
            expect (host.isLoaded (ref));
            const auto second = host.predictNow (ref, { input ({ 1.0f, -2.0f, 0.5f, 3.0f }) });
            expect (second.ok && second.loadMs == 0.0, "cached: no second load");
            expect (! host.isLoaded ({ compiled, ml::ComputeUnits::CpuAndGpu }), "per compute units");
            expect (first.outputs.size() == 1 && first.outputs[0].count ("y") == 1);
            if (first.ok)
            {
                const auto& y = first.outputs[0].at ("y");
                expect (y.shape == std::vector<int> { 3 } && std::abs (y.data[0] - 4.35f) < 1.0e-5f && y.data[1] == 0.0f);
            }
            host.unloadAll();
            expectEquals (host.loadedCount(), 0);
        }

        beginTest ("async on the worker: progress reaches 1, outputs in input order");
        {
            std::vector<ml::Features> inputs;
            for (int i = 0; i < 64; ++i)
                inputs.push_back (input ({ (float) i, 0.0f, 0.0f, 0.0f }));
            juce::WaitableEvent finished;
            ml::Result got;
            auto job = host.predict ({ compiled, ml::ComputeUnits::CpuOnly }, inputs, 30.0,
                                     [&] (ml::Result r) { got = std::move (r); finished.signal(); }, false);
            expect (finished.wait (30000), "finished");
            expect (got.ok && got.outputs.size() == 64, got.error);
            expect (job->finished() && std::abs (job->progress() - 1.0f) < 1.0e-6f);
            if (got.ok)
                expect (std::abs (got.outputs[10].at ("y").data[0] - (0.5f * 10.0f + 0.1f)) < 1.0e-4f, "row 10 is input 10");
        }

        beginTest ("cancel and timeout: no outputs");
        {
            ml::Job cancelled;
            cancelled.cancel();
            const auto c = host.predictNow ({ compiled, ml::ComputeUnits::CpuOnly }, { input ({ 1, 2, 3, 4 }) }, 0.0, &cancelled);
            expect (! c.ok && c.cancelled && c.outputs.empty());

            host.unloadAll();
            const auto t = host.predictNow ({ compiled, ml::ComputeUnits::CpuOnly }, { input ({ 1, 2, 3, 4 }) }, 1.0e-9);
            expect (! t.ok && t.timedOut && t.outputs.empty(), "a load takes longer than a nanosecond");

            // Async cancel right away: either it was too late (all outputs) or nothing comes back.
            std::vector<ml::Features> many (2000, input ({ 1, 2, 3, 4 }));
            juce::WaitableEvent finished;
            ml::Result got;
            auto job = host.predict ({ compiled, ml::ComputeUnits::CpuOnly }, many, 0.0,
                                     [&] (ml::Result r) { got = std::move (r); finished.signal(); }, false);
            job->cancel();
            expect (finished.wait (30000));
            expect ((got.cancelled && got.outputs.empty()) || (got.ok && got.outputs.size() == 2000));
        }

        beginTest ("errors come back as text, never a crash");
        {
            const auto missing = host.predictNow ({ dir.getChildFile ("none.mlmodelc"), ml::ComputeUnits::CpuOnly }, { input ({ 1, 2, 3, 4 }) });
            expect (! missing.ok && missing.error.contains ("no compiled model"));
            const auto wrongShape = host.predictNow ({ compiled, ml::ComputeUnits::CpuOnly }, { input ({ 1, 2, 3 }) });
            expect (! wrongShape.ok && wrongShape.error.isNotEmpty(), "3 values for a 4-input model");
            ml::Features bad = input ({ 1, 2, 3, 4 });
            bad["x"].shape = { 5 };
            const auto mismatch = host.predictNow ({ compiled, ml::ComputeUnits::CpuOnly }, { bad });
            expect (! mismatch.ok && mismatch.error.contains ("shape"));
            juce::String compileError;
            expect (ml::ModelHost::compile (dir.getChildFile ("nothing.mlmodel"), dir, &compileError) == juce::File() && compileError.isNotEmpty());
        }

        beginTest ("from a pack: only when every file of the model checked out");
        {
            const auto base = dir.getChildFile ("music");
            const packs::Folders folders { base.getChildFile ("Packs"), base.getChildFile ("Expansions"),
                                           base.getChildFile ("styles.user.json"), base.getChildFile (".pack-hashes.json") };
            const auto aiDir = folders.packs.getChildFile ("AI");
            const auto modelDir = aiDir.getChildFile ("models/tiny_dense.mlmodelc");
            modelDir.getParentDirectory().createDirectory();
            expect (compiled.copyDirectoryTo (modelDir));
            juce::StringArray entries;
            for (const auto& f : juce::RangedDirectoryIterator (modelDir, true, "*", juce::File::findFiles))
                entries.add (R"({ "path": ")" + f.getFile().getRelativePathFrom (aiDir) + R"(", "sha256": ")"
                             + packs::sha256 (f.getFile()) + R"(" })");
            aiDir.getChildFile ("manifest.json").replaceWithText (
                R"({ "schemaVersion": 1, "id": "ai", "name": "AI", "version": "1.0", "files": [ )" + entries.joinIntoString (", ")
                + R"J( ], "licences": [ { "name": "Test model (ours)", "ledger": "Our own engine renders" } ] })J");

            juce::String why;
            expect (ml::modelInPack ("ai", "models/tiny_dense.mlmodelc", &why) == juce::File(), "not scanned yet: no AI pack");
            expect (why.contains ("Needs the ai pack"), why);

            packs::setFolders (folders);
            packs::scanNowForTests (false);
            const auto found = ml::modelInPack ("ai", "models/tiny_dense.mlmodelc", &why);
            expect (found == modelDir, why);
            const auto r = ml::checkGolden ({ found, ml::ComputeUnits::CpuOnly }, fixtures().getChildFile ("tiny_dense.golden.json"), 1.0e-5);
            expect (r.ok, r.error);
            expect (ml::modelInPack ("ai", "models/other.mlmodelc", &why) == juce::File() && why.contains ("no model"));

            // One byte of the model changes: the pack scan skips it and the host is not handed the model.
            juce::File victim;
            for (const auto& f : juce::RangedDirectoryIterator (modelDir, true, "*", juce::File::findFiles))
                if (f.getFile().getSize() > 0) { victim = f.getFile(); break; }
            juce::MemoryBlock bytes;
            victim.loadFileAsData (bytes);
            static_cast<char*> (bytes.getData())[0] ^= 1;
            victim.replaceWithData (bytes.getData(), bytes.getSize());
            packs::scanNowForTests (true);
            expect (ml::modelInPack ("ai", "models/tiny_dense.mlmodelc", &why) == juce::File() && why.contains ("skipped"), why);

            packs::setFolders ({ noPacks().getChildFile ("Packs"), noPacks().getChildFile ("Expansions"),
                                 noPacks().getChildFile ("styles.user.json"), noPacks().getChildFile (".pack-hashes.json") });
        }

        beginTest ("C1 toy model: golden input (PyTorch's outputs) and the plug-in's own path (render -> log-mel -> ModelHost)");
        {
            const auto toy = ml::ModelHost::compile (fixtures().getChildFile ("toy_cutoff.mlpackage"), dir, &error);
            expect (toy.isDirectory(), error);
            if (toy.isDirectory())
            {
                const auto golden = fixtures().getChildFile ("toy_cutoff.golden.json");
                const auto cpu = ml::checkGolden ({ toy, ml::ComputeUnits::CpuOnly }, golden, 0.01);
                expect (cpu.ok && cpu.cases == 3, cpu.error + " max " + juce::String (cpu.maxError));
                const auto all = ml::checkGolden ({ toy, ml::ComputeUnits::All }, golden, 0.02);
                expect (all.ok, all.error + " max " + juce::String (all.maxError));

                // A saw through LP24 at three cutoffs, rendered and featurised here as the plug-in would.
                const ml::MelSpec mel;
                for (double hz : { 200.0, 1000.0, 4000.0 })
                {
                    Patch p = Patch::defaults();
                    p[P::ATable] = 0.0f; p[P::BLevel] = 0.0f; p[P::SubLevel] = 0.0f; p[P::NoiseLevel] = 0.0f;
                    p[P::FltType] = (float) FilterType::LP24; p[P::FltCutoff] = (float) hz; p[P::FltRes] = 0.2f;
                    p[P::FltEnvAmt] = 0.0f; p[P::FltKeytrack] = 0.0f; p[P::AmpA] = 0.002f; p[P::AmpS] = 1.0f;
                    RenderSpec r;
                    r.sampleRate = mel.sampleRate;
                    r.seconds = 1.0;
                    r.fx = false;
                    r.notes.push_back ({ 0.0, 1.0, 48, 0.8f });
                    const auto mono = ml::monoOf (offline::render (p, r));
                    ml::Tensor t { { 1, 1, mel.bins, ml::melFrames ((int) mono.size(), mel) }, ml::logMel (mono.data(), (int) mono.size(), mel) };
                    const auto res = host.predictNow ({ toy, ml::ComputeUnits::All }, { { { "mel", t } } });
                    expect (res.ok && res.outputs.size() == 1, res.error);
                    if (res.ok)
                    {
                        const double predicted = 20.0 * std::pow (1000.0, (double) res.outputs[0].at ("cutoff").data[0]);
                        const double octaves = std::abs (std::log2 (predicted / hz));
                        expect (octaves <= 1.0 / 3.0, juce::String (hz) + " Hz predicted as " + juce::String (predicted, 0) + " Hz");
                    }
                }
            }
        }

        beginTest ("B2 Basic Pitch: golden input against Spotify's package (coremltools), and notes of a rendered melody");
        {
            const auto bp = ml::ModelHost::compile (fixtures().getChildFile ("basic_pitch.mlpackage"), dir, &error);
            expect (bp.isDirectory(), error);
            if (bp.isDirectory())
            {
                ml::Tensor x { { 1, 43844, 1 }, std::vector<float> (43844) };
                for (int n = 0; n < 43844; ++n)
                    x.data[(size_t) n] = (float) (0.5 * std::sin (2.0 * juce::MathConstants<double>::pi * 440.0 * n / 22050.0));
                const auto golden = juce::JSON::parse (fixtures().getChildFile ("basic_pitch.golden.json"));
                const auto r = host.predictNow ({ bp, ml::ComputeUnits::CpuOnly }, { { { "input_2", x } } });
                expect (r.ok && r.outputs.size() == 1, r.error);
                if (r.ok && golden["points"].isArray())
                {
                    double worst = 0.0;
                    const auto& note = r.outputs[0].at ("Identity_1").data;
                    const auto& onset = r.outputs[0].at ("Identity_2").data;
                    for (const auto& pt : *golden["points"].getArray())
                    {
                        const auto i = (size_t) ((int) pt["frame"] * 88 + (int) pt["key"]);
                        worst = std::max (worst, std::abs ((double) note[i] - (double) pt["note"]));
                        worst = std::max (worst, std::abs ((double) onset[i] - (double) pt["onset"]));
                    }
                    expect (worst < 0.02, "max |ours - coremltools| " + juce::String (worst, 4));
                }

                // A dry saw melody of 12 notes from our engine: at least 10 found (onset within 50 ms, same pitch), and the
                // silence after it makes no notes.
                Patch p = Patch::defaults();
                p[P::ATable] = 0.0f; p[P::BOn] = 0.0f; p[P::AUnison] = 1.0f; p[P::FltCutoff] = 6000.0f; p[P::FltEnvAmt] = 0.0f;
                p[P::AmpS] = 0.8f; p[P::AmpR] = 0.05f;
                RenderSpec spec;
                spec.sampleRate = 48000.0;
                spec.fx = false;
                spec.seconds = 6.0;
                const int melody[] { 60, 64, 67, 72, 71, 67, 65, 62, 60, 57, 55, 60 };
                for (int k = 0; k < 12; ++k) spec.notes.push_back ({ 0.2 + 0.35 * k, 0.3, melody[k], 0.8f });
                const auto mono = ml::monoOf (offline::render (p, spec));
                const auto heard = ml::transcribe::transcribe (mono.data(), (int) mono.size(), 48000.0, bp);
                expect (heard.ok, heard.error);
                int found = 0, late = 0;
                for (int k = 0; k < 12; ++k)
                    for (const auto& n : heard.notes)
                        if (n.pitch == melody[k] && std::abs (n.start - (0.2 + 0.35 * k)) <= 0.05) { ++found; break; }
                for (const auto& n : heard.notes) late += n.start > 4.6 ? 1 : 0;
                expect (found >= 10, juce::String (found) + " of 12 found, " + juce::String ((int) heard.notes.size()) + " notes");
                expectEquals (late, 0, "no notes in the silence after the melody");
            }
        }

        beginTest ("C2 sound -> patch: golden input (PyTorch's outputs) and a seeded match finds the sound it was given");
        {
            const auto s2p = ml::ModelHost::compile (fixtures().getChildFile ("sound_to_patch.mlpackage"), dir, &error);
            expect (s2p.isDirectory(), error);
            if (s2p.isDirectory())
            {
                const auto golden = ml::checkGolden ({ s2p, ml::ComputeUnits::CpuOnly }, fixtures().getChildFile ("sound_to_patch.golden.json"), 0.02);
                expect (golden.ok && golden.cases == 1, golden.error + " max " + juce::String (golden.maxError));

                // A sound from a known patch: the network's guess decodes into a playable patch, and a match seeded with
                // the true patch ends at least as close as the heuristic first generation.
                Patch truth = Patch::defaults();
                matcher::stripTimeFx (truth);
                truth[P::FltCutoff] = 1500.0f; truth[P::FltRes] = 0.3f; truth[P::AmpS] = 1.0f;
                RenderSpec r;
                r.sampleRate = 32000.0;
                r.seconds = 2.0;
                r.notes.push_back ({ 0.0, 1.6, 48, 0.8f });
                const auto audio = offline::render (truth, r);
                const auto guess = soundtopatch::guess (audio, r.sampleRate, s2p);
                expect (guess.has_value(), "a guess");
                if (guess)
                {
                    const auto heard = offline::render (*guess, r);
                    expect (heard.getMagnitude (0, heard.getNumSamples()) > 1.0e-3f, "the guess plays");
                }
                MatchOptions plain, seeded;
                plain.maxEvaluations = seeded.maxEvaluations = 3 + 3 * 16 + 4;
                plain.useNetwork = seeded.useNetwork = false;
                plain.threads = seeded.threads = 2;
                seeded.seedPatch = truth;
                const auto a = matcher::match (audio, r.sampleRate, plain), b = matcher::match (audio, r.sampleRate, seeded);
                expect (b.distance <= a.distance + 1.0e-4f, "seeded " + juce::String (b.distance, 4) + " vs " + juce::String (a.distance, 4));
            }
        }

        host.unloadAll();
        dir.deleteRecursively();
    }
};

static MlTests mlTests;
