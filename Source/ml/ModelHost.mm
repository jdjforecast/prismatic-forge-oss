// Objective-C++ (ARC): the Core ML side of ModelHost (F-03). Nothing here runs on the audio thread.
#include "ModelHost.h"
#include "../packs/Packs.h"
#include <juce_events/juce_events.h>
#import <CoreML/CoreML.h>
#import <Foundation/Foundation.h>
#include <dispatch/dispatch.h>
#include <mutex>

namespace vf::ml
{

namespace
{
    MLComputeUnits toCoreMl (ComputeUnits u)
    {
        switch (u)
        {
            case ComputeUnits::CpuOnly:            return MLComputeUnitsCPUOnly;
            case ComputeUnits::CpuAndGpu:          return MLComputeUnitsCPUAndGPU;
            case ComputeUnits::CpuAndNeuralEngine: return MLComputeUnitsCPUAndNeuralEngine;
            case ComputeUnits::All:                return MLComputeUnitsAll;
        }
        return MLComputeUnitsAll;
    }

    juce::String describe (NSError* e)
    {
        return e != nil ? juce::String::fromUTF8 (e.localizedDescription.UTF8String) : juce::String ("unknown error");
    }

    NSString* _Nonnull ns (const juce::String& s)
    {
        NSString* r = [NSString stringWithUTF8String: s.toRawUTF8()];
        return (NSString* _Nonnull) (r != nil ? r : @"");
    }

    NSURL* _Nonnull urlOf (const juce::File& f)
    {
        return [NSURL fileURLWithPath: ns (f.getFullPathName())];
    }

    juce::String cacheKey (const ModelRef& m)
    {
        return m.compiled.getFullPathName() + "|" + juce::String ((int) m.units);
    }

    double nowMs() { return juce::Time::getMillisecondCounterHiRes(); }

    // Tensor -> MLMultiArray (the tensor's shape) of the type the model's input asks for: float32, or int32 (token ids,
    // B3: rounded) / float16 / double, converted here.
    MLMultiArray* toArray (const Tensor& t, MLMultiArrayDataType type, juce::String& error)
    {
        size_t count = 1;
        NSMutableArray<NSNumber*>* shape = [NSMutableArray array];
        for (int d : t.shape)
        {
            if (d <= 0) { error = "a tensor dimension is not positive"; return nil; }
            [shape addObject: @(d)];
            count *= (size_t) d;
        }
        if (t.shape.empty() || count != t.data.size())
        {
            error = "the tensor's data does not match its shape";
            return nil;
        }
        if (type != MLMultiArrayDataTypeInt32 && type != MLMultiArrayDataTypeFloat16 && type != MLMultiArrayDataTypeDouble)
            type = MLMultiArrayDataTypeFloat32;
        NSError* e = nil;
        MLMultiArray* a = [[MLMultiArray alloc] initWithShape: shape dataType: type error: &e];
        if (a == nil) { error = describe (e); return nil; }
        const auto rank = t.shape.size();
        const float* src = t.data.data();
        const std::vector<int> dims = t.shape;
        [a getMutableBytesWithHandler: ^(void* bytes, NSInteger, NSArray<NSNumber*>* strides)
        {
            std::vector<size_t> index (rank, 0);
            for (size_t i = 0; i < count; ++i)
            {
                size_t offset = 0;
                for (size_t d = 0; d < rank; ++d)
                    offset += index[d] * (size_t) strides[d].integerValue;
                switch (type)
                {
                    case MLMultiArrayDataTypeInt32:   static_cast<int32_t*> (bytes)[offset] = (int32_t) std::lround (src[i]); break;
                    case MLMultiArrayDataTypeFloat16: static_cast<_Float16*> (bytes)[offset] = (_Float16) src[i]; break;
                    case MLMultiArrayDataTypeDouble:  static_cast<double*> (bytes)[offset] = (double) src[i]; break;
                    default:                          static_cast<float*> (bytes)[offset] = src[i]; break;
                }
                for (size_t d = rank; d-- > 0;)                   // next row-major index
                {
                    if (++index[d] < (size_t) dims[d]) break;
                    index[d] = 0;
                }
            }
        }];
        return a;
    }

    // MLMultiArray (any numeric type, any strides) -> Tensor.
    Tensor fromArray (MLMultiArray* a)
    {
        Tensor t;
        size_t count = 1;
        for (NSNumber* n in a.shape)
        {
            t.shape.push_back (n.intValue);
            count *= (size_t) n.integerValue;
        }
        t.data.resize (count);
        float* dst = t.data.data();
        const std::vector<int> dims = t.shape;
        const auto rank = dims.size();
        const auto type = a.dataType;
        [a getBytesWithHandler: ^(const void* bytes, NSInteger)
        {
            NSArray<NSNumber*>* strides = a.strides;
            std::vector<size_t> index (rank, 0);
            for (size_t i = 0; i < count; ++i)
            {
                size_t offset = 0;
                for (size_t d = 0; d < rank; ++d)
                    offset += index[d] * (size_t) strides[d].integerValue;
                float v = 0.0f;
                switch (type)
                {
                    case MLMultiArrayDataTypeFloat32: v = static_cast<const float*> (bytes)[offset]; break;
                    case MLMultiArrayDataTypeDouble:  v = (float) static_cast<const double*> (bytes)[offset]; break;
                    case MLMultiArrayDataTypeFloat16: v = (float) static_cast<const _Float16*> (bytes)[offset]; break;
                    case MLMultiArrayDataTypeInt32:   v = (float) static_cast<const int32_t*> (bytes)[offset]; break;
                    default: break;
                }
                dst[i] = v;
                for (size_t d = rank; d-- > 0;)
                {
                    if (++index[d] < (size_t) dims[d]) break;
                    index[d] = 0;
                }
            }
        }];
        return t;
    }
}

//==============================================================================
float Job::progress() const noexcept
{
    return total > 0 ? (float) completed.load() / (float) total : (done.load() ? 1.0f : 0.0f);
}

struct ModelHost::Impl
{
    mutable std::mutex lock;                                   // the cache only; never held while Core ML works
    std::map<juce::String, MLModel*> cache;                    // strong (ARC)
    dispatch_queue_t pressureQueue = nil;                      // serial: flushed after cancel, so no handler outlives us
    dispatch_source_t pressure = nil;
    juce::ThreadPool worker { juce::ThreadPoolOptions{}.withThreadName ("Prismatic Forge ML").withNumberOfThreads (1) };

    MLModel* cached (const ModelRef& m) const
    {
        std::lock_guard<std::mutex> l (lock);
        const auto it = cache.find (cacheKey (m));
        return it != cache.end() ? it->second : nil;
    }
};

// Deleted with the other JUCE singletons when the plug-in module unloads: the worker is stopped (jobs see cancel).
struct ModelHost::Holder : public juce::DeletedAtShutdown
{
    ModelHost host;
    ~Holder() override { instance = nullptr; }
    static inline Holder* instance = nullptr;
};

ModelHost& ModelHost::shared()
{
    static std::mutex m;
    std::lock_guard<std::mutex> l (m);
    if (Holder::instance == nullptr)
        Holder::instance = new Holder();
    return Holder::instance->host;
}

ModelHost::ModelHost() : impl (std::make_unique<Impl>())
{
    // Memory pressure: drop every loaded model (they load again on the next use).
    impl->pressureQueue = dispatch_queue_create ("com.prismaticforge.ml.pressure", DISPATCH_QUEUE_SERIAL);
    impl->pressure = dispatch_source_create (DISPATCH_SOURCE_TYPE_MEMORYPRESSURE, 0,
                                             DISPATCH_MEMORYPRESSURE_WARN | DISPATCH_MEMORYPRESSURE_CRITICAL,
                                             impl->pressureQueue);
    if (impl->pressure != nil)
    {
        auto* self = impl.get();
        dispatch_source_set_event_handler (impl->pressure, ^{
            std::lock_guard<std::mutex> l (self->lock);
            self->cache.clear();
        });
        dispatch_resume (impl->pressure);
    }
}

ModelHost::~ModelHost()
{
    if (impl->pressure != nil)
    {
        dispatch_source_cancel (impl->pressure);
        dispatch_sync (impl->pressureQueue, ^{});              // a handler already running finishes first
    }
    // Queued jobs are dropped; a running one is waited for (Core ML cannot be interrupted, and killing a thread inside
    // it is worse than waiting). Their callbacks check nothing of ours after predictNow returns.
    impl->worker.removeAllJobs (true, -1);
    unloadAll();
}

bool ModelHost::isLoaded (const ModelRef& model) const
{
    return impl->cached (model) != nil;
}

int ModelHost::loadedCount() const
{
    std::lock_guard<std::mutex> l (impl->lock);
    return (int) impl->cache.size();
}

void ModelHost::unloadAll()
{
    std::lock_guard<std::mutex> l (impl->lock);
    impl->cache.clear();
}

Result ModelHost::predictNow (const ModelRef& model, const std::vector<Features>& inputs, double timeoutSeconds, Job* job)
{
    @autoreleasepool
    {
        Result r;
        const double start = nowMs();
        auto stopped = [&]
        {
            if (job != nullptr && job->isCancelled())
                r.cancelled = true;
            else if (timeoutSeconds > 0.0 && nowMs() - start > timeoutSeconds * 1000.0)
                r.timedOut = true;
            else if (auto* pool = juce::ThreadPoolJob::getCurrentThreadPoolJob(); pool != nullptr && pool->shouldExit())
                r.cancelled = true;
            if (r.cancelled || r.timedOut)
            {
                r.outputs.clear();
                r.error = r.cancelled ? "cancelled" : "timed out";
                return true;
            }
            return false;
        };
        if (stopped())
            return r;

        MLModel* mlModel = impl->cached (model);
        if (mlModel == nil)
        {
            if (! model.compiled.isDirectory())
            {
                r.error = "no compiled model at " + model.compiled.getFullPathName();
                return r;
            }
            const double t0 = nowMs();
            MLModelConfiguration* config = [[MLModelConfiguration alloc] init];
            config.computeUnits = toCoreMl (model.units);
            NSError* e = nil;
            mlModel = [MLModel modelWithContentsOfURL: urlOf (model.compiled) configuration: config error: &e];
            if (mlModel == nil)
            {
                r.error = "could not load " + model.compiled.getFileName() + ": " + describe (e);
                return r;
            }
            r.loadMs = nowMs() - t0;
            std::lock_guard<std::mutex> l (impl->lock);
            impl->cache[cacheKey (model)] = mlModel;
        }
        if (stopped())
            return r;

        const double t1 = nowMs();
        for (const auto& features : inputs)
        {
            NSMutableDictionary<NSString*, id>* dict = [NSMutableDictionary dictionary];
            NSDictionary<NSString*, MLFeatureDescription*>* described = mlModel.modelDescription.inputDescriptionsByName;
            for (const auto& [name, tensor] : features)
            {
                juce::String error;
                MLFeatureDescription* d = described[ns (name)];
                const auto type = d != nil && d.multiArrayConstraint != nil ? d.multiArrayConstraint.dataType
                                                                            : MLMultiArrayDataTypeFloat32;
                MLMultiArray* a = toArray (tensor, type, error);
                if (a == nil)
                {
                    r.outputs.clear();
                    r.error = "input " + name + ": " + error;
                    return r;
                }
                [dict setObject: (MLMultiArray* _Nonnull) a forKey: ns (name)];
            }
            NSError* e = nil;
            MLDictionaryFeatureProvider* provider = [[MLDictionaryFeatureProvider alloc] initWithDictionary: dict error: &e];
            id<MLFeatureProvider> out = provider != nil ? [mlModel predictionFromFeatures: (MLDictionaryFeatureProvider* _Nonnull) provider error: &e] : nil;
            if (out == nil)
            {
                r.outputs.clear();
                r.error = "prediction failed: " + describe (e);
                return r;
            }
            Features result;
            for (NSString* name in out.featureNames)
                if (MLFeatureValue* v = [out featureValueForName: name]; v.multiArrayValue != nil)
                    result[juce::String::fromUTF8 (name.UTF8String)] = fromArray (v.multiArrayValue);
            r.outputs.push_back (std::move (result));
            if (job != nullptr)
                ++job->completed;
            if (stopped())
                return r;
        }
        r.predictMs = nowMs() - t1;
        r.ok = true;
        return r;
    }
}

std::shared_ptr<Job> ModelHost::predict (const ModelRef& model, std::vector<Features> inputs, double timeoutSeconds,
                                         std::function<void (Result)> onDone, bool onMessageThread)
{
    auto job = std::make_shared<Job>();
    job->total = (int) inputs.size();
    impl->worker.addJob ([this, job, model, ins = std::move (inputs), timeoutSeconds, done = std::move (onDone), onMessageThread]
    {
        auto result = predictNow (model, ins, timeoutSeconds, job.get());
        job->done = true;
        if (! done)
            return;
        if (onMessageThread)
            juce::MessageManager::callAsync ([done, res = std::move (result)]() mutable { done (std::move (res)); });
        else
            done (std::move (result));
    });
    return job;
}

juce::File ModelHost::compile (const juce::File& source, const juce::File& dstDir, juce::String* error)
{
    @autoreleasepool
    {
        NSError* e = nil;
        NSURL* compiled = [MLModel compileModelAtURL: urlOf (source) error: &e];
        if (compiled == nil)
        {
            if (error != nullptr) *error = "could not compile " + source.getFileName() + ": " + describe (e);
            return {};
        }
        const juce::File from (juce::String::fromUTF8 (compiled.path.UTF8String));
        const auto to = dstDir.getChildFile (source.getFileNameWithoutExtension() + ".mlmodelc");
        dstDir.createDirectory();
        to.deleteRecursively();
        if (! from.moveFileTo (to) && ! from.copyDirectoryTo (to))
        {
            if (error != nullptr) *error = "could not write " + to.getFullPathName();
            return {};
        }
        from.deleteRecursively();
        return to;
    }
}

//==============================================================================
juce::File modelInPack (const juce::String& packId, const juce::String& path, juce::String* error)
{
    auto fail = [error] (const juce::String& why) { if (error != nullptr) *error = why; return juce::File(); };
    const auto& snap = packs::current();
    const auto* pack = snap.find (packId);
    if (pack == nullptr)
        return fail ("Needs the " + packId + " pack");
    if (pack->checking)
        return fail ("The " + pack->name + " pack is still being checked");
    const auto prefix = path.trimCharactersAtEnd ("/") + "/";
    for (const auto& s : snap.skipped)
        if (s.pack == pack->dir.getFileName() && s.file.startsWith (prefix))
            return fail ("a file of the model was skipped: " + s.file + " (" + s.reason + ")");
    int files = 0;
    for (const auto& f : pack->files)
        if (f.path.startsWith (prefix))
        {
            if (! f.verified)
                return fail ("The " + pack->name + " pack is still being checked");
            ++files;
        }
    if (files == 0)
        return fail ("The " + pack->name + " pack has no model at " + path);
    return pack->dir.getChildFile (path);
}

GoldenReport checkGolden (const ModelRef& model, const juce::File& goldenJson, double tolerance)
{
    GoldenReport report;
    const auto root = juce::JSON::parse (goldenJson.loadFileAsString());
    const auto inputName = root["input"].toString(), outputName = root["output"].toString();
    const auto* cases = root["cases"].getArray();
    if (inputName.isEmpty() || outputName.isEmpty() || cases == nullptr || cases->isEmpty())
    {
        report.error = "golden file has no input / output names or no cases";
        return report;
    }
    std::vector<int> shape;
    if (const auto* s = root["inputShape"].getArray())
        for (const auto& d : *s)
            shape.push_back ((int) d);

    std::vector<Features> inputs;
    std::vector<std::vector<float>> expected;
    for (const auto& c : *cases)
    {
        Tensor t;
        std::vector<float> want;
        if (const auto* x = c[juce::Identifier (inputName)].getArray())
            for (const auto& v : *x) t.data.push_back ((float) (double) v);
        if (const auto* y = c[juce::Identifier (outputName)].getArray())
            for (const auto& v : *y) want.push_back ((float) (double) v);
        t.shape = shape.empty() ? std::vector<int> { (int) t.data.size() } : shape;
        inputs.push_back ({ { inputName, std::move (t) } });
        expected.push_back (std::move (want));
    }

    const auto r = ModelHost::shared().predictNow (model, inputs);
    if (! r.ok)
    {
        report.error = r.error;
        return report;
    }
    for (size_t i = 0; i < expected.size(); ++i)
    {
        const auto it = r.outputs[i].find (outputName);
        if (it == r.outputs[i].end() || it->second.data.size() != expected[i].size())
        {
            report.error = "case " + juce::String ((int) i + 1) + ": output " + outputName + " missing or the wrong size";
            return report;
        }
        for (size_t k = 0; k < expected[i].size(); ++k)
            report.maxError = std::max (report.maxError, (double) std::abs (it->second.data[k] - expected[i][k]));
    }
    report.cases = (int) expected.size();
    report.ok = report.maxError <= tolerance;
    return report;
}

} // namespace vf::ml
