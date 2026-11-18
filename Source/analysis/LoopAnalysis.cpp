#include "LoopAnalysis.h"
#include "AudioFeatures.h"
#include <juce_dsp/juce_dsp.h>
#include <algorithm>
#include <cmath>
#include <numeric>

namespace vf::loops
{

namespace
{
    constexpr double kRate = 22050.0;                 // analysis rate
    // Onsets: 1024-point frames, 256 hop (11.6 ms). Chords: 8192-point frames (2.7 Hz bins: a semitone apart even at
    // 100 Hz), 1024 hop.
    constexpr int kN = 1024, kHop = 256, kBins = kN / 2 + 1;
    constexpr int kChromaN = 8192, kChromaHop = 1024;
    constexpr int kMedian = 17;                       // HPSS median length (frames / bins)

    using Spectrogram = std::vector<std::vector<float>>;

    bool cancelled (const std::atomic<bool>* c) { return c != nullptr && c->load (std::memory_order_relaxed); }

    // Magnitude spectrogram, Hann frames of n centred on t * hop (the signal padded by half a frame at both ends).
    Spectrogram stft (const std::vector<float>& x, int n, int hop)
    {
        const juce::dsp::FFT fft ((int) std::lround (std::log2 ((double) n)));
        std::vector<float> window ((size_t) n), buf ((size_t) (2 * n));
        for (int i = 0; i < n; ++i)
            window[(size_t) i] = (float) (0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * i / n));
        const int frames = (int) x.size() / hop + 1;
        Spectrogram s ((size_t) frames, std::vector<float> ((size_t) (n / 2 + 1)));
        for (int t = 0; t < frames; ++t)
        {
            std::fill (buf.begin(), buf.end(), 0.0f);
            for (int i = 0; i < n; ++i)
            {
                const int at = t * hop - n / 2 + i;
                if (at >= 0 && at < (int) x.size())
                    buf[(size_t) i] = x[(size_t) at] * window[(size_t) i];
            }
            fft.performFrequencyOnlyForwardTransform (buf.data(), true);
            std::copy_n (buf.begin(), n / 2 + 1, s[(size_t) t].begin());
        }
        return s;
    }

    float median (float* v, int n)
    {
        std::nth_element (v, v + n / 2, v + n);
        return v[n / 2];
    }

    // Harmonic / percussive split with soft masks (Fitzgerald 2010): harmonic = median across time, percussive = median
    // across frequency; each part keeps the share of the magnitude its median's power claims.
    void hpss (const Spectrogram& s, Spectrogram& harmonic, Spectrogram& percussive, int timeLength = kMedian)
    {
        const int frames = (int) s.size(), bins = frames > 0 ? (int) s[0].size() : 0, half = kMedian / 2, timeHalf = timeLength / 2;
        harmonic = s;
        percussive = s;
        float v[64];
        for (int t = 0; t < frames; ++t)
            for (int k = 0; k < bins; ++k)
            {
                int n = 0;
                for (int j = std::max (0, t - timeHalf); j <= std::min (frames - 1, t + timeHalf); ++j) v[n++] = s[(size_t) j][(size_t) k];
                const float h = median (v, n);
                n = 0;
                for (int j = std::max (0, k - half); j <= std::min (bins - 1, k + half); ++j) v[n++] = s[(size_t) t][(size_t) j];
                const float p = median (v, n);
                const float mp = (p * p) / (h * h + p * p + 1.0e-12f);
                percussive[(size_t) t][(size_t) k] = s[(size_t) t][(size_t) k] * mp;
                harmonic[(size_t) t][(size_t) k] = s[(size_t) t][(size_t) k] * (1.0f - mp);
            }
    }

    double binHz (int k, int n = kN) { return k * kRate / n; }

    float bandEnergy (const std::vector<float>& frame, double lo, double hi)
    {
        float e = 0.0f;
        for (int k = 1; k < kBins; ++k)
            if (binHz (k) >= lo && binHz (k) < hi) e += frame[(size_t) k] * frame[(size_t) k];
        return e;
    }

    // Onset frames from the percussive part: log-compressed spectral flux, a moving-median threshold, local maxima at
    // least 50 ms apart.
    std::vector<std::pair<int, float>> onsetFrames (const Spectrogram& p)
    {
        const int frames = (int) p.size();
        // Frame 0 rises from silence: a hit on the loop's first sample is the downbeat.
        std::vector<float> flux ((size_t) frames, 0.0f);
        for (int t = 0; t < frames; ++t)
            for (int k = 1; k < kBins; ++k)
                flux[(size_t) t] += std::max (0.0f, std::log1p (100.0f * p[(size_t) t][(size_t) k])
                                                     - (t > 0 ? std::log1p (100.0f * p[(size_t) t - 1][(size_t) k]) : 0.0f));
        const float top = *std::max_element (flux.begin(), flux.end());
        if (top <= 1.0e-9f)
            return {};
        std::vector<std::pair<int, float>> peaks;
        const int gap = (int) std::ceil (0.05 * kRate / kHop);
        std::vector<float> window;
        for (int t = 0; t + 1 < frames; ++t)
        {
            window.clear();
            for (int j = std::max (0, t - 10); j <= std::min (frames - 1, t + 10); ++j) window.push_back (flux[(size_t) j]);
            const float threshold = median (window.data(), (int) window.size()) + 0.08f * top;
            const float f = flux[(size_t) t];
            if (f <= threshold || (t > 0 && f < flux[(size_t) t - 1]) || f < flux[(size_t) t + 1])
                continue;
            if (! peaks.empty() && t - peaks.back().first < gap)
            {
                if (f > peaks.back().second) peaks.back() = { t, f };
                continue;
            }
            peaks.push_back ({ t, f });
        }
        for (auto& [t, f] : peaks) f /= top;
        return peaks;
    }

    // The onset's time to about a millisecond: the steepest rise of the transient envelope (the first difference of the
    // signal, which favours attacks over sustained tones) within 15 ms before and 30 ms after the frame's centre (a
    // centred frame hears an onset up to half a frame, 23 ms, before it).
    double refine (const std::vector<float>& x, double sr, double estimate)
    {
        const int ms = std::max (1, (int) std::lround (0.001 * sr));
        const int from = std::max (0, (int) ((estimate - 0.015) * sr)), to = std::min ((int) x.size() - 1, (int) ((estimate + 0.030) * sr));
        if (to - from < 4 * ms)
            return estimate;
        // Before the loop's first sample is silence: a hit on it rises from nothing.
        double bestRise = -1.0, bestAt = estimate, previous = from == 0 ? 0.0 : -1.0;
        for (int i = from; i + ms <= to; i += ms)
        {
            double e = 0.0;
            for (int j = i; j < i + ms; ++j) { const double d = x[(size_t) j] - (j > 0 ? x[(size_t) j - 1] : 0.0f); e += d * d; }
            if (previous >= 0.0 && e - previous > bestRise)
            {
                bestRise = e - previous;
                bestAt = (double) i / sr;
            }
            previous = e;
        }
        return bestAt;
    }

    // Chord templates (semitones above the root) and whether each reads as minor on the chord track.
    struct Template { const char* name; std::array<int, 4> tones; int count; bool minor; float weight; };
    const Template kTemplates[] {
        { "",     { 0, 4, 7, 0 }, 3, false, 1.0f },  { "m",    { 0, 3, 7, 0 }, 3, true, 1.0f },
        { "7",    { 0, 4, 7, 10 }, 4, false, 0.95f }, { "maj7", { 0, 4, 7, 11 }, 4, false, 0.95f },
        { "m7",   { 0, 3, 7, 10 }, 4, true, 0.95f },  { "sus2", { 0, 2, 7, 0 }, 3, false, 0.9f },
        { "sus4", { 0, 5, 7, 0 }, 3, false, 0.9f },
    };

    float cosine (const std::array<float, 12>& chroma, int root, const Template& t)
    {
        float dot = 0.0f, norm = 0.0f;
        for (float c : chroma) norm += c * c;
        for (int i = 0; i < t.count; ++i) dot += chroma[(size_t) ((root + t.tones[(size_t) i]) % 12)];
        return norm > 0.0f ? t.weight * dot / (std::sqrt (norm) * std::sqrt ((float) t.count)) : 0.0f;
    }

    // Krumhansl-Kessler key profiles.
    constexpr float kMajor[12] { 6.35f, 2.23f, 3.48f, 2.33f, 4.38f, 4.09f, 2.52f, 5.19f, 2.39f, 3.66f, 2.29f, 2.88f };
    constexpr float kMinor[12] { 6.33f, 2.68f, 3.52f, 5.38f, 2.60f, 3.53f, 2.54f, 4.75f, 3.98f, 2.69f, 3.34f, 3.17f };

    float correlation (const std::array<float, 12>& chroma, const float* profile, int key)
    {
        float mc = 0.0f, mp = 0.0f;
        for (int i = 0; i < 12; ++i) { mc += chroma[(size_t) i]; mp += profile[i]; }
        mc /= 12.0f; mp /= 12.0f;
        float num = 0.0f, dc = 0.0f, dp = 0.0f;
        for (int i = 0; i < 12; ++i)
        {
            const float c = chroma[(size_t) ((i + key) % 12)] - mc, p = profile[i] - mp;
            num += c * p; dc += c * c; dp += p * p;
        }
        return dc > 0.0f && dp > 0.0f ? num / std::sqrt (dc * dp) : 0.0f;
    }
}

Result analyse (const SampleData& loop, double hostBpm, const std::atomic<bool>* cancel, const std::vector<HeardNote>* notes)
{
    Result r;
    if (loop.length() < 1000 || loop.sampleRate <= 0.0)
    {
        r.error = "load a loop first";
        return r;
    }

    // Mono at the loop's own rate (for the onset times) and at the analysis rate.
    std::vector<float> mono ((size_t) loop.length());
    for (int ch = 0; ch < loop.channels(); ++ch)
        for (int i = 0; i < loop.length(); ++i)
            mono[(size_t) i] += loop.buffer.getSample (ch, i) / (float) loop.channels();
    const double duration = loop.length() / loop.sampleRate;

    // Tempo and bars: the host's when the loop is a whole number of bars there (4 % slack), or whole bars plus a tail
    // (up to 15 % over, or any length whose audio after the last bar is 20 dB under the loop's: a reverb or delay
    // tail, review 2026-10-06 I4); else the bar count of 1, 2, 4 or 8 whose tempo is nearest the host's (60-200 BPM).
    const double host = juce::jlimit (40.0, 300.0, hostBpm > 0.0 ? hostBpm : 120.0);
    const double barsAtHost = duration / (240.0 / host);
    auto rms = [&mono] (size_t from, size_t to)
    {
        double sum = 0.0;
        for (size_t i = from; i < to; ++i) sum += (double) mono[i] * mono[i];
        return to > from ? std::sqrt (sum / (double) (to - from)) : 0.0;
    };
    if (const int n = (int) std::lround (barsAtHost); n >= 1 && n <= 8 && std::abs (barsAtHost - n) <= 0.04 * n)
    {
        r.bpm = host;
        r.bars = n;
    }
    else if (const int whole = (int) std::floor (barsAtHost); whole >= 1 && whole <= 8)
    {
        const auto end = std::min (mono.size(), (size_t) std::lround (whole * 240.0 / host * loop.sampleRate));
        const double body = rms (0, end), tail = rms (end, mono.size());
        if (barsAtHost - whole <= 0.15 * whole || (body > 0.0 && tail <= 0.1 * body))
        {
            r.bpm = host;
            r.bars = whole;
            r.tailSeconds = (double) (mono.size() - end) / loop.sampleRate;
            mono.resize (end);                      // the bars only: the tail is the next loop's
        }
    }
    if (r.bars == 0)
    {
        double best = 1.0e9;
        for (int count : { 1, 2, 4, 8 })
        {
            const double bpm = 240.0 * count / duration;
            if (bpm < 60.0 || bpm > 200.0) continue;
            if (const double d = std::abs (std::log (bpm / host)); d < best) { best = d; r.bpm = bpm; r.bars = count; }
        }
        if (r.bars == 0)
        {
            r.error = "the loop's length (" + juce::String (duration, 2) + " s) is not 1, 2, 4 or 8 bars at a usable tempo";
            return r;
        }
    }
    r.bars = std::min (r.bars, 4);                   // the drum lane holds 64 steps; the chord track 8 slots
    const double barSec = 240.0 / r.bpm, stepSec = barSec / 16.0;
    const int steps = 16 * r.bars;

    juce::AudioBuffer<float> in (1, (int) mono.size());
    in.copyFrom (0, 0, mono.data(), (int) mono.size());
    const auto low = features::resample (in, loop.sampleRate, kRate);
    std::vector<float> x ((size_t) low.getNumSamples());
    std::copy_n (low.getReadPointer (0), x.size(), x.begin());
    if (cancelled (cancel)) return r;

    const auto spec = stft (x, kN, kHop);
    Spectrogram harmonic, percussive;
    hpss (spec, harmonic, percussive);
    if (cancelled (cancel)) return r;

    // ---- Percussive: onsets, voices, the pattern, swing and groove. A loop whose percussive part is under 3 % of its
    // energy has no drums (a pad's attacks are onsets too, but not a beat).
    double harmonicShare = 0.0, percussiveShare = 0.0;
    for (size_t t = 0; t < spec.size(); ++t)
        for (int k = 0; k < kBins; ++k)
        {
            harmonicShare += (double) harmonic[t][(size_t) k] * harmonic[t][(size_t) k];
            percussiveShare += (double) percussive[t][(size_t) k] * percussive[t][(size_t) k];
        }
    r.hasDrums = percussiveShare >= 0.03 * (harmonicShare + percussiveShare + 1.0e-30);
    const auto peaks = r.hasDrums ? onsetFrames (percussive) : std::vector<std::pair<int, float>> {};
    // A hit's bands: what it adds to the whole spectrum (its frames against the one before it). A kick's sustained body
    // is "harmonic" to the median filters, so the percussive part alone would hear only its click.
    // Kick: 15 % or more of that energy under 150 Hz. Hat: under 3 % from 150 Hz to 3 kHz (a snare under a pad keeps
    // 4 % or more there). Snare (or clap, rim): the rest. A hat under a kick is heard when the kick's top is at least
    // half a lone hat's (the median of the loop's hats).
    struct Bands { float low, mid, high; };
    std::vector<Bands> bands;
    std::vector<float> added ((size_t) kBins);
    for (const auto& peak : peaks)
    {
        const int t = peak.first;
        std::fill (added.begin(), added.end(), 0.0f);
        const auto& before = spec[(size_t) std::max (0, t - 3)];
        for (int j = t; j < std::min ((int) spec.size(), t + 3); ++j)
            for (int k = 0; k < kBins; ++k)
                added[(size_t) k] += std::max (0.0f, spec[(size_t) j][(size_t) k] - (t >= 3 ? before[(size_t) k] : 0.0f));
        bands.push_back ({ bandEnergy (added, 30.0, 150.0), bandEnergy (added, 150.0, 3000.0), bandEnergy (added, 5000.0, 11000.0) });
    }
    std::vector<int> voices;
    std::vector<float> hatTops;
    for (const auto& b : bands)
    {
        const float sum = b.low + b.mid + b.high + 1.0e-20f;
        const auto v = b.low / sum >= 0.15f ? vibe::DrumVoice::Kick
                     : b.mid / sum < 0.03f && b.low / sum < 0.05f ? vibe::DrumVoice::ClosedHat : vibe::DrumVoice::Snare;
        voices.push_back ((int) v);
        if (v == vibe::DrumVoice::ClosedHat) hatTops.push_back (b.high);
    }
    float hatTop = 0.0f;
    if (! hatTops.empty())
    {
        std::nth_element (hatTops.begin(), hatTops.begin() + (std::ptrdiff_t) (hatTops.size() / 2), hatTops.end());
        hatTop = hatTops[hatTops.size() / 2];
    }
    for (size_t i = 0; i < peaks.size(); ++i)
    {
        const double at = refine (mono, loop.sampleRate, peaks[i].first * kHop / kRate);
        if (at >= r.bars * barSec - 0.5 * stepSec)
            continue;                                   // a hit on the next loop's downbeat
        r.onsets.push_back ({ at, peaks[i].second, voices[i] });
        if (voices[i] == (int) vibe::DrumVoice::Kick && hatTop > 0.0f && bands[i].high >= 0.5f * hatTop)
            r.onsets.push_back ({ at, peaks[i].second, (int) vibe::DrumVoice::ClosedHat });
    }

    auto& d = r.drums;
    d.enabled = ! r.onsets.empty();
    d.edited = true;
    d.length = steps;
    std::array<std::vector<double>, vibe::kGrooveSteps> offsets;   // per step, seconds
    std::vector<double> even, odd;
    for (size_t i = 0; i < r.onsets.size(); ++i)
    {
        const auto& o = r.onsets[i];
        const int step = (int) std::lround (o.seconds / stepSec) % steps;
        const double offset = o.seconds - (double) std::lround (o.seconds / stepSec) * stepSec;
        const int vel = juce::jlimit (1, 127, (int) std::lround (50.0 + 77.0 * std::pow ((double) o.strength, 0.7)));
        auto& cell = d.vel[(size_t) o.voice][(size_t) step];
        cell = (uint8_t) std::max ((int) cell, vel);
        if (i > 0 && std::abs (r.onsets[i - 1].seconds - o.seconds) < 1.0e-9)
            continue;                                   // a hat on a kick: one hit for the timing
        offsets[(size_t) step].push_back (offset);
        ((step & 1) != 0 ? odd : even).push_back (offset);
    }
    auto med = [] (std::vector<double> v)
    {
        if (v.empty()) return 0.0;
        std::nth_element (v.begin(), v.begin() + (std::ptrdiff_t) (v.size() / 2), v.end());
        return v[v.size() / 2];
    };
    const double latency = med (even);                  // the grid as the loop plays it (detection lag included)
    const double swingSec = odd.size() >= 2 ? std::max (0.0, med (odd) - latency) : 0.0;
    r.swing = (float) juce::jlimit (0.0, 1.0, swingSec / (0.5 * stepSec));
    r.groove.length = steps;
    r.groove.swing = r.swing;
    for (int s = 0; s < steps; ++s)
        if (! offsets[(size_t) s].empty())
        {
            double sum = 0.0;
            for (double o : offsets[(size_t) s]) sum += o;
            const double residual = sum / (double) offsets[(size_t) s].size() - latency - ((s & 1) != 0 ? r.swing * 0.5 * stepSec : 0.0);
            r.groove.offsetMs[(size_t) s] = (float) juce::jlimit (-25.0, 25.0, residual * 1000.0);
        }
    if (cancelled (cancel)) return r;

    // ---- Harmonic: chroma per beat (fine frames, their own separation), chord per bar, key.
    const auto fine = stft (x, kChromaN, kChromaHop);
    Spectrogram harmonicFine, percussiveFine;
    hpss (fine, harmonicFine, percussiveFine, 9);
    if (cancelled (cancel)) return r;
    std::array<float, 12> total {};
    float harmonicEnergy = 0.0f, percussiveEnergy = 0.0f;
    std::vector<std::array<float, 12>> beats ((size_t) (4 * r.bars));
    const int fineBins = kChromaN / 2 + 1;
    for (size_t t = 0; t < harmonicFine.size(); ++t)
    {
        const int beat = (int) ((double) t * kChromaHop / kRate / (barSec / 4.0));
        for (int k = 1; k < fineBins; ++k)
        {
            const float h = harmonicFine[t][(size_t) k], p = percussiveFine[t][(size_t) k];
            harmonicEnergy += h * h;
            percussiveEnergy += p * p;
            const double hz = binHz (k, kChromaN);
            if (hz < 65.0 || hz > 2100.0 || beat >= (int) beats.size()) continue;
            const int pc = (((int) std::lround (12.0 * std::log2 (hz / 440.0)) + 69) % 12 + 12) % 12;
            beats[(size_t) beat][(size_t) pc] += h;
            total[(size_t) pc] += h;
        }
    }
    // B2: with the loop's notes, the chroma per beat is the notes' time on it x their amplitude, the lowest note of a beat
    // counting twice (the bass names the chord's root); the energy test then asks for notes rather than a harmonic part.
    const bool fromNotes = notes != nullptr && ! notes->empty();
    if (fromNotes)
    {
        total = {};
        for (auto& b : beats) b = {};
        const double beatSec = barSec / 4.0;
        for (size_t b = 0; b < beats.size(); ++b)
        {
            const double from = (double) b * beatSec, to = from + beatSec;
            int lowest = 128;
            for (const auto& note : *notes)
                if (note.end > from && note.start < to)
                    lowest = std::min (lowest, note.pitch);
            for (const auto& note : *notes)
            {
                const double overlap = std::min (to, note.end) - std::max (from, note.start);
                if (overlap <= 0.0) continue;
                const float w = (float) (overlap / beatSec) * note.amplitude * (note.pitch == lowest ? 2.0f : 1.0f);
                beats[b][(size_t) (note.pitch % 12)] += w;
                total[(size_t) (note.pitch % 12)] += w;
            }
        }
    }
    const float peakPc = *std::max_element (total.begin(), total.end());
    const float meanPc = std::accumulate (total.begin(), total.end(), 0.0f) / 12.0f;
    // The chord per bar: the template whose scores, summed over the bar's beats, are highest (a passing note on one beat
    // does not change the bar's chord). Chords are reported only when the templates fit (mean cosine 0.7 or more): a
    // drum loop's snare tone and hat partials are tonal too, but not chords.
    struct BarChord { int root = 0; const Template* tmpl = &kTemplates[0]; float fit = 0.0f; };
    std::vector<BarChord> barChords ((size_t) r.bars);
    float meanFit = 0.0f;
    for (int bar = 0; bar < r.bars; ++bar)
    {
        auto& bc = barChords[(size_t) bar];
        float bestScore = -1.0f;
        for (int root = 0; root < 12; ++root)
            for (const auto& tmpl : kTemplates)
            {
                float score = 0.0f;
                for (int b = 0; b < 4; ++b) score += cosine (beats[(size_t) (bar * 4 + b)], root, tmpl);
                if (score > bestScore) { bestScore = score; bc.root = root; bc.tmpl = &tmpl; }
            }
        bc.fit = bestScore / 4.0f;
        meanFit += bc.fit / (float) r.bars;
    }
    r.hasChords = fromNotes ? (meanPc > 0.0f && meanFit >= 0.6f)
                            : harmonicEnergy > 0.05f * (harmonicEnergy + percussiveEnergy) && meanPc > 0.0f && peakPc / meanPc > 1.6f && meanFit >= 0.7f;
    if (r.hasChords)
    {
        float best = -1.0f;
        for (int key = 0; key < 12; ++key)
            for (bool minor : { false, true })
                if (const float c = correlation (total, minor ? kMinor : kMajor, key); c > best)
                {
                    best = c;
                    r.key = key;
                    r.scale = minor ? theory::Scale::Minor : theory::Scale::Major;
                }
        juce::StringArray names;
        for (int bar = 0; bar < r.bars; ++bar)
        {
            const auto& bc = barChords[(size_t) bar];
            const auto chord = theory::makeChord (bc.root, bc.tmpl->minor);
            r.chords.push_back (chord);
            r.slots[(size_t) bar] = (int8_t) theory::slotFor (chord, r.key, r.scale);
            names.add (theory::noteName (bc.root) + bc.tmpl->name);
        }
        r.summary = names.joinIntoString (" ") + " (" + theory::noteName (r.key) + (r.scale == theory::Scale::Minor ? " minor)" : " major)");
    }

    int hits = 0;
    for (const auto& row : d.vel) for (auto v : row) hits += v > 0 ? 1 : 0;
    const auto dot = juce::String::fromUTF8 (" \xc2\xb7 ");
    const juce::String groove = hits > 0 ? juce::String (hits) + " hits, swing " + juce::String (50 + juce::roundToInt (25.0f * r.swing)) + " %"
                                         : juce::String ("no drums heard");
    r.summary = juce::String (r.bars) + (r.bars == 1 ? " bar at " : " bars at ") + juce::String (juce::roundToInt (r.bpm)) + " BPM"
              + (r.tailSeconds >= 0.05 ? " (+" + juce::String (r.tailSeconds, 1) + " s tail)" : juce::String()) + dot
              + groove + (r.hasChords ? dot + r.summary : dot + "no chords heard");
    r.ok = hits > 0 || r.hasChords;
    if (! r.ok)
        r.error = "no hits or chords found";
    return r;
}

} // namespace vf::loops
