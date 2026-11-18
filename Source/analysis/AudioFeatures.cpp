#include "AudioFeatures.h"
#include "../dsp/Fft.h"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace vf::features
{

namespace
{
    float hzToMel (float hz) { return 2595.0f * std::log10 (1.0f + hz / 700.0f); }
    float melToHz (float mel) { return 700.0f * (std::pow (10.0f, mel / 2595.0f) - 1.0f); }

    struct MelBank
    {
        std::vector<std::vector<std::pair<int, float>>> bands;   // (bin, weight)
        MelBank (double sr, int fftSize)
        {
            const int bins = fftSize / 2 + 1;
            const float lo = hzToMel (40.0f), hi = hzToMel ((float) std::min (11000.0, sr * 0.46));
            std::array<float, kMelBands + 2> edges {};
            for (int i = 0; i < kMelBands + 2; ++i)
                edges[(size_t) i] = melToHz (lo + (hi - lo) * (float) i / (kMelBands + 1));
            bands.resize (kMelBands);
            for (int b = 0; b < kMelBands; ++b)
                for (int k = 0; k < bins; ++k)
                {
                    const float f = (float) (k * sr / fftSize);
                    float w = 0.0f;
                    if (f > edges[(size_t) b] && f <= edges[(size_t) b + 1]) w = (f - edges[(size_t) b]) / (edges[(size_t) b + 1] - edges[(size_t) b]);
                    else if (f > edges[(size_t) b + 1] && f < edges[(size_t) b + 2]) w = (edges[(size_t) b + 2] - f) / (edges[(size_t) b + 2] - edges[(size_t) b + 1]);
                    if (w > 0.0f) bands[(size_t) b].push_back ({ k, w });
                }
        }
    };

    float median (std::vector<float> v)
    {
        if (v.empty()) return 0.0f;
        std::nth_element (v.begin(), v.begin() + (long) v.size() / 2, v.end());
        return v[v.size() / 2];
    }

    // RMS residual (dB) of a magnitude track after removing a quadratic trend in the log domain:
    // decays and swells are trends, beating / tremolo / chorus are the residual.
    float detrendedResidualDb (const std::vector<float>& v)
    {
        const size_t n = v.size();
        if (n < 8) return 0.0f;
        std::array<double, 5> S {};
        std::array<double, 3> T {};
        std::vector<double> y (n);
        for (size_t i = 0; i < n; ++i)
        {
            const double x = (double) i / (double) (n - 1);
            y[i] = 20.0 * std::log10 ((double) v[i] + 1.0e-6);
            double xp = 1.0;
            for (size_t k = 0; k < 5; ++k)
            {
                S[k] += xp;
                if (k < 3) T[k] += y[i] * xp;
                xp *= x;
            }
        }
        auto det3 = [] (double a, double b, double c, double d, double e, double f, double g, double h, double k)
        { return a * (e * k - f * h) - b * (d * k - f * g) + c * (d * h - e * g); };
        const double D = det3 (S[0], S[1], S[2], S[1], S[2], S[3], S[2], S[3], S[4]);
        if (std::abs (D) < 1.0e-12) return 0.0f;
        const double c0 = det3 (T[0], S[1], S[2], T[1], S[2], S[3], T[2], S[3], S[4]) / D;
        const double c1 = det3 (S[0], T[0], S[2], S[1], T[1], S[3], S[2], T[2], S[4]) / D;
        const double c2 = det3 (S[0], S[1], T[0], S[1], S[2], T[1], S[2], S[3], T[2]) / D;
        double r = 0.0;
        for (size_t i = 0; i < n; ++i)
        {
            const double x = (double) i / (double) (n - 1);
            const double e = y[i] - (c0 + c1 * x + c2 * x * x);
            r += e * e;
        }
        return (float) std::sqrt (r / (double) n);
    }
}

juce::AudioBuffer<float> resample (const juce::AudioBuffer<float>& in, double inRate, double newRate)
{
    if (std::abs (inRate - newRate) < 1.0)
        return in;
    const double ratio = inRate / newRate;
    const int outLen = (int) std::floor (in.getNumSamples() / ratio);
    juce::AudioBuffer<float> out (in.getNumChannels(), std::max (1, outLen));
    for (int ch = 0; ch < in.getNumChannels(); ++ch)
    {
        juce::LagrangeInterpolator interp;
        interp.process (ratio, in.getReadPointer (ch), out.getWritePointer (ch), outLen);
    }
    return out;
}

namespace
{
    // Magnitude of one frequency over a Hann-windowed segment (Goertzel).
    double toneMagnitude (const float* x, int n, double sr, double hz)
    {
        if (hz <= 0.0 || hz >= sr * 0.5) return 0.0;
        const double w = 2.0 * juce::MathConstants<double>::pi * hz / sr, coeff = 2.0 * std::cos (w);
        double s1 = 0.0, s2 = 0.0;
        for (int i = 0; i < n; ++i)
        {
            const double win = 0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * i / (n - 1));
            const double s0 = x[i] * win + coeff * s1 - s2;
            s2 = s1;
            s1 = s0;
        }
        return std::sqrt (std::max (0.0, s1 * s1 + s2 * s2 - coeff * s1 * s2));
    }
}

float refinePitch (const float* x, int n, double sr, float f0, bool rejectMissingFundamental)
{
    if (f0 <= 0.0f || n < 512)
        return f0;
    std::array<double, 9> m {};
    double strongest = 0.0;
    for (int h = 1; h <= 8; ++h)
    {
        m[(size_t) h] = toneMagnitude (x, n, sr, (double) f0 * h);
        strongest = std::max (strongest, m[(size_t) h]);
    }
    if (strongest <= 0.0)
        return f0;
    // A "pitch" whose first harmonics are missing is the common period of a chord (A C E -> ~37 Hz).
    if (rejectMissingFundamental && m[1] < 0.12 * strongest && m[2] < 0.12 * strongest && m[3] < 0.12 * strongest)
        return 0.0f;
    // Energy only at even multiples: a sub-oscillator an octave under the played note. The note is
    // the octave up (a square wave, with odd harmonics only, and a saw, with all, keep their f0).
    // Only below 70 Hz: a sub-oscillator lives under bass notes, while higher up an even-heavy spectrum
    // is just a filtered / octave-layered note.
    // (A saw at f0 keeps 3f0 at 2/3 of 2f0 even when detuned voices beat; a sub + note leaves the odd
    // multiples nearly empty.)
    if (f0 < 70.0f && m[2] > 0.3 * m[1] && m[3] < 0.2 * m[2] && m[5] < 0.2 * m[4] + 0.05 * m[2])
        return f0 * 2.0f;
    return f0;
}

std::pair<float, float> yin (const float* x, int n, double sr, float minHz, float maxHz)
{
    const int maxTau = std::min (n / 2, (int) (sr / minHz));
    const int minTau = std::max (2, (int) (sr / maxHz));
    if (maxTau <= minTau + 2) return { 0.0f, 0.0f };

    std::vector<float> d ((size_t) maxTau + 1, 0.0f);
    const int w = n - maxTau;
    for (int tau = 1; tau <= maxTau; ++tau)
    {
        double sum = 0.0;
        for (int i = 0; i < w; ++i)
        {
            const float diff = x[i] - x[i + tau];
            sum += (double) diff * diff;
        }
        d[(size_t) tau] = (float) sum;
    }
    // Cumulative mean normalised difference
    std::vector<float> cmnd (d.size(), 1.0f);
    double running = 0.0;
    for (int tau = 1; tau <= maxTau; ++tau)
    {
        running += d[(size_t) tau];
        cmnd[(size_t) tau] = running > 0.0 ? (float) (d[(size_t) tau] * (double) tau / running) : 1.0f;
    }
    int best = -1;
    for (int tau = minTau; tau <= maxTau; ++tau)
        if (cmnd[(size_t) tau] < 0.15f)
        {
            while (tau + 1 <= maxTau && cmnd[(size_t) tau + 1] < cmnd[(size_t) tau]) ++tau;
            best = tau;
            break;
        }
    if (best < 0)
    {
        best = (int) (std::min_element (cmnd.begin() + minTau, cmnd.end()) - cmnd.begin());
        if (cmnd[(size_t) best] > 0.45f) return { 0.0f, 1.0f - cmnd[(size_t) best] };
    }
    // Octave check: a detuned / chorused sound can dip slightly deeper at twice the period. Prefer
    // the shorter period when its dip is nearly as deep (a real sub-harmonic has no dip there).
    for (int div : { 2, 3 })
    {
        const int centre = best / div;
        if (centre - 2 < minTau) continue;
        int cand = centre;
        for (int t = centre - 2; t <= centre + 2; ++t)
            if (cmnd[(size_t) t] < cmnd[(size_t) cand]) cand = t;
        if (cmnd[(size_t) cand] < std::max (0.2f, cmnd[(size_t) best] + 0.12f))
        {
            best = cand;
            break;
        }
    }

    // Parabolic interpolation
    float tauF = (float) best;
    if (best > 1 && best < maxTau)
    {
        const float a = cmnd[(size_t) best - 1], b = cmnd[(size_t) best], c = cmnd[(size_t) best + 1];
        const float denom = a - 2.0f * b + c;
        if (std::abs (denom) > 1.0e-9f) tauF += 0.5f * (a - c) / denom;
    }
    return { (float) (sr / tauF), juce::jlimit (0.0f, 1.0f, 1.0f - cmnd[(size_t) best]) };
}

AudioFeatures analyse (const juce::AudioBuffer<float>& audio, double sampleRate, double maxSeconds, bool withNotes)
{
    AudioFeatures f;
    f.sampleRate = kAnalysisRate;
    if (audio.getNumSamples() < 64 || audio.getNumChannels() == 0)
        return f;

    // Stereo width before mixing down.
    if (audio.getNumChannels() > 1)
    {
        double mid = 0.0, side = 0.0;
        const float* l = audio.getReadPointer (0);
        const float* r = audio.getReadPointer (1);
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            const double m = 0.5 * (l[i] + r[i]), s = 0.5 * (l[i] - r[i]);
            mid += m * m;
            side += s * s;
        }
        f.width = mid > 1.0e-12 ? (float) std::min (1.0, std::sqrt (side / mid)) : 0.0f;
    }

    // Mono mix of the part that will be analysed (first sound + maxSeconds), then resample.
    int first = 0;
    {
        const float srcPeak = audio.getMagnitude (0, audio.getNumSamples());
        if (srcPeak < 1.0e-6f)
            return f;
        bool found = false;
        for (int i = 0; i < audio.getNumSamples() && ! found; ++i)
            for (int ch = 0; ch < audio.getNumChannels(); ++ch)
                if (std::abs (audio.getSample (ch, i)) >= srcPeak * 0.01f) { first = i; found = true; break; }
        first = std::max (0, first - (int) (0.01 * sampleRate));
    }
    const int span = std::min (audio.getNumSamples() - first, (int) ((maxSeconds + 0.1) * sampleRate));
    juce::AudioBuffer<float> mono (1, span);
    mono.clear();
    for (int ch = 0; ch < audio.getNumChannels(); ++ch)
        mono.addFrom (0, 0, audio, ch, first, span, 1.0f / (float) audio.getNumChannels());
    auto x = resample (mono, sampleRate, kAnalysisRate);
    const float* src = x.getReadPointer (0);
    const int total = x.getNumSamples();

    // Trim leading silence (-40 dB re peak), keep maxSeconds, drop trailing silence (-60 dB).
    float peak = 0.0f;
    for (int i = 0; i < total; ++i) peak = std::max (peak, std::abs (src[i]));
    if (peak < 1.0e-6f)
        return f;
    int start = 0;
    while (start < total && std::abs (src[start]) < peak * 0.01f) ++start;
    start = std::max (0, start - (int) (0.005 * kAnalysisRate));
    f.trimStart = (float) (start / kAnalysisRate);
    int end = std::min (total, start + (int) (maxSeconds * kAnalysisRate));
    int lastLoud = end - 1;
    while (lastLoud > start && std::abs (src[lastLoud]) < peak * 0.001f) --lastLoud;
    end = std::min (end, lastLoud + (int) (0.02 * kAnalysisRate));
    const int n = end - start;
    if (n < kFft)
        return f;
    std::vector<float> s ((size_t) n);
    for (int i = 0; i < n; ++i) s[(size_t) i] = src[start + i] / peak;
    f.duration = (float) (n / kAnalysisRate);

    // ---- frames -----------------------------------------------------------------
    static const MelBank bank (kAnalysisRate, kFft);
    std::vector<float> window ((size_t) kFft);
    for (int i = 0; i < kFft; ++i) window[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * 3.14159265f * (float) i / (kFft - 1));

    const int frames = std::max (1, (n - kFft) / kHop + 1);
    std::vector<std::vector<float>> mags ((size_t) frames, std::vector<float> ((size_t) kFft / 2 + 1));
    std::vector<std::complex<double>> buf ((size_t) kFft);
    std::vector<float> flux ((size_t) frames, 0.0f), frameEnergy ((size_t) frames, 0.0f);

    // Envelope: 20 ms RMS centred on each hop (covers two periods of a 100 Hz note, so the
    // waveform itself does not ripple the envelope).
    constexpr int kEnvHalf = 240;
    for (int fr = 0; fr < frames; ++fr)
    {
        const int off = fr * kHop;
        double rms = 0.0;
        for (int i = std::max (0, off - kEnvHalf); i < std::min (n, off + kEnvHalf); ++i)
            rms += (double) s[(size_t) i] * s[(size_t) i];
        f.envelope.push_back ((float) std::sqrt (rms / (2 * kEnvHalf)));

        for (int i = 0; i < kFft; ++i)
        {
            const float v = off + i < n ? s[(size_t) (off + i)] : 0.0f;
            buf[(size_t) i] = { v * window[(size_t) i], 0.0 };
        }
        fftInPlace (buf, false);
        auto& m = mags[(size_t) fr];
        double energy = 0.0;
        for (int k = 0; k <= kFft / 2; ++k)
        {
            m[(size_t) k] = (float) std::abs (buf[(size_t) k]);
            energy += (double) m[(size_t) k] * m[(size_t) k];
        }
        frameEnergy[(size_t) fr] = (float) energy;
        if (fr > 0)
        {
            double fl = 0.0;
            for (int k = 0; k <= kFft / 2; ++k)
                fl += std::max (0.0f, m[(size_t) k] - mags[(size_t) fr - 1][(size_t) k]);
            flux[(size_t) fr] = (float) fl;
        }
    }

    // Normalise envelope to its peak.
    const float envPeak = *std::max_element (f.envelope.begin(), f.envelope.end());
    for (auto& e : f.envelope) e = envPeak > 0.0f ? e / envPeak : 0.0f;

    // ---- per-frame spectral descriptors ------------------------------------------------
    const float maxEnergy = *std::max_element (frameEnergy.begin(), frameEnergy.end());
    std::vector<float> flatnessFrames, rolloffFrames;
    std::array<double, kMfcc> mfccSum {}, mfccSq {};
    int activeFrames = 0;
    const double binHz = kAnalysisRate / kFft;

    for (int fr = 0; fr < frames; ++fr)
    {
        const auto& m = mags[(size_t) fr];
        std::array<float, kMelBands> mel {};
        for (int b = 0; b < kMelBands; ++b)
        {
            double e = 0.0;
            for (auto [k, w] : bank.bands[(size_t) b]) e += (double) w * m[(size_t) k] * m[(size_t) k];
            mel[(size_t) b] = (float) std::log10 (e + 1.0e-8);
        }
        f.mel.push_back (mel);

        if (frameEnergy[(size_t) fr] < maxEnergy * 1.0e-4f)
        {
            f.centroid.push_back (f.centroid.empty() ? 1000.0f : f.centroid.back());
            continue;
        }
        ++activeFrames;
        double num = 0.0, den = 0.0, logSum = 0.0, linSum = 0.0, cum = 0.0;
        for (int k = 1; k <= kFft / 2; ++k)
        {
            const double p = (double) m[(size_t) k] * m[(size_t) k];
            num += p * k * binHz;
            den += p;
            logSum += std::log (p + 1.0e-12);
            linSum += p;
        }
        f.centroid.push_back ((float) (den > 0.0 ? num / den : 1000.0));
        flatnessFrames.push_back ((float) (std::exp (logSum / (kFft / 2)) / (linSum / (kFft / 2) + 1.0e-12)));
        for (int k = 1; k <= kFft / 2; ++k)
        {
            cum += (double) m[(size_t) k] * m[(size_t) k];
            if (cum >= 0.85 * den) { rolloffFrames.push_back ((float) (k * binHz)); break; }
        }
        // MFCC (DCT-II of log-mel)
        for (int c = 0; c < kMfcc; ++c)
        {
            double sum = 0.0;
            for (int b = 0; b < kMelBands; ++b)
                sum += mel[(size_t) b] * std::cos (3.14159265 * c * (b + 0.5) / kMelBands);
            mfccSum[(size_t) c] += sum;
            mfccSq[(size_t) c] += sum * sum;
        }
    }
    if (activeFrames > 0)
        for (int c = 0; c < kMfcc; ++c)
        {
            const double mean = mfccSum[(size_t) c] / activeFrames;
            f.mfccMean[(size_t) c] = (float) mean;
            f.mfccStd[(size_t) c] = (float) std::sqrt (std::max (0.0, mfccSq[(size_t) c] / activeFrames - mean * mean));
        }
    {
        double wsum = 0.0, csum = 0.0;
        for (size_t i = 0; i < f.centroid.size(); ++i) { wsum += frameEnergy[i]; csum += frameEnergy[i] * f.centroid[i]; }
        f.centroidMean = wsum > 0.0 ? (float) (csum / wsum) : 1000.0f;
    }
    f.flatness = median (flatnessFrames);
    f.rolloff = median (rolloffFrames);

    // ---- envelope descriptors ------------------------------------------------------------
    const float hop = f.hopSeconds();
    const int peakIdx = (int) (std::max_element (f.envelope.begin(), f.envelope.end()) - f.envelope.begin());
    {
        int i10 = 0, i90 = peakIdx;
        while (i10 < peakIdx && f.envelope[(size_t) i10] < 0.1f) ++i10;
        for (int i = i10; i <= peakIdx; ++i) if (f.envelope[(size_t) i] >= 0.9f) { i90 = i; break; }
        // Unison / chorus beating ripples the envelope, so its highest crest can come long after the
        // sound has reached full level (a supersaw read as a 0.44 s pad). The level is also "reached"
        // where a ~50 ms smoothed envelope gets to 90 % of its own maximum; the earlier point wins, so
        // sharp plucks keep their raw attack.
        {
            const int envN = (int) f.envelope.size();
            std::vector<float> smooth ((size_t) envN);
            for (int i = 0; i < envN; ++i)
            {
                double sum = 0.0;
                int cnt = 0;
                for (int k = std::max (0, i - 2); k <= std::min (envN - 1, i + 2); ++k) { sum += f.envelope[(size_t) k]; ++cnt; }
                smooth[(size_t) i] = (float) (sum / cnt);
            }
            const float smax = *std::max_element (smooth.begin(), smooth.end());
            for (int i = std::max (1, i10); i < i90 && i + 1 < envN; ++i)
                if (smooth[(size_t) i] >= 0.9f * smax
                    || (smooth[(size_t) i] >= 0.6f * smax && smooth[(size_t) i] >= smooth[(size_t) i - 1] && smooth[(size_t) i] > smooth[(size_t) i + 1]))
                {
                    i90 = i;                // reached full level, or the first crest of a beating sound
                    break;
                }
        }
        f.attack = std::max (0.0008f, (float) (i90 - i10) * hop);

        const int envN = (int) f.envelope.size();
        std::vector<float> mid;
        for (int i = (int) (envN * 0.45); i < (int) (envN * 0.8); ++i) mid.push_back (f.envelope[(size_t) i]);
        f.sustain = juce::jlimit (0.0f, 1.0f, median (mid));
        // Decay: time from the peak to the 1/e point between peak and sustain (engine: decay = 4.6 tau).
        const float target = f.sustain + (1.0f - f.sustain) * 0.3679f;
        int iD = peakIdx;
        while (iD < envN - 1 && f.envelope[(size_t) iD] > target) ++iD;
        f.decay = juce::jlimit (0.01f, 10.0f, 4.6f * (float) (iD - peakIdx) * hop);
        // Release: tail slope over the last 30 % (if the sound fades out inside the file).
        const int tailStart = (int) (envN * 0.7);
        const float a = f.envelope[(size_t) tailStart], b = f.envelope.back();
        if (a > 0.05f && b < a * 0.5f)
            f.release = juce::jlimit (0.02f, 8.0f, 4.6f * (float) (envN - tailStart) * hop / std::log (a / std::max (b, 1.0e-3f)));
        else
            f.release = 0.2f;
    }

    // ---- pitch -------------------------------------------------------------------------
    {
        const int steadyStart = std::min (n - 2048, (int) ((peakIdx * kHop) + 0.03 * kAnalysisRate));
        const int win = std::min (2048, n - std::max (0, steadyStart));
        if (win > 512)
        {
            auto [pitch, conf] = yin (s.data() + std::max (0, steadyStart), win, kAnalysisRate);
            // A bass with a sub-oscillator: the note is the octave above the sub's period (review m13).
            pitch = refinePitch (s.data() + std::max (0, steadyStart), win, kAnalysisRate, pitch, false);
            f.f0 = pitch;
            f.pitchConfidence = conf;
            if (pitch > 0.0f)
                f.midiNote = 69.0f + 12.0f * std::log2 (pitch / 440.0f);

            // Onset pitch for drops / glides (808s, lasers).
            const int onsetStart = std::max (0, peakIdx * kHop - 256);
            if (onsetStart + 1024 < n && pitch > 0.0f)
            {
                const auto [p0, c0] = yin (s.data() + onsetStart, 1024, kAnalysisRate, 30.0f, 4000.0f);
                if (p0 > 0.0f && c0 > 0.5f)
                    f.f0SlopeStart = juce::jlimit (-36.0f, 48.0f, 12.0f * std::log2 (p0 / pitch));
            }
        }
    }

    // ---- harmonics (steady spectrum) ---------------------------------------------------
    if (f.f0 > 0.0f)
    {
        const int fr0 = std::min (frames - 1, peakIdx + (int) (0.03 / hop));
        std::vector<float> avg ((size_t) kFft / 2 + 1, 0.0f);
        int count = 0;
        for (int fr = fr0; fr < std::min (frames, fr0 + 4); ++fr, ++count)
            for (size_t k = 0; k < avg.size(); ++k) avg[k] += mags[(size_t) fr][k];
        double harmonicEnergy = 0.0, totalEnergy = 0.0;
        float maxH = 0.0f;
        for (int h = 1; h <= kHarmonics; ++h)
        {
            const double bin = (double) h * f.f0 / binHz;
            if (bin >= kFft / 2 - 2) break;
            float best = 0.0f;
            for (int k = (int) bin - 2; k <= (int) bin + 2; ++k)
                if (k >= 1) best = std::max (best, avg[(size_t) k]);
            f.harmonics[(size_t) h - 1] = best;
            maxH = std::max (maxH, best);
            harmonicEnergy += (double) best * best;
        }
        const int limitBin = std::min (kFft / 2, (int) ((kHarmonics + 0.5) * f.f0 / binHz));
        for (int k = 1; k <= limitBin; ++k) totalEnergy += (double) avg[(size_t) k] * avg[(size_t) k];
        if (maxH > 0.0f)
            for (auto& h : f.harmonics) h /= maxH;
        double odd = 0.0, even = 0.0;
        for (int h = 0; h < kHarmonics; ++h) (h % 2 == 0 ? odd : even) += (double) f.harmonics[(size_t) h] * f.harmonics[(size_t) h];
        f.oddEvenRatio = (float) (odd / std::max (1.0e-6, even));
        // Peak picking inflates "harmonic" energy (each peak spans ~3 bins); scale for comparison.
        f.inharmonicity = totalEnergy > 0.0 ? (float) juce::jlimit (0.0, 1.0, 1.0 - harmonicEnergy * 2.5 / totalEnergy) : 0.0f;
    }

    // ---- beating (unison detune / chorus) ------------------------------------------------
    // Per-harmonic magnitude tracks fluctuate when several detuned copies beat against each
    // other. Harmonics must be resolved (>= 3.5 bins apart), so low notes get a longer FFT.
    {
        const int envN = (int) f.envelope.size();
        const int fr0 = std::min (frames - 1, peakIdx + 3);
        int fr1 = std::max (fr0 + 8, (int) (frames * 0.8));
        while (fr1 > fr0 + 8 && f.envelope[(size_t) std::min (envN - 1, fr1 - 1)] < 0.05f) --fr1;
        fr1 = std::min (fr1, frames);
        const int segStart = fr0 * kHop, segEnd = std::min (n, fr1 * kHop + kFft);

        int fftSize = kFft;
        if (f.f0 > 0.0f)
            while (fftSize < 8192 && f.f0 / (kAnalysisRate / fftSize) < 3.5) fftSize *= 2;
        const double bHz = kAnalysisRate / fftSize;
        const int stftHop = fftSize / 8;
        const int tracks = (segEnd - segStart - fftSize) / stftHop + 1;

        if (f.f0 > 0.0f && f.f0 / bHz >= 3.5 && tracks >= 8)
        {
            // STFT of the steady segment at the chosen resolution.
            std::vector<float> win ((size_t) fftSize);
            for (int i = 0; i < fftSize; ++i) win[(size_t) i] = 0.5f - 0.5f * std::cos (2.0f * 3.14159265f * (float) i / (float) (fftSize - 1));
            std::vector<std::complex<double>> fb ((size_t) fftSize);
            std::vector<std::vector<float>> spec ((size_t) tracks);
            for (int t = 0; t < tracks; ++t)
            {
                const int off = segStart + t * stftHop;
                for (int i = 0; i < fftSize; ++i) fb[(size_t) i] = { s[(size_t) (off + i)] * win[(size_t) i], 0.0 };
                fftInPlace (fb, false);
                spec[(size_t) t].resize ((size_t) fftSize / 2 + 1);
                for (int k = 0; k <= fftSize / 2; ++k) spec[(size_t) t][(size_t) k] = (float) std::abs (fb[(size_t) k]);
            }
            double weighted = 0.0, weights = 0.0;
            for (int h = 1; h <= 10; ++h)
            {
                const int bin = (int) std::lround ((double) h * f.f0 / bHz);
                if (bin + 1 >= fftSize / 2 || f.harmonics[(size_t) h - 1] < 0.05f) continue;
                std::vector<float> track;
                for (const auto& m : spec)
                    track.push_back (std::max ({ m[(size_t) bin - 1], m[(size_t) bin], m[(size_t) bin + 1] }));
                weighted += detrendedResidualDb (track) * f.harmonics[(size_t) h - 1];
                weights += f.harmonics[(size_t) h - 1];
            }
            if (weights > 0.0)
                f.beating = (float) juce::jlimit (0.0, 1.0, (weighted / weights - 0.3) / 2.5);
        }
        else if (fr1 - fr0 >= 8)
        {
            const std::vector<float> steady (f.envelope.begin() + fr0, f.envelope.begin() + std::min (envN, fr1));
            f.beating = juce::jlimit (0.0f, 1.0f, (detrendedResidualDb (steady) - 0.2f) / 2.0f);
        }
    }

    // ---- chroma, onsets, polyphony ---------------------------------------------------------
    {
        const int frMid = std::min (frames - 1, peakIdx + 3);
        for (int k = 3; k <= kFft / 2; ++k)
        {
            const double hz = k * binHz;
            if (hz < 50.0 || hz > 4000.0) continue;
            const int pc = ((int) std::lround (69.0 + 12.0 * std::log2 (hz / 440.0)) % 12 + 12) % 12;
            f.chroma[(size_t) pc] += mags[(size_t) frMid][(size_t) k];
        }
        const float cmax = *std::max_element (f.chroma.begin(), f.chroma.end());
        if (cmax > 0.0f)
            for (auto& c : f.chroma) c /= cmax;

        const float fluxMean = std::accumulate (flux.begin(), flux.end(), 0.0f) / (float) flux.size();
        for (int fr = 2; fr < frames - 1; ++fr)
            if (flux[(size_t) fr] > fluxMean * 2.5f && flux[(size_t) fr] >= flux[(size_t) fr - 1] && flux[(size_t) fr] > flux[(size_t) fr + 1])
                if (f.onsets.empty() || (float) fr * hop - f.onsets.back() > 0.08f)
                    f.onsets.push_back ((float) fr * hop);
        if (f.onsets.empty() || f.onsets.front() > 0.05f)
            f.onsets.insert (f.onsets.begin(), 0.0f);

        // Polyphony: a phrase changes pitch between onsets; a chord has no clear periodicity, or a
        // "fundamental" far below its lowest partials (A-C#-E -> common f0 two octaves down).
        int pitchChanges = 0;
        float lastPitch = 0.0f;
        for (size_t o = 0; o < f.onsets.size() && o < 8; ++o)
        {
            const int at = (int) ((f.onsets[o] + 0.02f) * kAnalysisRate);
            if (at + 1024 >= n) break;
            const auto [p, c] = yin (s.data() + at, 1024, kAnalysisRate);
            if (p <= 0.0f || c < 0.6f) continue;
            if (lastPitch > 0.0f && std::abs (12.0f * std::log2 (p / lastPitch)) > 0.7f) ++pitchChanges;
            lastPitch = p;
        }
        const bool missingFundamental = f.f0 > 0.0f && f.harmonics[0] < 0.12f && f.harmonics[1] < 0.12f && f.harmonics[2] < 0.12f;
        f.polyphonic = f.flatness < 0.3f && (f.pitchConfidence < 0.6f || missingFundamental || pitchChanges > 0);

        // ---- notes per onset segment (spec 11.3), for the matcher's target only: YIN for single notes
        // (down to 20 Hz, so a sub-oscillator's full period is seen and refinePitch moves it up to the
        // played note), otherwise chord notes by harmonic salience.
        for (size_t o = 0; withNotes && o < f.onsets.size() && o < 16; ++o)
        {
            AudioFeatures::Segment seg;
            seg.start = f.onsets[o];
            seg.end = o + 1 < f.onsets.size() ? f.onsets[o + 1] : f.duration;
            const int a = (int) ((seg.start + 0.02f) * kAnalysisRate);
            const int b = std::min (n, (int) (seg.end * kAnalysisRate));
            if (b - a < 1024)
                continue;
            const int len = std::min (2048, b - a);
            auto [p, c] = yin (s.data() + a, len, kAnalysisRate, 20.0f, 2000.0f);
            if (p > 0.0f && c >= 0.6f)
                p = refinePitch (s.data() + a, len, kAnalysisRate, p, true);   // chords -> 0, subs -> the note
            if (p > 0.0f && c >= 0.6f)
            {
                seg.notes[0] = juce::jlimit (12, 108, (int) std::lround (69.0 + 12.0 * std::log2 (p / 440.0)));
                seg.count = 1;
            }
            else
            {
                // Energy at every semitone E1..E7 over the segment (note-exact, unlike the FFT bins).
                const int glen = std::min (4096, b - a);
                constexpr int lo = 28, hi = 100;
                std::array<double, hi - lo + 1> mag {};
                for (int m = lo; m <= hi; ++m)
                    mag[(size_t) (m - lo)] = toneMagnitude (s.data() + a, glen, kAnalysisRate, 440.0 * std::pow (2.0, (m - 69) / 12.0));
                // Salience = a note plus its first harmonics; take the strongest, suppress its
                // harmonics, repeat (up to 4 notes, each at least 30 % of the first).
                static constexpr int harm[] { 0, 12, 19, 24, 28 };
                static constexpr double weight[] { 1.0, 0.5, 0.33, 0.25, 0.2 };
                const double loudest = *std::max_element (mag.begin(), mag.end());
                const double resolutionHz = 2.0 * kAnalysisRate / glen;           // Hann main lobe half-width
                auto hz = [] (int m) { return 440.0 * std::pow (2.0, (m - 69) / 12.0); };
                double firstSal = 0.0;
                for (int pick = 0; pick < 4; ++pick)
                {
                    int best = -1;
                    double bestSal = 0.0;
                    for (int m = lo; m <= hi - 12; ++m)
                    {
                        if (mag[(size_t) (m - lo)] < 0.2 * loudest)
                            continue;                      // a note needs energy of its own, not just harmonics
                        double sal = 0.0;
                        for (int h = 0; h < 5; ++h)
                            if (m + harm[h] <= hi) sal += weight[h] * mag[(size_t) (m + harm[h] - lo)];
                        if (sal > bestSal) { bestSal = sal; best = m; }
                    }
                    if (best < 0 || (pick > 0 && bestSal < 0.3 * firstSal))
                        break;
                    if (pick == 0) firstSal = bestSal;
                    bool dup = false;
                    for (int i = 0; i < seg.count; ++i) dup = dup || (seg.notes[(size_t) i] % 12 == best % 12);
                    if (! dup)
                        seg.notes[(size_t) seg.count++] = best;
                    // Suppress its harmonics, and neighbours closer than the resolution (low notes leak
                    // into the semitones around them).
                    for (int h = 0; h < 5; ++h)
                        for (int m = lo; m <= hi; ++m)
                            if (std::abs (hz (m) - hz (best + harm[h])) < std::max (resolutionHz, 0.5 * (hz (best + harm[h] + 1) - hz (best + harm[h]))))
                                mag[(size_t) (m - lo)] *= 0.15;
                }
                std::sort (seg.notes.begin(), seg.notes.begin() + seg.count);
            }
            if (seg.count > 0)
                f.segments.push_back (seg);
        }
    }

    return f;
}

float pitchedDistance (const AudioFeatures& t, const AudioFeatures& c)
{
    const size_t frames = std::min (t.mel.size(), c.mel.size());
    double mel = 0.0;
    for (size_t i = 0; i < frames; ++i)
        for (int b = 0; b < kMelBands; ++b)
            mel += std::abs (t.mel[i][(size_t) b] - c.mel[i][(size_t) b]);
    mel = frames > 0 ? mel / (double) (frames * kMelBands) : 1.0;
    // Frames missing on either side count as full mismatch.
    mel += 0.5 * std::abs ((double) t.mel.size() - (double) c.mel.size()) / (double) std::max<size_t> (1, t.mel.size());

    const size_t en = std::min (t.envelope.size(), c.envelope.size());
    double env = 0.0;
    for (size_t i = 0; i < en; ++i) env += std::abs (t.envelope[i] - c.envelope[i]);
    env = en > 0 ? env / (double) en : 1.0;

    double cen = 0.0;
    const size_t cn = std::min (t.centroid.size(), c.centroid.size());
    for (size_t i = 0; i < cn; ++i) cen += std::abs (std::log2 (std::max (20.0f, c.centroid[i]) / std::max (20.0f, t.centroid[i])));
    cen = cn > 0 ? cen / (double) cn : 1.0;

    double harm = 0.0;
    for (int h = 0; h < kHarmonics; ++h)
        harm += std::pow (std::sqrt (t.harmonics[(size_t) h]) - std::sqrt (c.harmonics[(size_t) h]), 2.0);

    const double pitchErr = (t.f0 > 0.0f && c.f0 > 0.0f) ? std::abs (12.0 * std::log2 (c.f0 / t.f0)) : 0.0;

    return (float) (1.0 * mel + 2.0 * env + 0.8 * cen + 0.25 * harm + 1.0 * std::abs (t.flatness - c.flatness)
                    + 0.3 * std::abs (t.width - c.width) + 0.1 * std::min (12.0, pitchErr));
}

float timbreDistance (const AudioFeatures& t, const AudioFeatures& c)
{
    double mfcc = 0.0;
    for (int i = 1; i < kMfcc; ++i)     // skip c0 (loudness)
    {
        mfcc += std::pow ((t.mfccMean[(size_t) i] - c.mfccMean[(size_t) i]) / (1.0 + std::abs (t.mfccMean[(size_t) i])), 2.0);
        mfcc += 0.5 * std::pow ((t.mfccStd[(size_t) i] - c.mfccStd[(size_t) i]) / (1.0 + std::abs (t.mfccStd[(size_t) i])), 2.0);
    }
    const double cen = std::abs (std::log2 (std::max (20.0f, c.centroidMean) / std::max (20.0f, t.centroidMean)));
    const double roll = std::abs (std::log2 (std::max (20.0f, c.rolloff) / std::max (20.0f, t.rolloff)));

    // Envelope shape compared after resampling both to 64 points.
    auto shape = [] (const std::vector<float>& e)
    {
        std::array<float, 64> out {};
        if (e.empty()) return out;
        for (int i = 0; i < 64; ++i) out[(size_t) i] = e[(size_t) std::min ((int) e.size() - 1, (int) ((double) i / 64.0 * (double) e.size()))];
        return out;
    };
    const auto a = shape (t.envelope), b = shape (c.envelope);
    double env = 0.0;
    for (int i = 0; i < 64; ++i) env += std::abs (a[(size_t) i] - b[(size_t) i]);
    env /= 64.0;

    return (float) (0.6 * mfcc + 1.0 * cen + 0.5 * roll + 1.0 * std::abs (t.flatness - c.flatness) + 1.5 * env
                    + 0.3 * std::abs (t.width - c.width) + 0.4 * std::abs (t.beating - c.beating));
}

} // namespace vf::features
