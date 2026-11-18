#pragma once

// A1 gap harness metrics (PRO §A1): black-box measures of a 28 s render of the reference clip
// (~/Music/VibeForge/References/reference_clip.mid: C2 / C3 / C4 hit twice, a C-minor triad twice, an 8th-note phrase,
// a 4 s tail), the same for a reference-library render and for ours. Every buffer is loudness-matched first (ITU-R BS.1770
// integrated loudness, gated), so a louder sound never wins. Dev tool code: allocates freely.
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <numeric>
#include <vector>

namespace pro
{

constexpr double kPi = juce::MathConstants<double>::pi;
constexpr float kTargetLufs = -18.0f;

struct Note { double start = 0.0, length = 0.5; int note = 60; float velocity = 1.0f; };

// The clip's sections (seconds), read from its notes.
struct Clip
{
    std::vector<Note> notes;
    double seconds = 28.0;
    std::map<int, std::vector<double>> hits;   // single 1-beat hits by note (C2 36, C3 48, C4 60): their starts
    std::vector<double> chords;                // starts of the triads
    double activeEnd = 24.0;                   // the last note off; the tail follows
};

inline Clip clipFrom (const std::vector<Note>& notes, double seconds)
{
    Clip c;
    c.notes = notes;
    c.seconds = seconds;
    std::map<double, int> perStart;
    for (const auto& n : notes) ++perStart[n.start];
    double lastOff = 0.0;
    for (const auto& n : notes)
    {
        lastOff = std::max (lastOff, n.start + n.length);
        if (perStart[n.start] >= 3)
        {
            if (std::find (c.chords.begin(), c.chords.end(), n.start) == c.chords.end()) c.chords.push_back (n.start);
        }
        else if (n.length >= 0.45 && perStart[n.start] == 1)
            c.hits[n.note].push_back (n.start);
    }
    c.activeEnd = lastOff;
    return c;
}

//==============================================================================
// Loudness: BS.1770 K-weighting (filter design as published for any sample rate) and gated integrated loudness.
struct Biquad
{
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    double process (double x) { const double y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; return y; }
};

inline std::array<Biquad, 2> kWeighting (double sr)
{
    Biquad shelf, hp;
    {
        const double g = 3.999843853973347, f0 = 1681.974450955533, q = 0.7071752369554196;
        const double k = std::tan (kPi * f0 / sr), vh = std::pow (10.0, g / 20.0), vb = std::pow (vh, 0.4996667741545416);
        const double a0 = 1.0 + k / q + k * k;
        shelf.b0 = (vh + vb * k / q + k * k) / a0;
        shelf.b1 = 2.0 * (k * k - vh) / a0;
        shelf.b2 = (vh - vb * k / q + k * k) / a0;
        shelf.a1 = 2.0 * (k * k - 1.0) / a0;
        shelf.a2 = (1.0 - k / q + k * k) / a0;
    }
    {
        const double f0 = 38.13547087602444, q = 0.5003270373238773;
        const double k = std::tan (kPi * f0 / sr), a0 = 1.0 + k / q + k * k;
        hp.b0 = 1.0; hp.b1 = -2.0; hp.b2 = 1.0;
        hp.a1 = 2.0 * (k * k - 1.0) / a0;
        hp.a2 = (1.0 - k / q + k * k) / a0;
    }
    return { shelf, hp };
}

inline float integratedLufs (const juce::AudioBuffer<float>& b, double sr)
{
    const int n = b.getNumSamples(), channels = std::min (2, b.getNumChannels());
    std::vector<double> power ((size_t) n, 0.0);
    for (int ch = 0; ch < channels; ++ch)
    {
        auto f = kWeighting (sr);
        const float* x = b.getReadPointer (ch);
        for (int i = 0; i < n; ++i)
        {
            const double y = f[1].process (f[0].process (x[i]));
            power[(size_t) i] += y * y * (channels == 1 ? 2.0 : 1.0);
        }
    }
    const int block = (int) (0.4 * sr), step = (int) (0.1 * sr);
    std::vector<double> z;
    for (int s = 0; s + block <= n; s += step)
        z.push_back (std::accumulate (power.begin() + s, power.begin() + s + block, 0.0) / block);
    auto loud = [] (double v) { return -0.691 + 10.0 * std::log10 (std::max (v, 1.0e-20)); };
    double sum = 0.0;
    int count = 0;
    for (double v : z) if (loud (v) > -70.0) { sum += v; ++count; }
    if (count == 0) return -100.0f;
    const double relative = loud (sum / count) - 10.0;
    sum = 0.0;
    count = 0;
    for (double v : z) if (loud (v) > -70.0 && loud (v) > relative) { sum += v; ++count; }
    return count == 0 ? -100.0f : (float) loud (sum / count);
}

// Scales the buffer to kTargetLufs; returns the gain applied (dB).
inline float matchLoudness (juce::AudioBuffer<float>& b, double sr)
{
    const float l = integratedLufs (b, sr);
    if (l < -90.0f) return 0.0f;
    const float g = kTargetLufs - l;
    b.applyGain (juce::Decibels::decibelsToGain (g));
    return g;
}

//==============================================================================
// Spectra.
inline juce::dsp::FFT& fft (int order)
{
    static std::map<int, std::unique_ptr<juce::dsp::FFT>> cache;
    auto& f = cache[order];
    if (f == nullptr) f = std::make_unique<juce::dsp::FFT> (order);
    return *f;
}

inline const std::vector<float>& hann (int n)
{
    static std::map<int, std::vector<float>> cache;
    auto& w = cache[n];
    if (w.empty())
    {
        w.resize ((size_t) n);
        for (int i = 0; i < n; ++i) w[(size_t) i] = (float) (0.5 - 0.5 * std::cos (2.0 * kPi * i / n));
    }
    return w;
}

// Power spectrum (bins 0..size/2) of x[start .. start + len), Hann-windowed over len, zero-padded to 2^order.
inline std::vector<double> powerSpectrum (const float* x, int total, int start, int len, int order)
{
    const int size = 1 << order;
    len = std::min (len, size);
    std::vector<float> buf ((size_t) size * 2, 0.0f);
    const auto& w = hann (len);
    for (int i = 0; i < len; ++i)
    {
        const int k = start + i;
        buf[(size_t) i] = k >= 0 && k < total ? x[k] * w[(size_t) i] : 0.0f;
    }
    fft (order).performFrequencyOnlyForwardTransform (buf.data(), true);
    std::vector<double> p ((size_t) size / 2 + 1);
    for (size_t i = 0; i < p.size(); ++i) p[i] = (double) buf[i] * buf[i];
    return p;
}

inline double bandSum (const std::vector<double>& p, double sr, int order, double lo, double hi)
{
    const double binHz = sr / (double) (1 << order);
    double s = 0.0;
    for (size_t i = (size_t) std::max (1.0, std::ceil (lo / binHz)); i < p.size() && (double) i * binHz < hi; ++i) s += p[i];
    return s;
}

inline double db (double ratio) { return 10.0 * std::log10 (std::max (ratio, 1.0e-12)); }

// Mid / side spectra summed over the frames of [from, to) seconds that carry sound (within 50 dB of the loudest).
struct MidSide { std::vector<double> mid, side, all; };
inline MidSide midSide (const juce::AudioBuffer<float>& b, double sr, double from, double to, int order = 12)
{
    const int size = 1 << order, hop = size / 2, n = b.getNumSamples();
    const float* l = b.getReadPointer (0);
    const float* r = b.getReadPointer (std::min (1, b.getNumChannels() - 1));
    std::vector<float> m ((size_t) n), s ((size_t) n);
    for (int i = 0; i < n; ++i) { m[(size_t) i] = 0.5f * (l[i] + r[i]); s[(size_t) i] = 0.5f * (l[i] - r[i]); }
    struct Frame { std::vector<double> pm, ps; double e; };
    std::vector<Frame> frames;
    double loudest = 0.0;
    for (int start = (int) (from * sr); start + size <= std::min (n, (int) (to * sr)); start += hop)
    {
        Frame f { powerSpectrum (m.data(), n, start, size, order), powerSpectrum (s.data(), n, start, size, order), 0.0 };
        for (size_t i = 0; i < f.pm.size(); ++i) f.e += f.pm[i] + f.ps[i];
        loudest = std::max (loudest, f.e);
        frames.push_back (std::move (f));
    }
    MidSide out { std::vector<double> ((size_t) size / 2 + 1, 0.0), std::vector<double> ((size_t) size / 2 + 1, 0.0), {} };
    for (const auto& f : frames)
        if (f.e > loudest * 1.0e-5)
            for (size_t i = 0; i < out.mid.size(); ++i) { out.mid[i] += f.pm[i]; out.side[i] += f.ps[i]; }
    out.all.resize (out.mid.size());
    for (size_t i = 0; i < out.mid.size(); ++i) out.all[i] = out.mid[i] + out.side[i];
    return out;
}

inline std::vector<float> mono (const juce::AudioBuffer<float>& b)
{
    std::vector<float> m ((size_t) b.getNumSamples());
    const float* l = b.getReadPointer (0);
    const float* r = b.getReadPointer (std::min (1, b.getNumChannels() - 1));
    for (size_t i = 0; i < m.size(); ++i) m[i] = 0.5f * (l[i] + r[i]);
    return m;
}

// 1/3-octave band levels (dB) from 100 Hz to 10 kHz.
inline std::vector<double> thirdOctaves (const std::vector<double>& p, double sr, int order)
{
    std::vector<double> out;
    for (double fc = 100.0; fc <= 10000.0; fc *= std::pow (2.0, 1.0 / 3.0))
        out.push_back (db (bandSum (p, sr, order, fc * std::pow (2.0, -1.0 / 6.0), fc * std::pow (2.0, 1.0 / 6.0)) + 1.0e-20));
    return out;
}

// f0 per 10 ms frame (autocorrelation by FFT, the first peak within 90 % of the best), 0 where none.
inline std::vector<double> pitchTrack (const std::vector<float>& x, double sr, double from, double to)
{
    constexpr int order = 12, size = 1 << order, frame = 2048;
    std::vector<double> f0s;
    const int minLag = (int) (sr / 2000.0), maxLag = std::min (frame - 1, (int) (sr / 40.0));
    for (int start = (int) (from * sr); start + frame <= std::min ((int) x.size(), (int) (to * sr)); start += (int) (0.01 * sr))
    {
        std::vector<float> buf ((size_t) size * 2, 0.0f);
        for (int i = 0; i < frame; ++i) buf[(size_t) i] = x[(size_t) (start + i)];
        fft (order).performRealOnlyForwardTransform (buf.data(), true);
        for (int i = 0; i <= size / 2; ++i)
        {
            const float re = buf[(size_t) (2 * i)], im = buf[(size_t) (2 * i + 1)];
            buf[(size_t) (2 * i)] = re * re + im * im;
            buf[(size_t) (2 * i + 1)] = 0.0f;
        }
        fft (order).performRealOnlyInverseTransform (buf.data());
        const double r0 = buf[0];
        if (r0 <= 1.0e-9) { f0s.push_back (0.0); continue; }
        // Unbiased, normalised autocorrelation.
        auto r = [&] (int lag) { return (double) buf[(size_t) lag] / r0 * frame / (double) (frame - lag); };
        double best = 0.0;
        for (int lag = minLag; lag <= maxLag; ++lag) best = std::max (best, r (lag));
        double f0 = 0.0;
        if (best > 0.5)
            for (int lag = minLag + 1; lag < maxLag; ++lag)
                if (r (lag) >= 0.9 * best && r (lag) >= r (lag - 1) && r (lag) >= r (lag + 1))
                {
                    const double a = r (lag - 1), b = r (lag), c = r (lag + 1), den = a - 2.0 * b + c;
                    const double shift = std::abs (den) > 1.0e-12 ? 0.5 * (a - c) / den : 0.0;
                    f0 = sr / ((double) lag + shift);
                    break;
                }
        f0s.push_back (f0);
    }
    return f0s;
}

inline double median (std::vector<double> v)
{
    v.erase (std::remove_if (v.begin(), v.end(), [] (double d) { return ! std::isfinite (d); }), v.end());
    if (v.empty()) return std::numeric_limits<double>::quiet_NaN();
    std::sort (v.begin(), v.end());
    return v.size() % 2 == 1 ? v[v.size() / 2] : 0.5 * (v[v.size() / 2 - 1] + v[v.size() / 2]);
}

inline double stddev (const std::vector<double>& v)
{
    if (v.size() < 2) return 0.0;
    const double mean = std::accumulate (v.begin(), v.end(), 0.0) / (double) v.size();
    double s = 0.0;
    for (double x : v) s += (x - mean) * (x - mean);
    return std::sqrt (s / (double) (v.size() - 1));
}

//==============================================================================
// The metrics. Order and names are the rows of docs/PRO_GAP.md and the pro_* rows.
enum Metric
{
    WidthLow, WidthMid, WidthHigh, Correlation, Flatness, Partials, Body,     // thin / small
    Tail, Crest, Tilt, Early,                                                 // raw / unfinished
    Variation, PitchMove, BrightMove, OddEven,                                // digital / sterile
    NumMetrics
};

struct MetricInfo { const char* key; const char* unit; const char* group; const char* what; };
inline const std::array<MetricInfo, NumMetrics>& metricInfo()
{
    static const std::array<MetricInfo, NumMetrics> info { {
        { "width_low", "dB", "thin", "side / mid energy 120-480 Hz (higher = wider)" },
        { "width_mid", "dB", "thin", "side / mid energy 480 Hz-3.8 kHz" },
        { "width_high", "dB", "thin", "side / mid energy 3.8-16 kHz" },
        { "correlation", "", "thin", "left-right correlation (1 = mono, 0 = unrelated)" },
        { "flatness", "dB", "thin", "spectral flatness of a held note (higher = denser, noisier)" },
        { "partials", "", "thin", "resolved partials in a held note, 30 Hz-12 kHz" },
        { "body", "dB", "thin", "share of energy in 150-500 Hz (low-mid body)" },
        { "tail", "dB", "raw", "level in the first second after the last note, against the playing part (room / delay)" },
        { "crest", "dB", "raw", "peak over RMS while playing (lower = more compressed)" },
        { "tilt", "dB/oct", "raw", "spectral slope 100 Hz-10 kHz against pink noise (0 = pink, negative = darker)" },
        { "early", "dB", "raw", "side / mid energy 10-80 ms after each hit (early reflections, width at the onset)" },
        { "variation", "dB", "sterile", "spectral difference between two hits of the same note (0 = identical)" },
        { "pitch_move", "cents", "sterile", "pitch movement during a held note (standard deviation)" },
        { "bright_move", "cents", "sterile", "brightness (centroid) movement during a held note or chord" },
        { "odd_even", "dB", "sterile", "odd over even harmonics of a held note (waveform symmetry / saturation)" },
    } };
    return info;
}

// The notes a role is judged on: bass C2, leads / plucks C4, pads / keys / stabs C3 (single hits) and the chord.
inline int rolePitch (const juce::String& role)
{
    if (role == "bass") return 36;
    if (role == "lead" || role == "pluck") return 60;
    return 48;
}

using Values = std::array<double, NumMetrics>;

inline Values measure (const juce::AudioBuffer<float>& audio, double sr, const Clip& clip, const juce::String& role)
{
    Values v;
    v.fill (std::numeric_limits<double>::quiet_NaN());
    const int n = audio.getNumSamples();
    const float* l = audio.getReadPointer (0);
    const float* r = audio.getReadPointer (std::min (1, audio.getNumChannels() - 1));
    const auto m = mono (audio);

    // Whole playing part: width per band, body, tilt.
    {
        constexpr int order = 12;
        const auto ms = midSide (audio, sr, 0.0, clip.activeEnd, order);
        const double bands[3][2] { { 120, 480 }, { 480, 3840 }, { 3840, 16000 } };
        for (int k = 0; k < 3; ++k)
            v[(size_t) (WidthLow + k)] = std::max (-60.0, db (bandSum (ms.side, sr, order, bands[k][0], bands[k][1])
                                                              / std::max (1.0e-20, bandSum (ms.mid, sr, order, bands[k][0], bands[k][1]))));
        v[Body] = db (bandSum (ms.all, sr, order, 150, 500) / std::max (1.0e-20, bandSum (ms.all, sr, order, 20, 20000)));
        // Tilt: least-squares slope of 1/3-octave band power (dB) against octaves; pink noise has equal power per band.
        const auto bandsDb = thirdOctaves (ms.all, sr, order);
        double sx = 0, sy = 0, sxx = 0, sxy = 0;
        for (size_t i = 0; i < bandsDb.size(); ++i)
        {
            const double x = (double) i / 3.0, y = bandsDb[i];
            sx += x; sy += y; sxx += x * x; sxy += x * y;
        }
        const double k = (double) bandsDb.size();
        v[Tilt] = (k * sxy - sx * sy) / std::max (1.0e-12, k * sxx - sx * sx);
    }

    // Correlation and crest over the playing part.
    {
        const int end = std::min (n, (int) (clip.activeEnd * sr));
        double sl = 0, sr2 = 0, sll = 0, srr = 0, slr = 0, peak = 0, ms2 = 0;
        for (int i = 0; i < end; ++i)
        {
            sl += l[i]; sr2 += r[i]; sll += (double) l[i] * l[i]; srr += (double) r[i] * r[i]; slr += (double) l[i] * r[i];
            peak = std::max (peak, (double) std::max (std::abs (l[i]), std::abs (r[i])));
        }
        const double cnt = std::max (1, end);
        const double cov = slr / cnt - (sl / cnt) * (sr2 / cnt);
        const double vl = sll / cnt - (sl / cnt) * (sl / cnt), vr = srr / cnt - (sr2 / cnt) * (sr2 / cnt);
        v[Correlation] = vl > 1.0e-12 && vr > 1.0e-12 ? cov / std::sqrt (vl * vr) : 1.0;
        ms2 = 0.5 * (sll + srr) / cnt;
        v[Crest] = ms2 > 1.0e-12 ? 20.0 * std::log10 (peak / std::sqrt (ms2)) : 0.0;

        // Tail: the first second after the last note off against the playing part.
        double tail = 0.0;
        const int t0 = end, t1 = std::min (n, end + (int) sr);
        for (int i = t0; i < t1; ++i) tail += 0.5 * ((double) l[i] * l[i] + (double) r[i] * r[i]);
        v[Tail] = std::max (-90.0, db ((tail / std::max (1, t1 - t0)) / std::max (1.0e-20, ms2)));
    }

    // Early: side / mid energy 10-80 ms after each single hit.
    {
        double side = 0, mid = 0;
        for (const auto& [note, starts] : clip.hits)
            for (double s : starts)
                for (int i = (int) ((s + 0.010) * sr); i < std::min (n, (int) ((s + 0.080) * sr)); ++i)
                {
                    const double a = 0.5 * (l[i] + r[i]), b = 0.5 * (l[i] - r[i]);
                    mid += a * a; side += b * b;
                }
        v[Early] = std::max (-60.0, db (side / std::max (1.0e-20, mid)));
    }

    // The role's note: two hits.
    const int pitch = rolePitch (role);
    const auto it = clip.hits.find (pitch);
    if (it == clip.hits.end() || it->second.empty())
        return v;
    const auto& starts = it->second;
    constexpr int bigOrder = 14;
    auto sustain = [&] (double start) { return powerSpectrum (m.data(), n, (int) ((start + 0.100) * sr), (int) (0.350 * sr), bigOrder); };
    const auto s1 = sustain (starts[0]);
    const double binHz = sr / (double) (1 << bigOrder);
    {
        // Flatness 100 Hz-10 kHz.
        double logSum = 0.0, sum = 0.0;
        int count = 0;
        for (size_t i = (size_t) (100.0 / binHz); i < s1.size() && (double) i * binHz < 10000.0; ++i)
        {
            logSum += std::log (s1[i] + 1.0e-20);
            sum += s1[i];
            ++count;
        }
        v[Flatness] = count > 0 && sum > 0 ? 10.0 * std::log10 (std::exp (logSum / count) / (sum / count)) : -100.0;
        // Partials: peaks within 60 dB of the strongest, standing 10 dB above their surroundings.
        std::vector<double> d (s1.size());
        for (size_t i = 0; i < s1.size(); ++i) d[i] = db (s1[i] + 1.0e-20);
        const double top = *std::max_element (d.begin(), d.end());
        int partials = 0;
        const int lo = (int) (30.0 / binHz), hi = std::min ((int) d.size() - 13, (int) (12000.0 / binHz));
        for (int i = std::max (lo, 13); i < hi; ++i)
        {
            if (d[(size_t) i] < top - 60.0) continue;
            bool isMax = true;
            for (int k = -3; k <= 3 && isMax; ++k) isMax = k == 0 || d[(size_t) i] >= d[(size_t) (i + k)];
            if (! isMax) continue;
            const double left = *std::min_element (d.begin() + i - 12, d.begin() + i);
            const double right = *std::min_element (d.begin() + i + 1, d.begin() + i + 13);
            if (d[(size_t) i] - std::max (left, right) >= 10.0) ++partials;
        }
        v[Partials] = partials;
    }
    if (starts.size() >= 2)
    {
        const auto a = thirdOctaves (s1, sr, bigOrder), b = thirdOctaves (sustain (starts[1]), sr, bigOrder);
        const double top = std::max (*std::max_element (a.begin(), a.end()), *std::max_element (b.begin(), b.end()));
        double diff = 0.0;
        int count = 0;
        for (size_t i = 0; i < a.size(); ++i)
            if (a[i] > top - 60.0 || b[i] > top - 60.0) { diff += std::abs (a[i] - b[i]); ++count; }
        v[Variation] = count > 0 ? diff / count : 0.0;
    }
    {
        // Pitch movement on each hit (frames within 100 cents of the hit's median), averaged.
        std::vector<double> spread, f0All;
        for (double s : starts)
        {
            auto track = pitchTrack (m, sr, s + 0.100, s + 0.450);
            std::vector<double> valid;
            for (double f : track) if (f > 0.0) valid.push_back (f);
            const double med = median (valid);
            if (! std::isfinite (med)) continue;
            f0All.push_back (med);
            std::vector<double> cents;
            for (double f : valid)
            {
                const double c = 1200.0 * std::log2 (f / med);
                if (std::abs (c) < 100.0) cents.push_back (c);
            }
            if (cents.size() >= 5) spread.push_back (stddev (cents));
        }
        v[PitchMove] = spread.empty() ? std::numeric_limits<double>::quiet_NaN() : median (spread);

        // Odd / even harmonics of the first hit, at the measured f0 (the written note if none).
        const double f0 = ! f0All.empty() ? f0All.front() : 440.0 * std::pow (2.0, (pitch - 69) / 12.0);
        double odd = 0.0, even = 0.0;
        for (int k = 2; k <= 16; ++k)
        {
            const double fk = k * f0;
            if (fk > 0.45 * sr) break;
            double peak = 0.0;
            for (size_t i = (size_t) (fk * 0.97 / binHz); i < s1.size() && (double) i * binHz <= fk * 1.03; ++i) peak = std::max (peak, s1[i]);
            (k % 2 == 1 ? odd : even) += peak;
        }
        v[OddEven] = std::clamp (db (odd / std::max (1.0e-20, even)), -40.0, 40.0);
    }
    {
        // Brightness movement: centroid per 10 ms frame, standard deviation in cents. Chords for pads / keys / stabs.
        const bool chordRole = pitch == 48 && ! clip.chords.empty();
        std::vector<std::pair<double, double>> windows;
        if (chordRole)
            for (double s : clip.chords) windows.push_back ({ s + 0.100, s + 0.950 });
        else
            for (double s : starts) windows.push_back ({ s + 0.100, s + 0.450 });
        std::vector<double> spreads;
        for (const auto& [from, to] : windows)
        {
            std::vector<double> cents;
            for (int start = (int) (from * sr); start + 2048 <= std::min (n, (int) (to * sr)); start += (int) (0.01 * sr))
            {
                const auto p = powerSpectrum (m.data(), n, start, 2048, 11);
                double num = 0.0, den = 0.0;
                for (size_t i = 1; i < p.size(); ++i) { num += p[i] * (double) i; den += p[i]; }
                if (den > 1.0e-12) cents.push_back (1200.0 * std::log2 (std::max (1.0, num / den * sr / 2048.0)));
            }
            if (cents.size() >= 5) spreads.push_back (stddev (cents));
        }
        v[BrightMove] = spreads.empty() ? std::numeric_limits<double>::quiet_NaN() : median (spreads);
    }
    return v;
}

} // namespace pro
