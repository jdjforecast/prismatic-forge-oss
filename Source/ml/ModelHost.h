#pragma once

#include <juce_core/juce_core.h>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <vector>

// Core ML model host (F-03, PROGRAM 3.2): the only code that touches Core ML (Objective-C++ stays in ModelHost.mm).
//
// Never on the audio thread. Models load lazily on the host's own worker thread, stay cached (per model and compute
// units) and are dropped when macOS reports memory pressure. Results come back through a callback; they reach the audio
// thread only through the existing Handoff / parameter writes, like every other worker result.
//
// Models ship compiled (.mlmodelc folders) in a pack (F-02): `modelInPack` hands one out only when every file under it
// checked out against the pack's manifest. Each model has a golden-input test (`checkGolden`), so a conversion change
// that moves its outputs is caught.
namespace vf::ml
{

// Where a model may run. Convolutional / transformer encoders: CpuAndNeuralEngine; CpuAndGpu is the fallback.
enum class ComputeUnits { CpuOnly, CpuAndGpu, CpuAndNeuralEngine, All };

// A float32 tensor, row-major. Core ML's float16 / double / int32 outputs are converted.
struct Tensor
{
    std::vector<int> shape;
    std::vector<float> data;
};
using Features = std::map<juce::String, Tensor>;

struct ModelRef
{
    juce::File compiled;                         // a .mlmodelc folder
    ComputeUnits units = ComputeUnits::All;
};

struct Result
{
    bool ok = false;
    bool cancelled = false, timedOut = false;
    juce::String error;
    std::vector<Features> outputs;               // one per input, in order (empty unless ok)
    double loadMs = 0.0;                         // 0 when the model was already loaded
    double predictMs = 0.0;
};

// A request in flight on the host's worker.
class Job
{
public:
    void cancel() noexcept { cancelled = true; }
    bool isCancelled() const noexcept { return cancelled.load(); }
    float progress() const noexcept;             // inputs done / inputs, 0..1
    bool finished() const noexcept { return done.load(); }

private:
    friend class ModelHost;
    std::atomic<bool> cancelled { false }, done { false };
    std::atomic<int> completed { 0 };
    int total = 0;
};

class ModelHost
{
public:
    static ModelHost& shared();                   // process-wide; deleted when the plug-in module unloads

    // Runs on the host's worker: loads the model if needed, predicts each input, then calls onDone - on the message
    // thread, or on the worker when onMessageThread is false (tools, tests). Cancel and the timeout (seconds from the
    // start, 0 = none) are checked before the load, after it and between inputs: Core ML cannot interrupt a load or a
    // prediction that is running, so one finishes first and the job then reports cancelled / timedOut with no outputs.
    std::shared_ptr<Job> predict (const ModelRef& model, std::vector<Features> inputs, double timeoutSeconds,
                                  std::function<void (Result)> onDone, bool onMessageThread = true);

    // The same on the calling thread: a worker or a tool, never the audio thread (and not the message thread in the
    // plug-in, where a first load can take seconds).
    Result predictNow (const ModelRef& model, const std::vector<Features>& inputs, double timeoutSeconds = 0.0,
                       Job* job = nullptr);

    bool isLoaded (const ModelRef& model) const;
    int loadedCount() const;
    void unloadAll();                             // also when macOS reports memory pressure

    // Dev / tests: compiles a .mlmodel / .mlpackage into dstDir/<name>.mlmodelc (Core ML compiles on this Mac; packs
    // ship the compiled folder).
    static juce::File compile (const juce::File& source, const juce::File& dstDir, juce::String* error = nullptr);

    ~ModelHost();

private:
    ModelHost();
    struct Impl;
    std::unique_ptr<Impl> impl;
    struct Holder;
};

// A model inside a pack (F-02): the .mlmodelc folder `path` of pack `packId`, when the pack is installed, checked, and
// every file under that folder is a listed file whose SHA-256 matched. Otherwise an invalid File and why ("Needs the AI
// pack", "a file of the model was skipped: ...").
juce::File modelInPack (const juce::String& packId, const juce::String& path, juce::String* error = nullptr);

// Golden-input check: the golden JSON (`input` / `output` names, `cases` [{<input>: [...], <output>: [...]}], inputs as
// flat vectors of the model's input shape) through the model; the largest |output - golden|, or an error. ok = every
// value within `tolerance`.
struct GoldenReport
{
    bool ok = false;
    juce::String error;
    double maxError = 0.0;
    int cases = 0;
};
GoldenReport checkGolden (const ModelRef& model, const juce::File& goldenJson, double tolerance);

} // namespace vf::ml
