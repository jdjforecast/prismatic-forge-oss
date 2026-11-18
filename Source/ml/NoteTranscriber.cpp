#include "NoteTranscriber.h"
#include "../analysis/AudioFeatures.h"
#include <algorithm>
#include <cmath>

namespace vf::ml::transcribe
{

namespace
{
    // basic_pitch/constants.py
    constexpr double kRate = 22050.0;
    constexpr int kHop = 256;
    constexpr int kWindowSamples = 2 * 22050 - kHop;             // 43844
    constexpr int kWindowFrames = 172;                            // the model's output frames per window
    constexpr int kOverlapFrames = 30;
    constexpr int kOverlapSamples = kOverlapFrames * kHop;
    constexpr int kHopSamples = kWindowSamples - kOverlapSamples;
    constexpr int kKeys = 88, kMidiOffset = 21, kEnergyTolerance = 11;
    constexpr double kFps = (double) (22050 / kHop);              // 86 (integer division, as the reference)

    using Matrix = std::vector<std::array<float, kKeys>>;

    // note_creation.py get_infered_onsets: onsets where the frame activation rises steeply (over 1 and 2 frames).
    void inferOnsets (Matrix& onsets, const Matrix& frames)
    {
        const size_t n = frames.size();
        float maxOnset = 0.0f, maxDiff = 0.0f;
        Matrix diff (n);
        for (size_t t = 0; t < n; ++t)
            for (int k = 0; k < kKeys; ++k)
            {
                maxOnset = std::max (maxOnset, onsets[t][(size_t) k]);
                float d = 1.0e9f;
                for (size_t lag = 1; lag <= 2; ++lag)
                    d = std::min (d, frames[t][(size_t) k] - (t >= lag ? frames[t - lag][(size_t) k] : 0.0f));
                d = t < 2 ? 0.0f : std::max (0.0f, d);
                diff[t][(size_t) k] = d;
                maxDiff = std::max (maxDiff, d);
            }
        if (maxDiff <= 0.0f)
            return;
        for (size_t t = 0; t < n; ++t)
            for (int k = 0; k < kKeys; ++k)
                onsets[t][(size_t) k] = std::max (onsets[t][(size_t) k], maxOnset * diff[t][(size_t) k] / maxDiff);
    }

    double frameTime (int frame)
    {
        // note_creation.py model_frames_to_time: frame times, less a small offset per window.
        const double windowOffset = ((double) kHop / kRate) * (kWindowFrames - (double) kWindowSamples / kHop) + 0.0018;
        return (double) frame * kHop / kRate - windowOffset * std::floor ((double) frame / kWindowFrames);
    }
}

juce::File basicPitchModel (juce::String* error)
{
    return modelInPack ("ai", "models/basic_pitch.mlmodelc", error);
}

Result transcribe (const float* mono, int count, double sampleRate, const juce::File& model, const Options& options,
                   const std::atomic<bool>* cancel)
{
    Result r;
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    if (count <= 0 || sampleRate <= 0.0)
    {
        r.error = "no audio";
        return r;
    }
    juce::AudioBuffer<float> in (1, count);
    in.copyFrom (0, 0, mono, count);
    const auto audio = features::resample (in, sampleRate, kRate);
    const int length = audio.getNumSamples();

    // Windows: half an overlap of silence first, then 43844-sample windows every 36164 samples (inference.py).
    std::vector<float> padded ((size_t) (kOverlapSamples / 2) + (size_t) length, 0.0f);
    std::copy_n (audio.getReadPointer (0), length, padded.begin() + kOverlapSamples / 2);
    std::vector<Features> inputs;
    for (size_t start = 0; start < padded.size(); start += (size_t) kHopSamples)
    {
        Tensor t;
        t.shape = { 1, kWindowSamples, 1 };
        t.data.assign ((size_t) kWindowSamples, 0.0f);
        for (size_t i = 0; i < (size_t) kWindowSamples && start + i < padded.size(); ++i)
            t.data[i] = padded[start + i];
        inputs.push_back ({ { "input_2", std::move (t) } });
    }

    Job job;
    const auto predicted = ModelHost::shared().predictNow ({ model, options.units }, inputs, 0.0, &job);
    if (cancel != nullptr && cancel->load())
    {
        r.error = "cancelled";
        return r;
    }
    if (! predicted.ok)
    {
        r.error = predicted.error;
        return r;
    }
    r.modelMs = predicted.loadMs + predicted.predictMs;

    // Unwrap: drop half the overlap from each window's ends, join, trim to the audio's length (inference.py).
    Matrix frames, onsets;
    const int half = kOverlapFrames / 2;
    for (const auto& out : predicted.outputs)
    {
        const auto note = out.find ("Identity_1"), onset = out.find ("Identity_2");
        if (note == out.end() || onset == out.end() || note->second.data.size() < (size_t) (kWindowFrames * kKeys))
        {
            r.error = "the model's outputs are not Basic Pitch's";
            return r;
        }
        for (int f = half; f < kWindowFrames - half; ++f)
        {
            std::array<float, kKeys> nf {}, of {};
            for (int k = 0; k < kKeys; ++k)
            {
                nf[(size_t) k] = note->second.data[(size_t) (f * kKeys + k)];
                of[(size_t) k] = onset->second.data[(size_t) (f * kKeys + k)];
            }
            frames.push_back (nf);
            onsets.push_back (of);
        }
    }
    const auto keep = (size_t) std::floor (length * (kFps / kRate));
    frames.resize (std::min (frames.size(), keep));
    onsets.resize (frames.size());
    const int n = (int) frames.size();

    // Silence makes no notes: the model normalises each window to its own loudest bin, so a window of digital silence (a
    // dry render's tail) lights up every key. Frames more than 60 dB under the loudest frame (and their two neighbours'
    // worth of decay) are cleared.
    {
        std::vector<float> level ((size_t) n, 0.0f);
        float loudest = 0.0f;
        const float* a = audio.getReadPointer (0);
        for (int t = 0; t < n; ++t)
        {
            double sum = 0.0;
            const int from = t * kHop, to = std::min (length, from + kHop);
            for (int i = from; i < to; ++i) sum += (double) a[i] * a[i];
            level[(size_t) t] = to > from ? (float) std::sqrt (sum / (to - from)) : 0.0f;
            loudest = std::max (loudest, level[(size_t) t]);
        }
        const float floor = loudest * 1.0e-3f;
        for (int t = 0; t < n; ++t)
        {
            float around = 0.0f;
            for (int j = std::max (0, t - 2); j <= std::min (n - 1, t + 2); ++j) around = std::max (around, level[(size_t) j]);
            if (around < floor)
                for (int k = 0; k < kKeys; ++k)
                    frames[(size_t) t][(size_t) k] = onsets[(size_t) t][(size_t) k] = 0.0f;
        }
    }

    // Frequency limits.
    for (int t = 0; t < n; ++t)
        for (int k = 0; k < kKeys; ++k)
            if (k + kMidiOffset < options.minPitch || k + kMidiOffset > options.maxPitch)
                frames[(size_t) t][(size_t) k] = onsets[(size_t) t][(size_t) k] = 0.0f;
    if (options.inferOnsets)
        inferOnsets (onsets, frames);

    // Onset peaks (a local maximum in time) at or over the threshold, latest first (note_creation.py).
    struct Peak { int t, k; };
    std::vector<Peak> peaks;
    for (int t = 1; t + 1 < n; ++t)
        for (int k = 0; k < kKeys; ++k)
        {
            const float v = onsets[(size_t) t][(size_t) k];
            if (v >= options.onsetThreshold && v > onsets[(size_t) t - 1][(size_t) k] && v > onsets[(size_t) t + 1][(size_t) k])
                peaks.push_back ({ t, k });
        }
    std::sort (peaks.begin(), peaks.end(), [] (const Peak& a, const Peak& b) { return a.t != b.t ? a.t > b.t : a.k > b.k; });

    const int minFrames = (int) std::lround (options.minNoteMs / 1000.0 * kFps);
    Matrix remaining = frames;
    struct Event { int start, end, key; float amplitude; };
    std::vector<Event> events;
    auto clearAround = [&remaining] (int t, int k)
    {
        remaining[(size_t) t][(size_t) k] = 0.0f;
        if (k < kKeys - 1) remaining[(size_t) t][(size_t) k + 1] = 0.0f;
        if (k > 0) remaining[(size_t) t][(size_t) k - 1] = 0.0f;
    };
    auto meanOf = [&frames] (int from, int to, int k)
    {
        double s = 0.0;
        for (int t = from; t < to; ++t) s += frames[(size_t) t][(size_t) k];
        return to > from ? (float) (s / (to - from)) : 0.0f;
    };
    for (const auto& p : peaks)
    {
        if (p.t >= n - 1) continue;
        int i = p.t + 1, below = 0;
        while (i < n - 1 && below < kEnergyTolerance)
        {
            below = remaining[(size_t) i][(size_t) p.k] < options.frameThreshold ? below + 1 : 0;
            ++i;
        }
        i -= below;
        if (i - p.t <= minFrames) continue;
        for (int t = p.t; t < i; ++t) clearAround (t, p.k);
        events.push_back ({ p.t, i, p.k, meanOf (p.t, i, p.k) });
    }

    if (options.melodiaTrick)
    {
        // Notes without a detected onset: the strongest remaining energy, followed forwards and backwards.
        for (int guard = 0; guard < n * kKeys; ++guard)
        {
            float best = 0.0f;
            int bt = -1, bk = -1;
            for (int t = 0; t < n; ++t)
                for (int k = 0; k < kKeys; ++k)
                    if (remaining[(size_t) t][(size_t) k] > best) { best = remaining[(size_t) t][(size_t) k]; bt = t; bk = k; }
            if (best <= options.frameThreshold || bt < 0) break;
            remaining[(size_t) bt][(size_t) bk] = 0.0f;
            int i = bt + 1, below = 0;
            while (i < n - 1 && below < kEnergyTolerance)
            {
                below = remaining[(size_t) i][(size_t) bk] < options.frameThreshold ? below + 1 : 0;
                clearAround (i, bk);
                ++i;
            }
            const int end = i - 1 - below;
            i = bt - 1;
            below = 0;
            while (i > 0 && below < kEnergyTolerance)
            {
                below = remaining[(size_t) i][(size_t) bk] < options.frameThreshold ? below + 1 : 0;
                clearAround (i, bk);
                --i;
            }
            const int start = i + 1 + below;
            if (end - start <= minFrames) continue;
            events.push_back ({ start, end, bk, meanOf (start, end, bk) });
        }
    }

    for (const auto& e : events)
        r.notes.push_back ({ frameTime (e.start), frameTime (e.end), e.key + kMidiOffset, e.amplitude });
    std::sort (r.notes.begin(), r.notes.end(), [] (const Note& a, const Note& b) { return a.start < b.start || (! (b.start < a.start) && a.pitch < b.pitch); });
    r.ok = true;
    r.totalMs = juce::Time::getMillisecondCounterHiRes() - t0;
    return r;
}

} // namespace vf::ml::transcribe
