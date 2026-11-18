#include "Guards.h"
#include "../ai/PatchEdit.h"
#include <juce_dsp/juce_dsp.h>
#include <cmath>

namespace vf::guards
{

namespace
{
    using namespace edit;

    // generator_rules.json's categories, for the roles the code has.
    enum class Category { Drums, Basses, Pads, Keys, Synths, Plucks, Bells };

    Category categoryOf (Role r)
    {
        switch (r)
        {
            case Role::Kick: case Role::Snare: case Role::Clap: case Role::HiHat: case Role::Perc:
                return Category::Drums;
            case Role::Bass: case Role::Sub808: case Role::Reese: case Role::AcidBass: case Role::Growl: case Role::Rumble:
            case Role::LogDrum: case Role::OrganBass:
                return Category::Basses;
            case Role::Pad: case Role::Atmos: case Role::Drone: return Category::Pads;
            case Role::Keys:  return Category::Keys;
            case Role::Pluck: return Category::Plucks;
            case Role::Bell:  return Category::Bells;
            case Role::Lead: case Role::SupersawLead: case Role::Hoover: case Role::Stab: case Role::Arp: case Role::VocalChop:
            case Role::Count: break;
        }
        return Category::Synths;
    }

    // Thresholds: generator_rules.json "guards", tuned in GEN-07 (2026-10-13) against the reference library's renders of
    // the A1 reference clip (VibeForgeSQ "tuning", gen07_tuning.csv):
    // - Mud (200-400 Hz share): on these notes the share is mostly the notes themselves - C4's fundamental is 262 Hz, a C3
    //   triad's second harmonics fall in the band - and the reference library reaches -0.2 dB (plucks), -1.3 (pads), -1.4
    //   (keys), -2.8 (leads). It stays for chord stabs (references at most -5.0 dB: -3 dB here) and Reese basses (-4 dB).
    // - Transient: the attack time (10-90 % of the RMS envelope), not the share of energy in the first 25 ms - that share
    //   was the tail's, and the reference plucks and stabs all failed it (0.01-0.58 against 0.6). Plucks: 45 ms (1.5 x the
    //   slowest reference pluck, 29 ms). Drums: 10 ms (no drum references yet: provisional). Stabs: none (reference stabs swell
    //   for up to 650 ms).
    constexpr float kSilenceDb = -50.0f;
    constexpr float kMudStabDb = -3.0f, kMudBassDb = -4.0f;
    constexpr float kPiercingHz = 6500.0f;
    constexpr float kPluckAttackMs = 45.0f, kDrumAttackMs = 10.0f;
    constexpr double kTransientWindow = 0.025;
    constexpr float kKickPeakMs = 5.0f;
    constexpr float kSideLowDb = -40.0f;
    constexpr uint32_t kRejects = bit (Guard::Silence) | bit (Guard::Clip);

    float mudLimit (Role role) { return categoryOf (role) == Category::Basses ? kMudBassDb : kMudStabDb; }
    float attackLimitMs (Role role) { return role == Role::Pluck ? kPluckAttackMs : kDrumAttackMs; }
    float attackMs (const Measures& m) { return 1000.0f * std::pow (10.0f, m.logAttack); }

    double powDb (double ratio) { return 10.0 * std::log10 (std::max (ratio, 1.0e-30)); }

    const std::vector<float>& hann4096()
    {
        static const std::vector<float> w = []
        {
            std::vector<float> v (4096);
            for (size_t i = 0; i < v.size(); ++i)
                v[i] = (float) (0.5 - 0.5 * std::cos (2.0 * juce::MathConstants<double>::pi * (double) i / (double) v.size()));
            return v;
        }();
        return w;
    }

    // 7-term Blackman-Harris (sidelobes below -180 dB), as the SQ harness's mono measurement: a 130 Hz partial must not
    // leak into the bins under 120 Hz.
    const std::vector<float>& blackmanHarris32768()
    {
        static const std::vector<float> w = []
        {
            static constexpr double a[] { 0.27105140069342, 0.43329793923448, 0.21812299954311, 0.06592544638803,
                                          0.01081174209837, 0.00077658482522, 0.00001388721735 };
            std::vector<float> v (32768);
            for (size_t i = 0; i < v.size(); ++i)
            {
                double s = 0.0;
                for (int k = 0; k < 7; ++k)
                    s += (k % 2 == 0 ? 1.0 : -1.0) * a[k] * std::cos (2.0 * juce::MathConstants<double>::pi * k * (double) i / (double) v.size());
                v[i] = (float) s;
            }
            return v;
        }();
        return w;
    }

    // Built once, shared by the worker threads (transforms are const).
    const juce::dsp::FFT& fftFor (int size)
    {
        static const juce::dsp::FFT small (12), large (15);
        jassert (size == 4096 || size == 32768);
        return size == 4096 ? small : large;
    }

    // Spectral flux between consecutive frames (GEN-05 diversity): the positive change of the magnitude spectrum scaled to
    // unit sum, averaged with each frame's energy as its weight (a quiet tail barely counts).
    struct Flux
    {
        std::vector<double> previous, current;
        double sum = 0.0, weight = 0.0;
        float mean() const noexcept { return weight > 0.0 ? (float) (sum / weight) : 0.0f; }
    };

    // Adds a windowed frame's power per bin (0 .. n/2) to sum.
    void addPower (const juce::dsp::FFT& fft, const float* x, int count, const std::vector<float>& window, std::vector<float>& buf,
                   std::vector<double>& sum, Flux* flux)
    {
        const int n = (int) window.size();
        std::fill (buf.begin(), buf.end(), 0.0f);
        const int offset = (n - count) / 2;               // a render shorter than a frame sits in its middle
        for (int i = 0; i < count; ++i)
            buf[(size_t) (offset + i)] = x[i] * window[(size_t) (offset + i)];
        fft.performRealOnlyForwardTransform (buf.data(), true);
        double energy = 0.0;
        for (int k = 0; k <= n / 2; ++k)
        {
            const double re = buf[(size_t) (2 * k)], im = buf[(size_t) (2 * k + 1)];
            sum[(size_t) k] += re * re + im * im;
            energy += re * re + im * im;
        }
        if (flux == nullptr || energy <= 1.0e-20)
            return;
        flux->current.resize ((size_t) (n / 2 + 1));
        double total = 0.0;
        for (int k = 0; k <= n / 2; ++k)
        {
            const double re = buf[(size_t) (2 * k)], im = buf[(size_t) (2 * k + 1)];
            flux->current[(size_t) k] = std::sqrt (re * re + im * im);
            total += flux->current[(size_t) k];
        }
        for (auto& m : flux->current)
            m /= total;                                   // unit sum: flux 0 (static) .. 1, whatever the noisiness
        if (flux->previous.size() == flux->current.size())
        {
            double up = 0.0;
            for (size_t k = 0; k < flux->current.size(); ++k)
                up += std::max (0.0, flux->current[k] - flux->previous[k]);
            flux->sum += up * energy;
            flux->weight += energy;
        }
        std::swap (flux->previous, flux->current);
    }

    // Power spectrum summed over full frames: the first one centred on the first sample (the test render starts with
    // 10 ms of silence, so the zeros before it make no edge, and the attack weighs like the rest - a drum's first 150 ms
    // would otherwise sit in the window's skirt), the last one flush with the end (a reverb still ringing there would be
    // cut mid-window and splatter into the low bins).
    std::vector<double> spectrum (const std::vector<float>& x, const std::vector<float>& window, int hop, Flux* flux = nullptr)
    {
        const int n = (int) window.size();
        const auto& fft = fftFor (n);
        std::vector<float> padded ((size_t) n / 2, 0.0f);
        padded.insert (padded.end(), x.begin(), x.end());
        std::vector<float> buf ((size_t) (2 * n));
        std::vector<double> sum ((size_t) (n / 2 + 1), 0.0);
        if (padded.size() <= (size_t) n)
            addPower (fft, padded.data(), (int) padded.size(), window, buf, sum, flux);
        else
        {
            for (size_t start = 0; start + (size_t) n < padded.size(); start += (size_t) hop)
                addPower (fft, padded.data() + start, n, window, buf, sum, flux);
            addPower (fft, padded.data() + padded.size() - (size_t) n, n, window, buf, sum, nullptr);   // overlaps oddly: no flux
        }
        return sum;
    }

    // The measures plus the mono sum's power spectrum (4096-point frames), for predicting the output stage's filters.
    struct Analysis
    {
        Measures m;
        std::vector<double> power;
        double binHz = 0.0;
    };

    Analysis analyse (const juce::AudioBuffer<float>& audio, const RenderSpec& spec)
    {
        Analysis a;
        auto& m = a.m;
        const int n = audio.getNumSamples();
        if (n == 0 || audio.getNumChannels() == 0)
            return a;
        const double sr = spec.sampleRate;
        const float* l = audio.getReadPointer (0);
        const float* r = audio.getReadPointer (audio.getNumChannels() > 1 ? 1 : 0);

        double start = spec.notes.empty() ? 0.0 : spec.notes.front().start, length = spec.notes.empty() ? spec.seconds : 0.0;
        for (const auto& note : spec.notes)
        {
            start = std::min (start, note.start);
            length = std::max (length, note.length);
        }
        const int on = juce::jlimit (0, n - 1, (int) std::lround (start * sr));
        const int off = juce::jlimit (on + 1, n, on + (int) std::lround (length * sr));
        const int window = juce::jlimit (1, n - on, (int) std::lround (kTransientWindow * sr));

        float peak = 0.0f, peakFromOn = 0.0f;
        double first = 0.0, total = 0.0;
        std::vector<float> mid ((size_t) n), side ((size_t) n);
        for (int i = 0; i < n; ++i)
        {
            if (! std::isfinite (l[i]) || ! std::isfinite (r[i]))
            {
                m.finite = false;
                return a;
            }
            const float x = std::max (std::abs (l[i]), std::abs (r[i]));
            peak = std::max (peak, x);
            if (i >= on) peakFromOn = std::max (peakFromOn, x);
            const double e = 0.5 * ((double) l[i] * l[i] + (double) r[i] * r[i]);
            if (i >= on && i < on + window) first += e;
            if (i >= on) total += e;
            mid[(size_t) i] = 0.5f * (l[i] + r[i]);
            side[(size_t) i] = 0.5f * (l[i] - r[i]);
        }
        m.peakDb = peak > 1.0e-9f ? juce::Decibels::gainToDecibels (peak) : -180.0f;
        // Silence: the loudest 10 ms while the note is held. Averaged over the note, a 36 ms hat in a 100 ms window read
        // -51 dB at Patch Level 0 (loudness matching lifts it) and was taken for silent.
        {
            const int w10 = std::max (1, (int) std::lround (0.01 * sr));
            double loudest = 0.0;
            for (int i = on; i < off; i += w10)
            {
                double e = 0.0;
                const int end = std::min (off, i + w10);
                for (int j = i; j < end; ++j)
                    e += 0.5 * ((double) l[j] * l[j] + (double) r[j] * r[j]);
                loudest = std::max (loudest, e / (double) (end - i));
            }
            m.noteRmsDb = (float) std::max (-100.0, powDb (loudest));
        }
        m.transientShare = total > 1.0e-20 ? (float) (first / total) : 1.0f;
        // Time to peak: the first time the sound comes within 1 dB of its peak. A held 808 repeats its peak every cycle,
        // so the loudest single sample can sit anywhere in the note.
        int peakAt = on;
        while (peakAt < n - 1 && std::max (std::abs (l[peakAt]), std::abs (r[peakAt])) < peakFromOn * 0.891f)
            ++peakAt;
        m.timeToPeakMs = (float) ((peakAt - on) * 1000.0 / sr);

        // Attack (the transient guard), onset and decay (diversity features, GEN-05) on a 1 ms RMS envelope from the note-on:
        // attack from 10 % to 90 % of its maximum, onset from 10 % to 50 %, decay from the onset's end until the envelope
        // stays 20 dB below its maximum (to the end of the render when it never gets there). The decay ends where it stays
        // down for 25 ms, longer than a period of the lowest test note (C2, 15 ms; a kick's tail near 40 Hz, 25 ms): a 1 ms
        // window dips inside one cycle of a low note, and GEN-07c found an acid bass at C2 read as a 5 ms decay. Nor does a
        // gate's gap end it: a sound that comes back to half its maximum after one has not decayed.
        // GEN-07e: why the diversity features don't use the attack, nor the maximum's place. A held level ripples 1-5 dB
        // (unison beating, motion), differently on every keypress (each note-on draws new voice randomness), so the loudest
        // millisecond falls anywhere on the hold, and 90 % (-0.9 dB) is first reached at the onset on one keypress and at a
        // ripple's crest hundreds of ms later on another: the same lead's attack read 5 or 258 ms, an arp bass's decay
        // (then from the maximum) 63 or 444 ms with the envelopes within 0.5 dB. The onset uses only levels the rise passes
        // before the ripple starts: 50 % (-6.0 dB) is the highest of the 10 % levels below a 5 dB ripple (60 % is -4.4 dB).
        // So it holds for ripples under 6 dB; deeper ones (unison starting out of phase on some keypresses) still move it.
        // A strike that passes 50 % and falls 20 dB before a later, louder swell is timed through the swell (the sound comes
        // back to half its maximum), as before from the swell's maximum. The gap rule has a cliff of its own: echoes, deep
        // pumping or an arp coming back near 50 % after a -20 dB gap can flip a decay by hundreds of ms; on the factory
        // prompts' replays the decay moved 0.32 log10 s at most.
        // Rules that kept 90 % but ended the attack where the rise stalls (a 10 % step over 3 times the mean, or a knee
        // where the rise slows 4 times) cut it on some keypresses and not others and moved it further on 1 replay in 20.
        // The guard keeps 10-90 %, as its limits were tuned on (GEN-07).
        {
            const int hop = std::max (1, (int) std::lround (0.001 * sr));    // 1 ms: a 5 ms step was 0.6 standard deviations
            std::vector<float> env;
            for (int i = on; i < n; i += hop)
            {
                double e = 0.0;
                const int end = std::min (n, i + hop);
                for (int j = i; j < end; ++j)
                    e += 0.5 * ((double) l[j] * l[j] + (double) r[j] * r[j]);
                env.push_back ((float) std::sqrt (e / (double) (end - i)));
            }
            const auto top = std::max_element (env.begin(), env.end());
            if (top != env.end() && *top > 1.0e-7f)
            {
                const float peakEnv = *top;
                const auto reaches = [&env] (float level)
                {
                    return (double) (std::find_if (env.begin(), env.end(), [level] (float v) { return v >= level; }) - env.begin());
                };
                const double from = reaches (0.1f * peakEnv), half = reaches (0.5f * peakEnv);
                const double attack = (reaches (0.9f * peakEnv) - from) * hop / sr;
                const double onset = (half - from) * hop / sr;
                const auto hold = (std::ptrdiff_t) std::max (1L, std::lround (0.025 * sr / hop));
                const auto onsetEnd = env.begin() + (std::ptrdiff_t) half;
                auto fall = onsetEnd;
                while ((fall = std::find_if (fall, env.end(), [peakEnv] (float v) { return v <= 0.1f * peakEnv; })) != env.end())
                {
                    const auto held = env.end() - fall > hold ? fall + hold : env.end();
                    const auto back = std::find_if (fall, held, [peakEnv] (float v) { return v > 0.1f * peakEnv; });
                    if (back == held)
                    {
                        // Stayed down (or the render ended down). A gate's gap, not the end, when the sound comes back to
                        // half its maximum, the level its onset ends at (GEN-07e: a trance gate pad's decay read 55 or
                        // 1693 ms by whether one gap reached -20 dB).
                        const auto again = std::find_if (held, env.end(), [peakEnv] (float v) { return v >= 0.5f * peakEnv; });
                        if (again == env.end())
                            break;
                        fall = again;
                        continue;
                    }
                    fall = back;                                 // a dip inside a cycle: look on from where it came back
                }
                const double decay = (double) (fall - onsetEnd) * hop / sr;
                m.logAttack = (float) std::log10 (std::max (0.001, attack));
                m.logOnset = (float) std::log10 (std::max (0.001, onset));
                m.logDecay = (float) std::log10 (std::max (0.005, decay));
            }
        }

        // Mud and centroid: the mono sum's spectrum, 20 Hz up.
        bool bass = true;
        {
            const auto& w = hann4096();
            Flux flux;
            a.power = spectrum (mid, w, 2048, &flux);
            m.flux = flux.mean();
            a.binHz = sr / (double) w.size();
            const auto sidePower = spectrum (side, w, 2048);
            double all = 0.0, band = 0.0, weighted = 0.0, low = 0.0, everything = 0.0;
            for (size_t k = 0; k < a.power.size(); ++k)
            {
                const double hz = (double) k * a.binHz;
                everything += a.power[k] + sidePower[k];
                if (k == 0) continue;
                if (hz < 150.0) low += a.power[k] + sidePower[k];
                if (hz < 20.0) continue;
                all += a.power[k];
                weighted += a.power[k] * hz;
                if (hz >= 200.0 && hz < 400.0) band += a.power[k];
            }
            if (all > 1.0e-20)
            {
                m.mudDb = (float) powDb (band / all);
                m.centroidHz = (float) (weighted / all);
            }
            bass = low > everything * 0.002;                 // a coarse look first (mid and side): the fine one costs more
        }

        // Side under 120 Hz re mid under 120 Hz (the SQ harness's mono-safety measurement). A sound with under 1 % of its
        // power (mid and side) below 120 Hz has no bass to speak of; bass in the side alone fails.
        if (bass)
        {
            const auto& w = blackmanHarris32768();
            const auto pm = spectrum (mid, w, 8192), ps = spectrum (side, w, 8192);   // quarter hops: the window is narrow
            const double binHz = sr / (double) w.size();
            double midLow = 0.0, sideLow = 0.0, all = 0.0;
            for (size_t k = 1; k < pm.size(); ++k)
            {
                all += pm[k] + ps[k];
                if ((double) k * binHz < 120.0) { midLow += pm[k]; sideLow += ps[k]; }
            }
            m.sideLowDb = midLow + sideLow > all * 0.01 && sideLow > 1.0e-20 ? (float) powDb (sideLow / std::max (midLow, 1.0e-20))
                                                                              : -100.0f;
        }
        return a;
    }

    // How far a measure is past its guard's limit, in dB (ms for kick attack): a fix may not push a guard that already
    // fails further out.
    float excess (Guard guard, const Measures& m, Role role)
    {
        switch (guard)
        {
            case Guard::Mud:        return m.mudDb - mudLimit (role);
            case Guard::Piercing:   return (float) (20.0 * std::log10 (std::max (1.0, (double) m.centroidHz) / kPiercingHz));
            case Guard::Transient:  return (float) (20.0 * std::log10 (std::max (1.0e-3, (double) attackMs (m)) / attackLimitMs (role)));
            case Guard::KickAttack: return m.timeToPeakMs - kKickPeakMs;
            case Guard::SubMono:    return m.sideLowDb - kSideLowDb;
            case Guard::Silence: case Guard::Clip: case Guard::Count: break;
        }
        return 0.0f;
    }

    // The highest output high-pass the mud fix may set: a fifth below the lowest note the role plays in its phrase
    // (offline::phraseFor), where it costs under 1 dB. The guard measures at generator_rules' test notes (synths at C5),
    // but a hoover lives an octave or two lower: a fixed cut tuned at C5 takes 10 dB off its C3. Keys, pads and Reese
    // basses (phrases from C1 / C3) get no mud cut at all.
    double mudCutoffCap (Role role)
    {
        int lowest = 127;
        for (const auto& n : offline::phraseFor (role).notes)
            lowest = std::min (lowest, n.note);
        return 440.0 * std::pow (2.0, (lowest - 69) / 12.0) / 1.5;
    }

    // A sound playing the sample layer: the offline render has no sample, so it cannot be judged here.
    bool usesSample (const Patch& p) { return p[P::SmpLevel] > 0.001f; }

    // The output stage's high-pass (2nd-order Butterworth; off at 20 Hz), as a power response.
    double outHpPower (double hz, double cutoff)
    {
        if (cutoff <= 21.0) return 1.0;
        const double x = std::pow (hz / cutoff, 4.0);
        return x / (1.0 + x);
    }

    // Mud once the output high-pass moves from one cutoff to another: it sits after everything but the level and
    // limiter, so the measured spectrum predicts it.
    float predictedMud (const Analysis& a, double fromHz, double toHz)
    {
        double all = 0.0, band = 0.0;
        for (size_t k = 1; k < a.power.size(); ++k)
        {
            const double hz = (double) k * a.binHz;
            if (hz < 20.0) continue;
            const double p = a.power[k] * outHpPower (hz, toHz) / std::max (1.0e-12, outHpPower (hz, fromHz));
            all += p;
            if (hz >= 200.0 && hz < 400.0) band += p;
        }
        return all > 1.0e-20 ? (float) powDb (band / all) : -100.0f;
    }

    bool lowPassLike (const Patch& p)
    {
        switch ((FilterType) p.choice (P::FltType))
        {
            case FilterType::LP12: case FilterType::LP24: case FilterType::BP: case FilterType::Ladder:
            case FilterType::Diode: case FilterType::Scream:
                return true;
            case FilterType::HP: case FilterType::Notch: case FilterType::Formant: case FilterType::Comb:
                break;
        }
        return false;
    }
}

//==============================================================================
const char* name (Guard g)
{
    switch (g)
    {
        case Guard::Silence:    return "silence";
        case Guard::Clip:       return "clip";
        case Guard::Mud:        return "mud";
        case Guard::Piercing:   return "piercing";
        case Guard::Transient:  return "transient";
        case Guard::KickAttack: return "kick_attack";
        case Guard::SubMono:    return "sub_mono";
        case Guard::Count:      break;
    }
    return "";
}

RenderSpec testSpec (Role role, double sampleRate)
{
    // GEN-07: the melodic categories play the segments of the A1 reference clip (References/reference_clip.mid, 120 BPM),
    // so the thresholds tuned on the reference library's renders of that clip apply as measured: bass C2 (MIDI 36) for a
    // beat; leads and plucks C4 (60) for a beat; pads, keys and stabs the C-minor triad C3-Eb3-G3 (48 51 55) for two beats;
    // each with the 2 s the clip leaves before its next note. Drums and bells keep their own short notes.
    RenderSpec s;
    s.sampleRate = sampleRate;
    constexpr float velocity = 100.0f / 127.0f;
    constexpr double start = 0.01;
    std::vector<int> notes;
    double length = 0.5, after = 2.0;                    // the note, and the time from its start to the clip's next note
    const auto category = categoryOf (role);
    if (role == Role::Stab)
    {
        length = 1.0;
        notes = { 48, 51, 55 };
    }
    else switch (category)
    {
        case Category::Drums:  length = 0.1; after = 0.9; notes = { role == Role::Kick ? 36 : role == Role::HiHat ? 72 : 48 }; break;
        case Category::Basses: notes = { 36 }; break;
        case Category::Pads:   length = 1.0; notes = { 48, 51, 55 }; break;
        case Category::Keys:   length = 1.0; notes = { 48, 51, 55 }; break;
        case Category::Synths: notes = { 60 }; break;
        case Category::Plucks: notes = { 60 }; break;
        case Category::Bells:  length = 0.3; after = 1.1; notes = { 84 }; break;
    }
    for (int n : notes)
        s.notes.push_back ({ start, length, n, velocity });
    s.seconds = start + after;
    return s;
}

Measures measure (const juce::AudioBuffer<float>& audio, const RenderSpec& spec)
{
    return analyse (audio, spec).m;
}

uint32_t applicable (Role role, const SoundIntent& in, Character character)
{
    uint32_t bits = bit (Guard::Silence) | bit (Guard::Clip) | bit (Guard::SubMono);
    if (role == Role::Stab || role == Role::Reese)        // GEN-07: see the thresholds above
        bits |= bit (Guard::Mud);

    // Piercing: generator_rules' tags warm, dark, sub, lofi, deep, underwater, soft - the parser turns them into a low
    // Brightness (dark 0.15, underwater 0.05, deep 0.3, warm 0.35, soft 0.4), Warmth, the LoFi genre or Vintage, the 808
    // role - and the darker variation B. Hats are bright by nature (their centroid sits above 6.5 kHz however dark).
    const auto dim = [&in] (Dim d) { return in.dimWeight[(size_t) d] >= 0.3f ? in.dim[(size_t) d] : 0.5f; };
    const bool darkWords = dim (Dim::Brightness) <= 0.4f || dim (Dim::Warmth) >= 0.7f || dim (Dim::Vintage) >= 0.7f
                        || (in.hasGenreEvidence && in.topGenre() == Genre::LoFi) || role == Role::Sub808;
    if ((darkWords || character == Character::Darker) && role != Role::HiHat)
        bits |= bit (Guard::Piercing);

    if (role == Role::Snare || role == Role::Clap || role == Role::HiHat || role == Role::Perc || role == Role::Pluck)
        bits |= bit (Guard::Transient);
    if (role == Role::Kick || role == Role::Sub808)
        bits |= bit (Guard::KickAttack);
    return bits;
}

uint32_t failing (const Measures& m, Role role, uint32_t applies)
{
    if (! m.finite)
        return applies & kRejects;
    uint32_t bits = 0;
    if (m.noteRmsDb < kSilenceDb) bits |= bit (Guard::Silence);
    if (m.mudDb > mudLimit (role)) bits |= bit (Guard::Mud);
    if (m.centroidHz > kPiercingHz) bits |= bit (Guard::Piercing);
    if (attackMs (m) > attackLimitMs (role)) bits |= bit (Guard::Transient);
    if (m.timeToPeakMs > kKickPeakMs) bits |= bit (Guard::KickAttack);
    if (m.sideLowDb > kSideLowDb) bits |= bit (Guard::SubMono);
    return bits & applies;
}

Outcome run (GeneratedPatch& g, uint32_t locks, const std::atomic<bool>* cancel)
{
    Outcome out;
    g.guardsFailing = 0;
    g.guardPeakDb = std::numeric_limits<float>::quiet_NaN();
    g.features.fill (std::numeric_limits<float>::quiet_NaN());
    auto may = [locks] (P id) { return ! generator::isLocked (id, locks); };
    auto cancelled = [cancel] { return cancel != nullptr && cancel->load (std::memory_order_relaxed); };

    // generator_rules' sub-mono action: Mono bass on in every generated patch (the archetypes do it; an FX lock keeps the
    // user's choice).
    if (may (P::OutMonoBass))
        on (g.patch, P::OutMonoBass);
    if (usesSample (g.patch) || cancelled())
        return out;                                      // not checked (nothing applies, nothing rejected)

    out.applicable = applicable (g.role, g.intent, g.character);
    auto notes = testSpec (g.role);
    notes.cancel = cancel;

    // Measured at Patch Level 0 dB (limitPeak() relies on it); the sound keeps its own level.
    Patch p = g.patch;
    p[P::PatchLevel] = 0.0f;
    auto current = analyse (offline::render (p, notes), notes);
    ++out.renders;
    if (cancelled())
        return out;                                      // a cut-off render reads as silence: not a verdict
    out.before = current.m;
    out.failedBefore = failing (current.m, g.role, out.applicable);
    uint32_t fails = out.failedBefore;

    // A fix is kept only when it clears its guard, fails nothing that passed and takes no other failing guard further
    // out: a step that does not get there leaves the sound as it was (the guard is reported as still failing).
    auto keeps = [&] (const Patch& trial, Guard guard)
    {
        if (cancelled()) return false;
        auto a = analyse (offline::render (trial, notes), notes);
        ++out.renders;
        const auto f = failing (a.m, g.role, out.applicable);
        if ((f & (kRejects | bit (guard))) != 0 || (f & ~fails) != 0 || cancelled())
            return false;
        for (int k = 0; k < kNumGuards; ++k)
            if ((f & bit ((Guard) k)) != 0 && excess ((Guard) k, a.m, g.role) > excess ((Guard) k, current.m, g.role) + 0.5f)
                return false;
        p = trial;
        fails = f;
        current = std::move (a);
        return true;
    };
    auto failsNow = [&] (Guard guard) { return (fails & bit (guard)) != 0 && (fails & kRejects) == 0 && ! cancelled(); };
    // The attack is what is slow (the amp's, or the filter's where its envelope opens it): the attack fixes can help.
    auto slowAttack = [&] (float limit)
    {
        return (may (P::AmpA) && p[P::AmpA] > limit)
            || (may (P::FltA) && p[P::FltA] > limit && lowPassLike (p) && std::abs (p[P::FltEnvAmt]) > 0.05f);
    };

    // Sub mono (Mono bass is on unless locked off): a narrower image - half the unison spread, then none; on engine 1
    // also no width above 1 (engine 2's width adds side only above 120 Hz).
    if (failsNow (Guard::SubMono))
    {
        const bool engine1 = engineVersion (p) < 2;
        Patch trial = p;
        for (int step = 0; step < 2; ++step)
        {
            const Patch was = trial;
            if (engine1 && may (P::OutWidth)) set (trial, P::OutWidth, std::min (trial[P::OutWidth], 1.0f));
            for (auto id : { P::ASpread, P::BSpread })
                if (may (id)) set (trial, id, step == 0 ? trial[id] * 0.5f : 0.0f);
            if (trial.v == was.v || keeps (trial, Guard::SubMono)) break;
        }
    }

    // Kick attack: attack 0 and a click (+0.1 filter envelope, twice at most; kicks open their filter for ~20 ms). Tried
    // when the attack is what is slow: a fast-attack sound peaking late (a bass swelling through its compressor) is not
    // helped by it.
    if (failsNow (Guard::KickAttack) && slowAttack (spec (P::AmpA).min))
    {
        Patch trial = p;
        for (int step = 0; step < 2; ++step)
        {
            const Patch was = trial;
            if (step == 0)
                for (auto id : { P::AmpA, P::FltA })
                    if (may (id)) set (trial, id, spec (id).min);
            if (lowPassLike (trial) && may (P::FltEnvAmt))
                set (trial, P::FltEnvAmt, trial[P::FltEnvAmt] + 0.1f);
            if (trial.v == was.v || keeps (trial, Guard::KickAttack)) break;
        }
    }

    // Transient (an attack slower than the role's limit): attack at most 1.5 ms and a sharper filter envelope (+0.15, twice
    // at most).
    if (failsNow (Guard::Transient) && slowAttack (0.0015f))
    {
        Patch trial = p;
        for (int step = 0; step < 2; ++step)
        {
            const Patch was = trial;
            if (step == 0)
                for (auto id : { P::AmpA, P::FltA })
                    if (may (id)) set (trial, id, std::min (trial[id], 0.0015f));
            if (lowPassLike (trial) && may (P::FltEnvAmt))
                set (trial, P::FltEnvAmt, trial[P::FltEnvAmt] + 0.15f);
            if (trial.v == was.v || keeps (trial, Guard::Transient)) break;
        }
    }

    // Piercing: cutoff x0.8 per step (low-pass type filters: a comb's or formant's cutoff is its pitch or vowel), then the
    // output tilt 2 dB down on the highs (Tilt EQ: +-1 = +-6 dB), three steps at most.
    if (failsNow (Guard::Piercing))
    {
        Patch trial = p;
        for (int step = 0; step < 3; ++step)
        {
            if (step < 2 && lowPassLike (trial) && may (P::FltCutoff))
                set (trial, P::FltCutoff, trial[P::FltCutoff] * 0.8f);
            else if (may (P::OutTilt) && trial[P::OutTilt] > -0.99f)
                set (trial, P::OutTilt, trial[P::OutTilt] - 2.0f / 6.0f);
            else
                break;
            if (keeps (trial, Guard::Piercing)) break;
        }
    }

    // Mud: a high-pass from 150 Hz, x1.25 per step (three at most), never above a fifth under the role's own register
    // (mudCutoffCap). The output high-pass rather than generator_rules' Filter 2: it is the generator's low cut already
    // (Weight, snares), it comes after the effects (a reverb's build-up is mud too), and it is linear, so the measured
    // spectrum says which step clears the guard: steps that cannot cost no render. Last: the cut must not undo a fix above.
    if (failsNow (Guard::Mud) && may (P::OutHp))
    {
        const double from = p[P::OutHp], cap = mudCutoffCap (g.role);
        for (double cutoff = 150.0; cutoff < 150.0 * 1.25 * 1.25 * 1.01 && cutoff <= cap; cutoff *= 1.25)
        {
            if (cutoff <= from + 1.0 || predictedMud (current, from, cutoff) > mudLimit (g.role) - 0.25f)
                continue;
            Patch trial = p;
            set (trial, P::OutHp, (float) cutoff);
            if (keeps (trial, Guard::Mud)) break;
        }
    }

    out.after = current.m;
    out.failedAfter = fails;
    const float level = g.patch[P::PatchLevel];
    g.patch = p;
    g.patch[P::PatchLevel] = level;
    g.guardsFailing = fails;
    g.guardPeakDb = current.m.finite ? current.m.peakDb : std::numeric_limits<float>::quiet_NaN();
    g.guardPeakLevelDb = 0.0f;
    if (current.m.finite)
        g.features = { current.m.logOnset, std::log2 (std::max (20.0f, current.m.centroidHz)), current.m.flux, current.m.logDecay };
    return out;
}

float limitPeak (GeneratedPatch& g, const std::atomic<bool>* cancel)
{
    auto& patch = g.patch;
    const float before = patch[P::PatchLevel];
    if (usesSample (patch) || (g.guardsFailing & bit (Guard::Clip)) != 0)
        return 0.0f;                                     // not heard offline / broken (NaN): nothing to measure

    // Patch Level is a gain in the output stage, before its limiter (ceiling -0.26 dBFS) and soft clip (from -0.92
    // dBFS): a peak measured under the soft clip moves with the level exactly (GeneratedPatch::guardPeakAt).
    if (const float predicted = g.guardPeakAt (before); std::isfinite (predicted))
    {
        if (predicted > kPeakMaxDb)
            patch[P::PatchLevel] = spec (P::PatchLevel).clamp (before - (predicted - kPeakMaxDb) - 0.1f);
        if (g.guardPeakAt (patch[P::PatchLevel]) > kPeakMaxDb + 0.01f)
            g.guardsFailing |= bit (Guard::Clip);        // Patch Level at its minimum
        return before - patch[P::PatchLevel];
    }

    // Not measured, or measured at the soft clip (its true peak is unknown): render at the level it got, and again after
    // each step down (at most three). The last render's peak, taken under the soft clip, is kept with its level.
    auto notes = testSpec (g.role);
    notes.cancel = cancel;
    for (int step = 0;; ++step)
    {
        if (cancel != nullptr && cancel->load (std::memory_order_relaxed))
            break;
        const float peak = offline::peakDb (offline::render (patch, notes));
        if (! std::isfinite (peak) || (peak > kPeakMaxDb && step == 3))
        {
            g.guardsFailing |= bit (Guard::Clip);
            break;
        }
        if (peak <= kPeakMaxDb)
        {
            g.guardPeakDb = peak;
            g.guardPeakLevelDb = patch[P::PatchLevel];
            break;
        }
        patch[P::PatchLevel] = spec (P::PatchLevel).clamp (patch[P::PatchLevel] - (peak - kPeakMaxDb) - 0.5f);
    }
    return before - patch[P::PatchLevel];
}

} // namespace vf::guards
