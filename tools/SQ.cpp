// Sound-quality measurement harness (docs/SOUND_ENGINE_V2.md §1 targets, ticket SQ-01).
// Renders the engine offline (the plugin's own engine + effects, deterministic seeds) and measures it. One CSV line per
// test: test, sample_rate, value, target, pass, rule ("max": value <= target, "min": value >= target, "info": shown, not
// judged, because the §1 target needs a decision first; pass is "-"). A missed target is
// a measurement, not an error: the exit code is 0 unless the report can't be written (--strict: 1 on any miss).
//
// Usage: VibeForgeSQ [--out <file.csv>] [--only <test-name prefix>] [--strict] [--pro-doc <file.md>] [--seed N] [--replace-pack]
// Default output: sq_report.csv in the build folder (the one holding VibeForgeSQ_artefacts).
// The A1 gap harness (pro_* rows, about a minute) runs only on demand: --only pro. It writes pro_gap.csv and
// pro_gap.md next to the report (or --pro-doc) and the blind listening pack in ~/Music/VibeForge/Listening/A1.
// Listening packs (A1, GEN-07, --a2-pack, --a3-pack, --b3-pack; tools/ListeningOrder.h): a pack already on disk is kept
// unless --replace-pack; VF_LISTENING_DIR=<dir> writes them elsewhere; --seed N reproduces a pack's A / B order (its
// README names the seed; the default is the pack's name and today's date).
//
// Methods (the choices §1 leaves open, fixed so numbers stay comparable between runs):
// - Spectra: juce::dsp::FFT (vDSP / Accelerate on macOS). The general window is Hann.
// - Aliasing: a saw swept in 25-cent steps from 20 Hz to 20 kHz; 7-term Blackman-Harris (sidelobes < -180 dB) over
//   65536 points (131072 at 96 kHz, 0.7 Hz bins); everything outside +-10 bins of a harmonic counts. Reported for
//   20 Hz .. 18 kHz and, separately, 18 .. 20 kHz, where the mip rule lets aliases land by design (Wavetables.cpp).
// - Glide: a saw sliding two octaves on the engine's own pitch law, against an ideal band-limited saw on the same law;
//   the excess of the engine's 1/3-octave band steps over the ideal's (Hann, ~85 ms, 10 ms hop). §1's literal "band step"
//   cannot tell a perfect glide from a stepped one (a partial crossing a band edge moves several dB per 10 ms).
// - Filters: exact bilinear curve (catches bugs) and the analog prototype through a voice at 8 kHz (catches warping,
//   and later sees SQ-11's oversampling); an impulse enters the voice as its sample layer.
// - Clicks: 8th-order Butterworth high-pass at 5 kHz, peak re the RMS of one sustained note. Retriggers restart a
//   sounding voice (Mono); steals are measured in windows around each steal only.
// - RT60: Schroeder backward integration of the 1 kHz octave, line fit from -5 to -35 dB (-5 to -25 dB if short).
// - Mono safety: FFT band energy under 120 Hz of mid and side (1.5 Hz bins), each sound playing its role phrase.
// - The offline renderer runs in 64-sample sub-blocks like processBlock, so the host block size does not change a
//   render (PF-017 null test).

#include "../Source/ai/AiService.h"
#include "../Source/ai/Archetypes.h"
#include "../Source/ai/PatchEdit.h"
#include "../Source/ai/PatchGenerator.h"
#include "../Source/ai/PromptParser.h"
#include "../Source/analysis/SampleIO.h"
#include "../Source/dsp/Filter.h"
#include "../Source/dsp/SynthEngine.h"
#include "../Source/dsp/Wavetables.h"
#include "../Source/dsp/fx/FxChain.h"
#include "../Source/params/Macros.h"
#include "../Source/presets/LocalFolders.h"
#include "../Source/presets/PresetManager.h"
#include "../Source/theory/LaneSounds.h"
#include "../Source/render/Guards.h"
#include "../Source/render/OfflineRenderer.h"
#include "../Source/packs/Packs.h"
#include "../Source/ml/NoteTranscriber.h"
#include "../Source/ml/ClapJudge.h"
#include "../Source/ml/ModelHost.h"
#include "../Source/ai/PromptMatch.h"
#include <mach/mach.h>
#include "../Source/analysis/LoopAnalysis.h"
#include "ListeningOrder.h"
#include "ProMetrics.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>
#include <juce_events/juce_events.h>
#include <complex>
#include <cstring>
#include <limits>
#include <map>
#include <random>

namespace
{
using namespace vf;
using namespace vf::edit;

constexpr double kRates[] { 44100.0, 48000.0, 96000.0 };
constexpr double kPi = juce::MathConstants<double>::pi;
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

//==============================================================================
// Report
struct Row
{
    juce::String test;
    double sampleRate = 0.0, value = 0.0, target = 0.0;
    bool lowerIsBetter = true;
    bool info = false;                 // shown for context, not a target (a spec decision is pending)
    bool pass() const { return info || (std::isfinite (value) && (lowerIsBetter ? value <= target : value >= target)); }
};

struct Report
{
    std::vector<Row> rows;
    juce::String only;

    bool wants (const juce::String& group) const { return only.isEmpty() || group.startsWith (only) || only.startsWith (group); }

    void add (const juce::String& test, double sr, double value, double target, bool lowerIsBetter = true)
    {
        if (only.isNotEmpty() && ! test.startsWith (only))
            return;
        rows.push_back ({ test, sr, value, target, lowerIsBetter });
        print (rows.back());
    }

    // A row that is reported but not judged: the §1 target needs a decision first (the reason is printed).
    void info (const juce::String& test, double sr, double value, double target)
    {
        if (only.isNotEmpty() && ! test.startsWith (only))
            return;
        rows.push_back ({ test, sr, value, target, true, true });
        print (rows.back());
    }

    static void print (const Row& r)
    {
        std::printf ("  %-44s %5.1f kHz %11.3f  (%s %g)  %s\n", r.test.toRawUTF8(), r.sampleRate / 1000.0, r.value,
                     r.lowerIsBetter ? "<=" : ">=", r.target, r.info ? "info" : (r.pass() ? "pass" : "MISS"));
        std::fflush (stdout);
    }

    bool write (const juce::File& file) const
    {
        juce::String csv ("test,sample_rate,value,target,pass,rule\n");
        for (const auto& r : rows)
            csv << r.test << "," << juce::String ((int) r.sampleRate) << ","
                << (std::isfinite (r.value) ? juce::String (r.value, 3) : juce::String ("nan")) << ","
                << juce::String (r.target, 3) << "," << (r.info ? "-" : (r.pass() ? "1" : "0")) << ","
                << (r.info ? "info" : (r.lowerIsBetter ? "max" : "min")) << "\n";
        return file.getParentDirectory().createDirectory() && file.replaceWithText (csv);
    }
};

//==============================================================================
// Analysis helpers
juce::dsp::FFT& fftFor (int size)
{
    static std::map<int, std::unique_ptr<juce::dsp::FFT>> cache;
    auto& f = cache[size];
    if (f == nullptr)
        f = std::make_unique<juce::dsp::FFT> ((int) std::lround (std::log2 ((double) size)));
    return *f;
}

std::vector<float> hannWindow (int n)
{
    std::vector<float> w ((size_t) n);
    for (int i = 0; i < n; ++i)
        w[(size_t) i] = (float) (0.5 - 0.5 * std::cos (2.0 * kPi * i / n));
    return w;
}

// 7-term Blackman-Harris: sidelobes below -180 dB, main lobe +-7 bins.
std::vector<float> blackmanHarris7 (int n)
{
    static constexpr double a[] { 0.27105140069342, 0.43329793923448, 0.21812299954311, 0.06592544638803,
                                  0.01081174209837, 0.00077658482522, 0.00001388721735 };
    std::vector<float> w ((size_t) n);
    for (int i = 0; i < n; ++i)
    {
        double v = 0.0;
        for (int k = 0; k < 7; ++k)
            v += (k % 2 == 0 ? 1.0 : -1.0) * a[k] * std::cos (2.0 * kPi * k * i / n);
        w[(size_t) i] = (float) v;
    }
    return w;
}

const std::vector<float>& rectWindow (int n)
{
    static std::map<int, std::vector<float>> cache;
    auto& w = cache[n];
    if (w.empty()) w.assign ((size_t) n, 1.0f);
    return w;
}

// Power per bin (0 .. n/2) of a windowed frame.
std::vector<double> powerSpectrum (const float* x, int n, const std::vector<float>& window)
{
    std::vector<float> buf ((size_t) (2 * n), 0.0f);
    for (int i = 0; i < n; ++i)
        buf[(size_t) i] = x[i] * window[(size_t) i];
    fftFor (n).performRealOnlyForwardTransform (buf.data(), true);
    std::vector<double> p ((size_t) (n / 2 + 1));
    for (int k = 0; k <= n / 2; ++k)
    {
        const double re = buf[(size_t) (2 * k)], im = buf[(size_t) (2 * k + 1)];
        p[(size_t) k] = re * re + im * im;
    }
    return p;
}

std::vector<float> mono (const juce::AudioBuffer<float>& b)
{
    std::vector<float> m ((size_t) b.getNumSamples());
    for (int i = 0; i < b.getNumSamples(); ++i)
        m[(size_t) i] = b.getNumChannels() > 1 ? 0.5f * (b.getSample (0, i) + b.getSample (1, i)) : b.getSample (0, i);
    return m;
}

double rms (const float* x, int n)
{
    double s = 0.0;
    for (int i = 0; i < n; ++i) s += (double) x[i] * x[i];
    return n > 0 ? std::sqrt (s / n) : 0.0;
}

double db (double ratio) { return 20.0 * std::log10 (std::max (ratio, 1.0e-15)); }
double powDb (double ratio) { return 10.0 * std::log10 (std::max (ratio, 1.0e-30)); }

using Sections = juce::ReferenceCountedArray<juce::dsp::IIR::Coefficients<float>>;

// Runs x through a cascade of IIR sections (Butterworth designs from juce::dsp::FilterDesign).
std::vector<float> filtered (const std::vector<float>& x, const Sections& sections)
{
    std::vector<float> y = x;
    for (auto* c : sections)
    {
        juce::dsp::IIR::Filter<float> f (c);
        f.reset();
        for (auto& s : y) s = f.processSample (s);
    }
    return y;
}

// RT60 from an impulse response: Schroeder backward integration, line fit over -5..-35 dB (or -5..-25 dB).
double rt60 (const std::vector<float>& ir, double sr)
{
    std::vector<double> edc (ir.size());
    double acc = 0.0;
    for (size_t i = ir.size(); i-- > 0;)
    {
        acc += (double) ir[i] * ir[i];
        edc[i] = acc;
    }
    if (acc <= 0.0) return kNaN;
    auto fit = [&] (double hi, double lo)
    {
        double sx = 0.0, sy = 0.0, sxx = 0.0, sxy = 0.0;
        int n = 0;
        for (size_t i = 0; i < edc.size(); ++i)
        {
            const double d = powDb (edc[i] / acc);
            if (d > hi) continue;
            if (d < lo) break;
            const double t = (double) i / sr;
            sx += t; sy += d; sxx += t * t; sxy += t * d; ++n;
        }
        if (n < 32) return kNaN;
        const double slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);
        return slope < 0.0 ? -60.0 / slope : kNaN;
    };
    const double t30 = fit (-5.0, -35.0);
    return std::isfinite (t30) ? t30 : fit (-5.0, -25.0);
}

//==============================================================================
// Patches and renders
Patch fxOff (Patch p)
{
    for (auto id : { P::DrvOn, P::SqOn, P::MfxOn, P::GfxOn, P::DlyOn, P::RevOn, P::PumpOn })
        off (p, id);
    return p;
}

// One oscillator, filter wide open, no modulation or effects: only the voice's own signal is left.
Patch plainVoice (float position, int unison = 1)
{
    Patch p = fxOff (Patch::defaults());
    set (p, P::ATable, (float) archetypes::Analog);
    set (p, P::APos, position);
    set (p, P::AUnison, (float) unison);
    off (p, P::BOn);
    set (p, P::SubLevel, 0.0f);
    set (p, P::NoiseLevel, 0.0f);
    set (p, P::FltType, (float) FilterType::LP12);
    set (p, P::FltCutoff, 20000.0f);
    set (p, P::FltRes, 0.0f);
    set (p, P::FltEnvAmt, 0.0f);
    set (p, P::FltDrive, 0.0f);
    set (p, P::FltKeytrack, 0.0f);
    set (p, P::OscPhase, 0.0f);          // Reset: deterministic phases
    set (p, P::AmpA, 0.0005f);
    set (p, P::AmpS, 1.0f);
    set (p, P::AmpR, 0.05f);
    set (p, P::PatchLevel, -12.0f);      // far from any output saturation
    p.clampAll();
    return p;
}

juce::AudioBuffer<float> renderNotes (const Patch& p, double sr, double seconds, std::vector<RenderNote> notes,
                                      float pitchSemis = 0.0f, const SampleData* sample = nullptr)
{
    RenderSpec spec;
    spec.sampleRate = sr;
    spec.seconds = seconds;
    spec.notes = std::move (notes);
    if (std::abs (pitchSemis) < 1.0e-6f)
        return offline::render (p, spec, sample);
    return offline::render (p, spec, [pitchSemis] (float, Patch&, float& pitch) { pitch = pitchSemis; }, sample);
}

double midiHz (double note) { return 440.0 * std::pow (2.0, (note - 69.0) / 12.0); }

// Runs a patch's effects alone on a stereo buffer (the voice is left out); effects that are on start fully on.
void runFx (const Patch& p, juce::AudioBuffer<float>& b, double sr)
{
    Patch eff;
    applyMacros (p, eff);
    FxChain fx;
    fx.prepare (sr, 512);
    fx.settle (eff);
    Transport tr;
    tr.sampleRate = sr;
    tr.playing = true;
    for (int pos = 0; pos < b.getNumSamples(); pos += 512)
    {
        tr.ppqAtStart = pos / tr.samplesPerBeat();
        fx.process (b.getWritePointer (0, pos), b.getWritePointer (1, pos), std::min (512, b.getNumSamples() - pos), eff, tr);
    }
}

//==============================================================================
// §1 Aliasing (SQ-02): a saw swept in 25-cent steps; the strongest component that is not a harmonic, re the
// fundamental, below 18 kHz and in 18 .. 20 kHz.
void aliasing (Report& report)
{
    if (! report.wants ("alias_saw")) return;
    const Patch saw = plainVoice (archetypes::pos::saw);
    for (double sr : kRates)
    {
        const int n = sr > 50000.0 ? 131072 : 65536;
        const auto window = blackmanHarris7 (n);
        const double binHz = sr / n;
        constexpr int guard = 10;
        struct Worst { double level = -300.0, note = 0.0, hz = 0.0; } low, high;
        for (int step = 0; step <= 4 * 119; ++step)                 // MIDI 16 (20.6 Hz) .. 135 (19.9 kHz)
        {
            const int note = 16 + step / 4;
            const float cents = (float) (step % 4) * 0.25f;
            const double f0 = midiHz (note + cents);
            const double start = 0.5;                                // past the start-up transient
            const auto audio = mono (renderNotes (saw, sr, start + (double) n / sr + 0.01, { { 0.0, 10.0, note, 0.8f } }, cents));
            const auto p = powerSpectrum (audio.data() + (int) (start * sr), n, window);
            const int k0 = (int) std::lround (f0 / binHz);
            double fund = 0.0;
            for (int k = std::max (1, k0 - 3); k <= std::min ((int) p.size() - 1, k0 + 3); ++k)
                fund = std::max (fund, p[(size_t) k]);
            for (int k = (int) (20.0 / binHz) + 1; k < (int) p.size() && k * binHz <= 20000.0; ++k)
            {
                const double f = k * binHz;
                const double h = std::round (f / f0);
                if (h >= 1.0 && std::abs (f - h * f0) <= guard * binHz)
                    continue;                                        // a harmonic (or its window main lobe)
                const double level = powDb (p[(size_t) k] / std::max (fund, 1.0e-30));
                auto& w = f < 18000.0 ? low : high;
                if (level > w.level) w = { level, note + cents, f };
            }
        }
        report.add ("alias_saw_worst_db", sr, low.level, -80.0);
        std::printf ("    MIDI %.2f (%.0f Hz): %.0f Hz\n", low.note, midiHz (low.note), low.hz);
        report.info ("alias_saw_18k_20k_worst_db", sr, high.level, -80.0);
        std::printf ("    MIDI %.2f (%.0f Hz): %.0f Hz - info: the mip rule allows aliases above 18 kHz (spec decision)\n", high.note, midiHz (high.note), high.hz);
    }
}

//==============================================================================
// SQ-02 item 4: FM and hard sync make partials no table can band-limit. Both patches are periodic at the note's
// frequency (FM: a sine modulator an octave up; sync: the slave a fifth up, reset by the master), so anything that is
// not a harmonic of it is an alias. Semitone steps C1 .. C8; the strongest non-harmonic component below 18 kHz, re the
// strongest component. Info: §1 sets its -80 dB target for the plain saw only.
void aliasingFmSync (Report& report)
{
    if (! report.wants ("alias_fm") && ! report.wants ("alias_sync")) return;
    Patch fm = plainVoice (archetypes::pos::sine);
    set (fm, P::FmAmount, 0.6f);
    set (fm, P::BTable, (float) archetypes::Analog);
    set (fm, P::BPos, archetypes::pos::sine);
    set (fm, P::BOct, 1.0f);
    Patch sync = plainVoice (archetypes::pos::saw);
    off (sync, P::AOn);
    on (sync, P::BOn);
    on (sync, P::BSync);
    set (sync, P::BLevel, 0.8f);
    set (sync, P::BTable, (float) archetypes::Analog);
    set (sync, P::BPos, archetypes::pos::saw);
    set (sync, P::BSemi, 7.0f);
    for (const auto& [name, patch] : { std::pair<const char*, Patch> { "alias_fm_worst_db", fm }, { "alias_sync_worst_db", sync } })
    {
        if (! report.wants (juce::String (name).upToLastOccurrenceOf ("_worst", false, false))) continue;
        for (double sr : kRates)
        {
            const int n = sr > 50000.0 ? 32768 : 16384;
            const auto window = blackmanHarris7 (n);
            const double binHz = sr / n;
            constexpr int guard = 6;
            double worst = -300.0, worstNote = 0.0, worstHz = 0.0;
            for (int note = 24; note <= 108; ++note)
            {
                const double f0 = midiHz (note);
                const double start = 0.3;
                const auto audio = mono (renderNotes (patch, sr, start + (double) n / sr + 0.01, { { 0.0, 10.0, note, 0.8f } }));
                const auto p = powerSpectrum (audio.data() + (int) (start * sr), n, window);
                const double top = *std::max_element (p.begin(), p.end());
                for (int k = (int) (20.0 / binHz) + 1; k < (int) p.size() && k * binHz <= 18000.0; ++k)
                {
                    const double f = k * binHz;
                    const double h = std::round (f / f0);
                    if (h >= 1.0 && std::abs (f - h * f0) <= guard * binHz)
                        continue;
                    if (const double level = powDb (p[(size_t) k] / std::max (top, 1.0e-30)); level > worst)
                    {
                        worst = level;
                        worstNote = note;
                        worstHz = f;
                    }
                }
            }
            report.info (name, sr, worst, -80.0);
            std::printf ("    MIDI %.0f (%.0f Hz): %.0f Hz\n", worstNote, midiHz (worstNote), worstHz);
        }
    }
}

//==============================================================================
// §1 Glide smoothness (SQ-02): a saw sliding two octaves (C2 -> C4, 0.5 s glide = the engine's 125 ms exponential
// in semitones) against an ideal band-limited saw on the same pitch law. Value: the largest excess of the engine's
// 1/3-octave band step (10 ms hop) over the ideal's; a mip switch shows as a step the ideal does not make.
void glide (Report& report)
{
    if (! report.wants ("glide")) return;
    Patch p = plainVoice (archetypes::pos::saw);
    voice (p, VoiceMode::Legato, 0.5f);
    const double tau = 0.5 * 0.25, t0 = 0.8, from = 36.0, to = 60.0;
    for (double sr : kRates)
    {
        const double seconds = 1.6;
        const auto engine = mono (renderNotes (p, sr, seconds, { { 0.0, seconds, 36, 0.9f }, { t0, seconds - t0, 60, 0.9f } }));

        // Ideal saw: sum of harmonics below 0.45 fs, faded out towards 0.49 fs so none switches on or off abruptly.
        std::vector<float> ideal (engine.size());
        double phase = 0.0;
        for (size_t i = 0; i < ideal.size(); ++i)
        {
            const double t = (double) i / sr;
            const double pitch = t < t0 ? from : to + (from - to) * std::exp (-(t - t0) / tau);
            const double f0 = midiHz (pitch);
            phase = std::fmod (phase + f0 / sr, 1.0);
            const double c = std::cos (2.0 * kPi * phase), s1 = std::sin (2.0 * kPi * phase);
            double sPrev = 0.0, sCur = s1, sum = 0.0;
            for (int h = 1; h * f0 < 0.49 * sr; ++h)
            {
                const double fh = h * f0;
                const double taper = fh < 0.45 * sr ? 1.0 : 0.5 + 0.5 * std::cos (kPi * (fh - 0.45 * sr) / (0.04 * sr));
                sum += sCur / h * taper;
                const double next = 2.0 * c * sCur - sPrev;        // sin ((h + 1) x) by recurrence
                sPrev = sCur;
                sCur = next;
            }
            ideal[i] = (float) (0.2 * sum);
        }

        // ~85 ms windows: every harmonic of C2 (65 Hz) gets its own bins. Shorter windows hold under three periods,
        // and a band's level then swings several dB with the window position even on a steady note.
        const int n = sr > 50000.0 ? 8192 : 4096, hop = (int) std::lround (0.01 * sr);
        const auto window = hannWindow (n);
        const double binHz = sr / n;
        std::vector<std::pair<int, int>> bands;       // 1/3-octave bands with at least two bins, up to 16 kHz
        for (int b = -16; b <= 12; ++b)
        {
            const double fc = 1000.0 * std::pow (2.0, b / 3.0);
            if (fc > std::min (16000.0, 0.4 * sr)) break;
            const int lo = (int) std::ceil (fc * std::pow (2.0, -1.0 / 6.0) / binHz);
            const int hi = (int) std::floor (fc * std::pow (2.0, 1.0 / 6.0) / binHz);
            if (hi > lo) bands.push_back ({ lo, hi });
        }
        auto levels = [&] (const std::vector<float>& x, int start)
        {
            const auto pw = powerSpectrum (x.data() + start, n, window);
            std::vector<double> e;
            for (auto [lo, hi] : bands)
            {
                double s = 0.0;
                for (int k = lo; k <= hi; ++k) s += pw[(size_t) k];
                e.push_back (s);
            }
            const double loudest = *std::max_element (e.begin(), e.end());
            for (auto& v : e) v = v > loudest * 1.0e-5 ? powDb (v) : kNaN;   // 50 dB down: below the analysis floor
            return e;
        };
        // Engine minus ideal per band and frame. A mip switch is instant, but the window smears it over its whole
        // length, so the step is read across one window (not one hop). Only bands from 8 kHz up: mip switches remove
        // the top harmonics there, and lower bands carry the glide's own timing noise (the noise floor is ~0.2 dB).
        std::vector<std::vector<double>> diff;
        for (int start = (int) ((t0 - 0.1) * sr); start + n < (int) ((t0 + 0.8) * sr); start += hop)
        {
            const auto e = levels (engine, start), id = levels (ideal, start);
            std::vector<double> d (bands.size());
            for (size_t b = 0; b < bands.size(); ++b) d[b] = e[b] - id[b];
            diff.push_back (std::move (d));
        }
        const size_t span = (size_t) std::ceil ((double) n / hop) + 1;
        double worst = 0.0, worstAt = 0.0, worstBand = 0.0;
        for (size_t f = span; f < diff.size(); ++f)
            for (size_t b = 0; b < bands.size(); ++b)
            {
                const double hz = 0.5 * (bands[b].first + bands[b].second) * binHz;
                const double step = std::abs (diff[f][b] - diff[f - span][b]);
                if (hz >= 8000.0 && std::isfinite (step) && step > worst)
                {
                    worst = step;
                    worstAt = t0 - 0.1 + ((double) f * hop + n / 2) / sr;
                    worstBand = hz;
                }
            }
        report.add ("glide_saw_step_excess_db", sr, worst, 1.5);
        std::printf ("    %.0f Hz band around %.2f s (the glide starts at %.2f s)\n", worstBand, worstAt, t0);
    }
}

//==============================================================================
// §1 Filters (SQ-04): the exact bilinear curve and the analog prototype, stability, audio-rate cutoff.
// x = f / fc for the analog prototype; x = tan (pi f / fs) / tan (pi fc / fs) for the code's bilinear (TPT) design.
double filterCurve (FilterType t, double x)
{
    using C = std::complex<double>;
    auto svf = [x] (double k) { return C (1.0 - x * x, k * x); };
    const C onePole = 1.0 / C (1.0, x);
    switch (t)
    {
        case FilterType::LP12:   return std::abs (1.0 / svf (2.0));
        case FilterType::Scream: return std::abs (1.0 / svf (2.0));
        case FilterType::LP24:   return std::abs (1.0 / svf (1.848) / svf (0.765));
        case FilterType::HP:     return std::abs (C (x * x, 0.0) / svf (2.0));
        case FilterType::BP:     return std::abs (C (0.0, 2.0 * x) / svf (2.0));
        case FilterType::Notch:  return std::abs (C (1.0 - x * x, 0.0) / svf (2.0));
        case FilterType::Ladder: return std::abs (std::pow (onePole, 4));
        case FilterType::Diode:  return std::abs (0.55 * std::pow (onePole, 3) + 0.45 * std::pow (onePole, 4));
        case FilterType::Formant: case FilterType::Comb: break;
    }
    return 0.0;
}

bool linearModel (FilterType t) { return t != FilterType::Formant && t != FilterType::Comb; }

// Max |measured - curve| in dB over the band where the curve is above floorDb, after removing the level offset in the
// passband (curve above -3 dB). power: impulse-response spectrum, bins 0..n/2.
double curveError (const std::vector<double>& power, int n, double sr, double scale, const std::function<double (double)>& curve,
                   double floorDb = -40.0, double maxHz = 20000.0)
{
    std::vector<std::pair<double, double>> pts;      // (measured dB, curve dB)
    const double floorGain = std::pow (10.0, floorDb / 20.0);
    for (int k = 1; k < n / 2; ++k)
    {
        const double hz = k * sr / n;
        if (hz < 20.0 || hz > std::min (maxHz, 0.45 * sr)) continue;
        const double want = curve (hz);
        if (want < floorGain) continue;
        pts.push_back ({ db (std::sqrt (power[(size_t) k]) / scale), db (want) });
    }
    // Level offset from the curve's top 3 dB inside the range (a high-pass at 8 kHz never reaches -3 dB by 12 kHz).
    double top = -300.0;
    for (auto [m, c] : pts) top = std::max (top, c);
    double offset = 0.0;
    int count = 0;
    for (auto [m, c] : pts) if (c > top - 3.0) { offset += m - c; ++count; }
    offset = count > 0 ? offset / count : 0.0;
    double err = 0.0;
    for (auto [m, c] : pts) err = std::max (err, std::abs (m - c - offset));
    return err;
}

void filters (Report& report)
{
    if (! report.wants ("filter")) return;
    const auto& names = choices::filterTypes();
    for (double sr : kRates)
    {
        for (int ti = 0; ti < names.size(); ++ti)
        {
            const auto type = (FilterType) ti;
            const juce::String key = names[ti].toLowerCase().removeCharacters (" ");
            VoiceFilter f;
            f.prepare (sr);

            // The code's bilinear design at 1 kHz, zero resonance (a tiny impulse keeps every saturator linear).
            if (linearModel (type))
            {
                const int n = 16384;
                const double fc = 1000.0, amp = 1.0e-3;
                std::vector<float> l ((size_t) n, 0.0f), r ((size_t) n, 0.0f);
                l[0] = (float) amp;
                f.setup (type, (float) fc, 0.0f, 0.0f);
                f.process (l.data(), r.data(), n);
                const double g = std::tan (kPi * fc / sr);
                const double err = curveError (powerSpectrum (l.data(), n, rectWindow (n)), n, sr, amp,
                                               [&] (double hz) { return filterCurve (type, std::tan (kPi * hz / sr) / g); });
                report.add ("filter_bilinear_err_db_" + key, sr, err, 0.5);
            }

            // Maximum resonance and full drive: a loud 110 Hz saw burst (100 ms), then silence. Bounded; the two
            // ladders should ring on (self-oscillate).
            {
                f.reset();
                const int n = (int) (2.0 * sr), burst = (int) (0.1 * sr);
                std::vector<float> l ((size_t) n, 0.0f), r ((size_t) n, 0.0f);
                for (int i = 0; i < burst; ++i)
                    l[(size_t) i] = r[(size_t) i] = (float) (0.9 * (2.0 * std::fmod (110.0 * i / sr, 1.0) - 1.0));
                f.setup (type, 1000.0f, 1.0f, 1.0f);
                for (int pos = 0; pos < n; pos += 64)
                    f.process (l.data() + pos, r.data() + pos, std::min (64, n - pos));
                double peak = 0.0;
                bool finite = true;
                for (float v : l) { finite = finite && std::isfinite (v); peak = std::max (peak, (double) std::abs (v)); }
                report.add ("filter_maxres_peak_" + key, sr, finite ? peak : kNaN, 4.0);
                if (type == FilterType::Ladder || type == FilterType::Diode)
                {
                    const int tail = (int) (0.5 * sr);
                    report.add ("filter_selfosc_level_db_" + key, sr, db (rms (l.data() + n - tail, tail)), -40.0, false);
                }
            }

            // Audio-rate cutoff modulation at maximum resonance (+-4 octaves at 800 Hz, new coefficients every
            // sample), white noise at 0.5: finite and bounded.
            {
                f.reset();
                const int n = (int) (0.5 * sr);
                std::mt19937 rng (7);
                std::uniform_real_distribution<float> u (-0.5f, 0.5f);
                double peak = 0.0;
                bool finite = true;
                for (int i = 0; i < n; ++i)
                {
                    float l = u (rng), r = u (rng);
                    const double fc = 1000.0 * std::pow (2.0, 4.0 * std::sin (2.0 * kPi * 800.0 * i / sr));
                    f.setup (type, (float) fc, 1.0f, 0.0f);
                    f.process (&l, &r, 1);
                    finite = finite && std::isfinite (l) && std::isfinite (r);
                    peak = std::max ({ peak, (double) std::abs (l), (double) std::abs (r) });
                }
                report.add ("filter_audiomod_peak_" + key, sr, finite ? peak : kNaN, 4.0);
            }
        }

        // SQ-04: bass kept at high resonance (a 50 Hz sine through a 1 kHz cutoff at resonance 0.9, re resonance 0;
        // engine 3 and engine 2 for the ladder), and the cost of each model (ns per stereo sample, cutoff set every 64
        // samples as the voice does, a saw in).
        if (sr == 48000.0)
        {
            auto level = [sr] (FilterType type, float resonance, int engine)
            {
                VoiceFilter f;
                f.prepare (sr);
                const int n = (int) (0.5 * sr);
                std::vector<float> l ((size_t) n), r ((size_t) n);
                for (int i = 0; i < n; ++i) l[(size_t) i] = r[(size_t) i] = (float) (0.1 * std::sin (2.0 * kPi * 50.0 * i / sr));
                for (int pos = 0; pos < n; pos += 64)
                {
                    f.setup (type, 1000.0f, resonance, 0.0f, engine);
                    f.process (l.data() + pos, r.data() + pos, std::min (64, n - pos));
                }
                return rms (l.data() + n / 2, n / 2);
            };
            for (auto type : { FilterType::Ladder, FilterType::Diode, FilterType::LP24, FilterType::LP12 })
            {
                const juce::String key = names[(int) type].toLowerCase().removeCharacters (" ");
                report.info ("filter_bass_res90_db_" + key, sr, db (level (type, 0.9f, 3) / level (type, 0.0f, 3)), 0.0);
                if (type == FilterType::Ladder)
                    report.info ("filter_bass_res90_db_ladder_engine2", sr, db (level (type, 0.9f, 2) / level (type, 0.0f, 2)), 0.0);
            }
            for (int ti = 0; ti < names.size(); ++ti)
            {
                const auto type = (FilterType) ti;
                VoiceFilter f;
                f.prepare (sr);
                const int n = (int) sr;
                std::vector<float> l ((size_t) n), r ((size_t) n);
                for (int i = 0; i < n; ++i) l[(size_t) i] = r[(size_t) i] = (float) (0.5 * (2.0 * std::fmod (110.0 * i / sr, 1.0) - 1.0));
                const auto t0 = juce::Time::getHighResolutionTicks();
                for (int pos = 0; pos < n; pos += 64)
                {
                    f.setup (type, 800.0f + 400.0f * (float) ((pos / 64) % 8), 0.5f, 0.2f);
                    f.process (l.data() + pos, r.data() + pos, 64);
                }
                const double ns = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0) * 1.0e9 / n;
                report.info ("filter_cpu_ns_per_sample_" + names[ti].toLowerCase().removeCharacters (" "), sr, ns, 0.0);
            }
        }

        // SQ-11: a quality mode changes aliasing, not level. Each model run at 1x, 2x and 4x the rate (its own
        // behaviour at each rate, no resampling), a 110 Hz saw at a 1.5 kHz cutoff, drive 0.3, resonance 0.3 / 0.65 /
        // 0.9: the largest level difference against 2x (Standard).
        if (sr == 44100.0)
        {
            auto level = [] (FilterType type, double rate, float resonance)
            {
                VoiceFilter f;
                f.prepare (rate);
                const int n = (int) rate;
                std::vector<float> l ((size_t) n), r ((size_t) n);
                for (int i = 0; i < n; ++i) l[(size_t) i] = r[(size_t) i] = (float) (0.5 * (2.0 * std::fmod (110.0 * i / rate, 1.0) - 1.0));
                for (int pos = 0; pos < n; pos += 64)
                {
                    f.setup (type, 1500.0f, resonance, 0.3f);
                    f.process (l.data() + pos, r.data() + pos, std::min (64, n - pos));
                }
                return db (rms (l.data() + n / 2, n / 2));
            };
            for (int ti = 0; ti < names.size(); ++ti)
            {
                double worst = 0.0;
                for (float res : { 0.3f, 0.65f, 0.9f })
                {
                    const double standard = level ((FilterType) ti, 2.0 * sr, res);
                    worst = std::max ({ worst, std::abs (level ((FilterType) ti, sr, res) - standard), std::abs (level ((FilterType) ti, 4.0 * sr, res) - standard) });
                }
                report.info ("filter_rate_level_diff_db_" + names[ti].toLowerCase().removeCharacters (" "), sr, worst, 0.5);
            }
        }

        // The analog prototype at 8 kHz, measured through a voice: an impulse (at sample 512, after the layer's
        // gain ramp) played as the sample layer at its root note, through the voice filter.
        {
            constexpr int len = 16384, at = 512;
            juce::AudioBuffer<float> imp (1, len + at + 64);
            imp.clear();
            imp.setSample (0, at, 0.01f);
            const auto sample = sampleio::fromBuffer (std::move (imp), sr, "impulse");
            for (int ti = 0; ti < names.size(); ++ti)
            {
                const auto type = (FilterType) ti;
                if (! linearModel (type)) continue;
                Patch p = plainVoice (archetypes::pos::sine);
                off (p, P::AOn);
                set (p, P::SmpLevel, 1.0f);
                set (p, P::SmpRoute, 0.0f);              // through the filter and amp
                set (p, P::SmpRoot, 60.0f);
                set (p, P::FltType, (float) type);
                set (p, P::FltCutoff, 8000.0f);
                set (p, P::PatchLevel, 0.0f);
                p.clampAll();
                const auto out = mono (renderNotes (p, sr, (double) (len + at + 1024) / sr, { { 0.0, 5.0, 60, 0.8f } }, 0.0f, sample.get()));
                // Passband and transition only (curve above -24 dB, up to 1.5 x cutoff): further up, bilinear warping
                // near Nyquist differs by tens of dB that nobody hears, and no practical oversampling closes it.
                const double err = curveError (powerSpectrum (out.data() + at, len, rectWindow (len)), len, sr, 1.0,
                                               [&] (double hz) { return filterCurve (type, hz / 8000.0); }, -24.0, 12000.0);
                report.add ("filter_analog8k_err_db_" + names[ti].toLowerCase().removeCharacters (" "), sr, err, 0.5);
                // The same at HQ (4x, SQ-11): what is left at Standard is the bilinear warping at 2x.
                set (p, P::Quality, 2.0f);
                const auto hq = mono (renderNotes (p, sr, (double) (len + at + 1024) / sr, { { 0.0, 5.0, 60, 0.8f } }, 0.0f, sample.get()));
                report.info ("filter_analog8k_hq_err_db_" + names[ti].toLowerCase().removeCharacters (" "), sr,
                             curveError (powerSpectrum (hq.data() + at, len, rectWindow (len)), len, sr, 1.0,
                                         [&] (double hz) { return filterCurve (type, hz / 8000.0); }, -24.0, 12000.0), 0.5);
            }
        }
    }
}

//==============================================================================
// §1 Clicks (SQ-05) on a pure sine, so everything above 5 kHz is click; peak of the 5 kHz high-pass re the RMS of one
// sustained note. Retrigger: 32 re-strikes of a sounding voice (Mono, no glide), 30 ms into its release. Steal: 16 held
// notes, then 32 more, each stealing a voice; only the 12 ms around each steal counts (not the first 16 onsets), and the
// new notes start slowly enough that their own onset is not counted as the steal's.
void clicks (Report& report)
{
    if (! report.wants ("click")) return;
    Patch p = plainVoice (archetypes::pos::sine);
    set (p, P::AmpA, 0.005f);
    set (p, P::AmpD, 0.1f);
    set (p, P::AmpR, 0.1f);
    for (double sr : kRates)
    {
        const auto hp = juce::dsp::FilterDesign<float>::designIIRHighpassHighOrderButterworthMethod (5000.0f, sr, 8);
        const auto ref = mono (renderNotes (p, sr, 1.0, { { 0.0, 1.0, 60, 0.6f } }));
        const double noteRms = rms (ref.data() + (int) (0.3 * sr), (int) (0.5 * sr));
        auto clickDb = [&] (const Patch& patch, std::vector<RenderNote> notes, double seconds, const std::vector<double>& windows)
        {
            const auto y = filtered (mono (renderNotes (patch, sr, seconds, std::move (notes))), hp);
            double peak = 0.0;
            for (size_t i = 0; i < y.size(); ++i)
            {
                const double t = (double) i / sr;
                bool inside = windows.empty();
                for (double w : windows) inside = inside || (t >= w - 0.002 && t < w + 0.010);
                if (inside) peak = std::max (peak, (double) std::abs (y[i]));
            }
            return db (peak / noteRms);
        };

        Patch monoVoice = p;
        voice (monoVoice, VoiceMode::Mono, 0.0f);
        std::vector<RenderNote> retrig;
        for (int i = 0; i < 32; ++i) retrig.push_back ({ 0.1 + i * 0.08, 0.05, 60, 0.6f });
        report.add ("click_retrigger_db", sr, clickDb (monoVoice, retrig, 0.1 + 32 * 0.08 + 0.3, {}), -60.0);

        std::vector<RenderNote> steal;
        std::vector<double> steals;
        const double end = 0.3 + 32 * 0.05 + 0.2;
        for (int i = 0; i < SynthEngine::kMaxVoices; ++i) steal.push_back ({ 0.05, end - 0.05, 36 + i, 0.6f });
        for (int i = 0; i < 32; ++i)
        {
            const double t = 0.3 + i * 0.05;
            steal.push_back ({ t, end - t, 36 + SynthEngine::kMaxVoices + i, 0.6f });
            steals.push_back (t);
        }
        // The steal's own click: the new notes (in the same windows) get a 20 ms attack, which keeps their onset
        // 80 dB down. With 5 ms, a fresh note's RC onset reads -56 .. -63 dB on its own, steal or not (SQ-05: fresh
        // onsets are left alone, their transient is the sound).
        Patch slow = p;
        set (slow, P::AmpA, 0.02f);
        report.add ("click_steal_db", sr, clickDb (slow, steal, end + 0.3, steals), -60.0);
    }
}

//==============================================================================
// SQ-03: 7-voice unison saw (phase Reset, default detune): RMS of the first 10 ms against the 10 s mean (the unison
// beats for seconds, so any short "steady" window moves the result by several dB).
void unisonStart (Report& report)
{
    if (! report.wants ("unison")) return;
    // SQ-03's Reset phase mode (golden-ratio offsets); the Global setting with Osc Phase Reset still starts all seven
    // voices at 0 (the behaviour before), reported as info.
    Patch p = plainVoice (archetypes::pos::saw, 7);
    set (p, P::APhase, 1.0f);
    for (double sr : kRates)
    {
        const auto y = mono (renderNotes (p, sr, 10.0, { { 0.0, 10.0, 48, 0.8f } }));
        const double first = rms (y.data(), (int) (0.01 * sr)), steady = rms (y.data() + (int) (0.5 * sr), (int) (9.4 * sr));
        report.add ("unison7_detune20_start_rms_diff_db", sr, std::abs (db (first / steady)), 3.0);
        std::printf ("    first 10 ms %+.1f dB re the 10 s mean\n", db (first / steady));
        Patch zero = p;
        set (zero, P::APhase, 0.0f);                      // Global, Osc Phase Reset: all voices at 0
        const auto z = mono (renderNotes (zero, sr, 10.0, { { 0.0, 10.0, 48, 0.8f } }));
        report.info ("unison7_zero_phase_start_rms_diff_db", sr,
                     std::abs (db (rms (z.data(), (int) (0.01 * sr)) / rms (z.data() + (int) (0.5 * sr), (int) (9.4 * sr)))), 3.0);
    }
}

//==============================================================================
// §1 Mono safety (SQ-06): side energy under 120 Hz re mid, each sound playing its own role phrase. Factory = the first
// variation of each factory prompt at the library's seed; generated = all four variations. Sounds with less than 1 %
// of their energy under 120 Hz have no audible bass and pass; the count is over all sounds, so the denominator is fixed.
void monoSafety (Report& report)
{
    if (! report.wants ("mono")) return;
    const double sr = 48000.0;
    constexpr int n = 32768;                          // 1.5 Hz bins: a filter skirt would let 130 Hz+ content in
    const auto window = blackmanHarris7 (n);
    // Full frames at half-frame hops, the last one flush with the end of the render. A frame running past the end would
    // be zero-padded mid-window: the hard edge (a reverb tail still ringing when the render stops) splatters broadband
    // energy into the low bins and reads as side bass. A render shorter than a frame is centred, so its edges sit in the
    // window's skirts (a 0.6 s kick fills 88 % of the frame: its edges are 6 % in, where the window is small).
    auto lowEnergy = [&] (const std::vector<float>& x, double& total)
    {
        double low = 0.0;
        total = 0.0;
        std::vector<size_t> starts;
        if (x.size() <= (size_t) n)
            starts.push_back (0);
        else
        {
            for (size_t start = 0; start + (size_t) n < x.size(); start += n / 2)
                starts.push_back (start);
            starts.push_back (x.size() - (size_t) n);
        }
        std::vector<float> frame ((size_t) n);
        for (const size_t start : starts)
        {
            std::fill (frame.begin(), frame.end(), 0.0f);
            const size_t count = std::min ((size_t) n, x.size() - start);
            std::copy_n (x.begin() + (std::ptrdiff_t) start, count, frame.begin() + (std::ptrdiff_t) (((size_t) n - count) / 2));
            const auto pw = powerSpectrum (frame.data(), n, window);
            for (size_t k = 1; k < pw.size(); ++k)
            {
                total += pw[k];
                if ((double) k * sr / n < 120.0) low += pw[k];
            }
        }
        return low;
    };
    auto sideDb = [&] (const Patch& patch, Role role)
    {
        const auto audio = offline::render (patch, offline::phraseFor (role, sr));
        std::vector<float> mid ((size_t) audio.getNumSamples()), side ((size_t) audio.getNumSamples());
        for (int i = 0; i < audio.getNumSamples(); ++i)
        {
            mid[(size_t) i] = 0.5f * (audio.getSample (0, i) + audio.getSample (1, i));
            side[(size_t) i] = 0.5f * (audio.getSample (0, i) - audio.getSample (1, i));
        }
        double midTotal = 0.0, sideTotal = 0.0;
        const double midLow = lowEnergy (mid, midTotal), sideLow = lowEnergy (side, sideTotal);
        if (midLow < midTotal * 0.01) return kNaN;
        return powDb (sideLow / midLow);
    };

    double worstFactory = -300.0, worstAll = -300.0;
    juce::String worstFactoryName, worstAllName;
    int missed = 0, withBass = 0, total = 0;
    std::array<int, 4> missedBy {}, bassBy {};                  // per variation A-D (GEN-03 characters)
    uint32_t seed = 1000;                              // the factory library's seeds (presets::ensureFactoryPresets)
    for (const auto& entry : presets::factoryPrompts())
    {
        GenerateOptions options;
        options.seed = ++seed;
        auto variants = generator::generate (prompt::parse (entry.first, false), options);
        for (size_t v = 0; v < variants.size(); ++v)
        {
            ++total;
            // Loudness-matched like every generated sound in the plugin (AiService) and the factory library: an
            // unmatched loud drone would drive the output limiter, which never happens in use.
            offline::matchLoudness (variants[v].patch, variants[v].role);
            const double d = sideDb (variants[v].patch, variants[v].role);
            if (! std::isfinite (d)) continue;
            ++withBass;
            if (v < 4) ++bassBy[v];
            if (d > -40.0) { ++missed; if (v < 4) ++missedBy[v]; }
            const auto name = entry.first + " " + variants[v].label;
            if (v == 0 && d > worstFactory) { worstFactory = d; worstFactoryName = name; }
            if (d > worstAll) { worstAll = d; worstAllName = name; }
        }
    }
    report.add ("mono_side120_factory_worst_db", sr, worstFactory, -40.0);
    std::printf ("    %s\n", worstFactoryName.toRawUTF8());
    report.add ("mono_side120_generated_worst_db", sr, worstAll, -40.0);
    std::printf ("    %s\n", worstAllName.toRawUTF8());
    report.add ("mono_side120_generated_misses", sr, missed, 0.0);
    std::printf ("    %d of %d sounds miss (%d have audible bass); by variation A %d/%d, B %d/%d, C %d/%d, D %d/%d\n", missed, total, withBass,
                 missedBy[0], bassBy[0], missedBy[1], bassBy[1], missedBy[2], bassBy[2], missedBy[3], bassBy[3]);

    // The price of a steep side high-pass: panned content between ~150 and 400 Hz turns in the image (the mid is left
    // alone so kicks and 808s keep their shape). Engine 2 filters the voice bus before the effects, so this only
    // concerns dry voice panning (unison spread, pan modulation); engine 1 filters after the effects. Through the
    // whole chain with Mono bass on, level reaching the right channel re the left: a hard-left dry sine, and the
    // first echo of a hard-left 262 Hz burst through a ping-pong delay (it belongs on the left). Info rows.
    auto chainImage = [&] (int engine, double hz, bool echo)
    {
        auto p = Patch::defaults();
        p[P::DrvOn] = 0; p[P::SqOn] = 0; p[P::MfxOn] = 0; p[P::GfxOn] = 0; p[P::RevOn] = 0; p[P::PumpOn] = 0; p[P::DlyOn] = 0;
        if (echo) { p[P::DlyOn] = 1; p[P::DlyMix] = 1.0f; p[P::DlyFeedback] = 0.5f; p[P::DlyPingPong] = 1; p[P::DlyDiv] = 7; p[P::DlyTone] = 1.0f; }
        p[P::OutMonoBass] = 1.0f;
        p[P::MasterGain] = 0.0f;
        p[P::EngineVersion] = (float) engine;
        FxChain fx;
        fx.prepare (sr, 64);
        fx.settle (p);
        Transport t;
        t.sampleRate = sr;
        t.bpm = 120.0;
        t.playing = true;
        std::vector<float> l (64), r (64);
        double el = 0.0, er = 0.0;
        const int burst = (int) (0.2 * sr), echoAt = (int) (0.5 * sr);
        for (int pos = 0; pos < (int) sr; pos += 64)
        {
            for (int i = 0; i < 64; ++i)
            {
                const int k = pos + i;
                const double env = echo ? (k < burst ? std::sin (juce::MathConstants<double>::pi * k / burst) : 0.0) : 1.0;
                l[(size_t) i] = (float) (0.25 * env * std::sin (2.0 * juce::MathConstants<double>::pi * hz * k / sr));
                r[(size_t) i] = 0.0f;
            }
            fx.process (l.data(), r.data(), 64, p, t);
            for (int i = 0; i < 64; ++i)
            {
                const int k = pos + i;
                if (echo ? (k >= echoAt && k < echoAt + burst) : k >= (int) sr / 2)
                {
                    el += (double) l[(size_t) i] * l[(size_t) i];
                    er += (double) r[(size_t) i] * r[(size_t) i];
                }
            }
        }
        return powDb (std::max (er, 1.0e-30) / std::max (el, 1.0e-30));
    };
    for (int engine : { 1, 2 })
    {
        for (double hz : { 250.0, 1000.0 })
            report.info ("mono_bass_image_leak_e" + juce::String (engine) + "_" + juce::String ((int) hz) + "hz_db", sr, chainImage (engine, hz, false), -20.0);
        report.info ("pingpong_echo_wrong_side_e" + juce::String (engine) + "_262hz_db", sr, std::max (-150.0, chainImage (engine, 262.0, true)), -40.0);
    }
}

//==============================================================================
// §1 Reverb (SQ-08): RT60 of the wet impulse response in the 1 kHz octave against the displayed decay (every type at
// 2.5 s, Hall at 1, 2.5 and 5 s). Room scales the decay by 0.6 on purpose (Reverb.h), so it misses by design.
void reverb (Report& report)
{
    if (! report.wants ("reverb")) return;
    const double sr = 48000.0;
    const auto& types = spec (P::RevType).choices;
    auto band = juce::dsp::FilterDesign<float>::designIIRHighpassHighOrderButterworthMethod (707.0f, sr, 4);
    band.addArray (juce::dsp::FilterDesign<float>::designIIRLowpassHighOrderButterworthMethod (1414.0f, sr, 4));
    struct Case { int type; double decay; float size = -1.0f; float damp = -1.0f; juce::String suffix; };
    std::vector<Case> cases { { 0, 1.0 }, { 0, 5.0 } };
    for (int t = 0; t < types.size(); ++t) cases.push_back ({ t, 2.5 });
    for (int t = 1; t < types.size(); ++t)                       // SQ-08: every type at a short and a long decay too
        for (double d : { 1.0, 5.0 }) cases.push_back ({ t, d });
    // Review 2026-10-13 I1: the extremes - the smallest and largest Size at 10 s, full Damping, and 20 s.
    for (int t = 0; t < types.size(); ++t)
    {
        cases.push_back ({ t, 10.0, 0.0f, -1.0f, "_size0" });
        cases.push_back ({ t, 10.0, 1.0f, -1.0f, "_size1" });
        cases.push_back ({ t, 2.5, -1.0f, 1.0f, "_damp1" });
        cases.push_back ({ t, 20.0 });
    }
    for (const auto& c : cases)
    {
        Patch p = fxOff (Patch::defaults());
        on (p, P::RevOn);
        set (p, P::RevType, (float) c.type);
        set (p, P::RevMix, 1.0f);
        set (p, P::RevDecay, (float) c.decay);
        set (p, P::RevPredelay, 0.0f);
        if (c.size >= 0.0f) set (p, P::RevSize, c.size);
        if (c.damp >= 0.0f) set (p, P::RevDamp, c.damp);
        juce::AudioBuffer<float> b (2, (int) ((c.decay * 1.6 + 0.5) * sr));
        b.clear();
        b.setSample (0, 0, 0.5f);
        b.setSample (1, 0, 0.5f);
        runFx (p, b, sr);
        const auto ir = mono (b);
        const double measured = rt60 (filtered (ir, band), sr), broadband = rt60 (ir, sr);
        // Shimmer at its extremes (Size 0, 20 s) is info: its octave-up path moves the tail's energy out of any one band
        // each pass, so no band holds the decay shown there.
        const juce::String row = "reverb_rt60_err_pct_" + types[c.type].toLowerCase() + "_" + juce::String (c.decay, 1) + "s" + c.suffix;
        const double err = std::abs (measured - c.decay) / c.decay * 100.0;
        if (types[c.type] == "Shimmer" && (c.suffix == "_size0" || c.decay > 10.0))
            report.info (row, sr, err, 15.0);
        else
            report.add (row, sr, err, 15.0);
        std::printf ("    RT60 %.2f s at 1 kHz (%.2f s broadband) for %.1f s (%s%s)\n", measured, broadband, c.decay,
                     types[c.type].toRawUTF8(), c.suffix.toRawUTF8());
    }
}

//==============================================================================
// SQ-07: Squash at depth 0 against Squash off (§1: -100 dB), against its own crossover sum (what depth 0 is meant to
// be: the Linkwitz-Riley split, phase and all), and the crossover sum's magnitude against flat.
void squash (Report& report)
{
    if (! report.wants ("squash")) return;
    const double sr = 48000.0;
    const int n = (int) (2.0 * sr);
    std::mt19937 rng (3);
    std::uniform_real_distribution<float> u (-1.0f, 1.0f);
    std::vector<float> src ((size_t) n);
    for (int i = 0; i < n; ++i)
        src[(size_t) i] = 0.25f * (0.4f * u (rng) + 0.6f * (float) (std::sin (2.0 * kPi * 110.0 * i / sr) * (0.5 + 0.5 * std::sin (2.0 * kPi * 2.0 * i / sr))));
    auto run = [&] (bool squashOn, const std::vector<float>& input)
    {
        Patch p = fxOff (Patch::defaults());
        set (p, P::SqOn, squashOn ? 1.0f : 0.0f);
        set (p, P::SqDepth, 0.0f);
        juce::AudioBuffer<float> b (2, (int) input.size());
        for (int ch = 0; ch < 2; ++ch) b.copyFrom (ch, 0, input.data(), (int) input.size());
        runFx (p, b, sr);
        return mono (b);
    };
    // Squash's own split (Squash.h): 2 x Butterworth at 120 Hz, the rest split again at 2.5 kHz, bands summed.
    auto crossoverSum = [&] (const std::vector<float>& x)
    {
        Svf lowLp[2], lowHp[2], highLp[2], highHp[2];
        const float gLow = prewarp (120.0f, sr), gHigh = prewarp (2500.0f, sr);
        for (int s = 0; s < 2; ++s)
        {
            lowLp[s].set (gLow, 1.41421356f); lowHp[s].set (gLow, 1.41421356f);
            highLp[s].set (gHigh, 1.41421356f); highHp[s].set (gHigh, 1.41421356f);
        }
        std::vector<float> y (x.size());
        for (size_t i = 0; i < x.size(); ++i)
        {
            const float lo = lowLp[1].tick (lowLp[0].tick (x[i]).lp).lp;
            const float rest = lowHp[1].tick (lowHp[0].tick (x[i]).hp).hp;
            const float mid = highLp[1].tick (highLp[0].tick (rest).lp).lp;
            const float high = highHp[1].tick (highHp[0].tick (rest).hp).hp;
            y[i] = lo + mid + high;
        }
        return y;
    };
    auto nullDb = [] (const std::vector<float>& a, const std::vector<float>& b)
    {
        double diff = 0.0, peak = 0.0;
        for (size_t i = 0; i < a.size(); ++i)
        {
            diff = std::max (diff, (double) std::abs (a[i] - b[i]));
            peak = std::max (peak, (double) std::abs (b[i]));
        }
        return db (diff / peak);
    };
    const auto depth0 = run (true, src);
    report.info ("squash_depth0_null_db", sr, nullDb (depth0, run (false, src)), -100.0);
    std::printf ("    info: against Squash off only the crossover's phase keeps this from nulling; the next row is the real check\n");
    report.add ("squash_depth0_vs_crossover_db", sr, nullDb (depth0, run (false, crossoverSum (src))), -100.0);

    // Magnitude of the crossover sum against flat, 20 Hz .. 20 kHz.
    constexpr int len = 32768;
    std::vector<float> imp ((size_t) len, 0.0f);
    imp[0] = 1.0f;
    const auto pw = powerSpectrum (crossoverSum (imp).data(), len, rectWindow (len));
    double dev = 0.0;
    for (int k = 1; k < len / 2; ++k)
    {
        const double hz = k * sr / len;
        if (hz >= 20.0 && hz <= 20000.0) dev = std::max (dev, std::abs (powDb (pw[(size_t) k])));
    }
    report.add ("squash_xover_flat_db", sr, dev, 0.1);

    // SQ-07. Moved split points (300 Hz / 5 kHz): Squash at depth 0 against Squash off, both through the chain, as a
    // magnitude ratio - the crossover sum stays flat wherever the splits are.
    {
        auto impulseThrough = [&] (bool on)
        {
            Patch p = fxOff (Patch::defaults());
            set (p, P::SqOn, on ? 1.0f : 0.0f);
            set (p, P::SqDepth, 0.0f);
            set (p, P::SqSplitLow, 300.0f);
            set (p, P::SqSplitHigh, 5000.0f);
            juce::AudioBuffer<float> b (2, len);
            b.clear();
            b.setSample (0, 0, 1.0f);
            b.setSample (1, 0, 1.0f);
            runFx (p, b, sr);
            return mono (b);
        };
        const auto withSq = impulseThrough (true), without = impulseThrough (false);
        const auto pa = powerSpectrum (withSq.data(), len, rectWindow (len)), pb = powerSpectrum (without.data(), len, rectWindow (len));
        double worst = 0.0;
        for (int k = 1; k < len / 2; ++k)
        {
            const double hz = k * sr / len;
            if (hz >= 20.0 && hz <= 20000.0 && pb[(size_t) k] > 1.0e-12) worst = std::max (worst, std::abs (powDb (pa[(size_t) k] / pb[(size_t) k])));
        }
        report.add ("squash_xover_moved_flat_db", sr, worst, 0.1);
    }

    // SQ-07. Switching Squash on (0.5 s) and off (1.0 s) under a held 110 Hz bass: the 2 kHz high-passed output around
    // each switch (a jump between the input and the crossover's all-pass would show here) against the input's own.
    {
        const int total = (int) (1.5 * sr);
        juce::AudioBuffer<float> b (2, total);
        for (int i = 0; i < total; ++i)
            for (int ch = 0; ch < 2; ++ch)
                b.setSample (ch, i, 0.5f * (float) std::sin (2.0 * kPi * 110.0 * i / sr));
        Patch p = fxOff (Patch::defaults());
        set (p, P::SqDepth, 0.6f);
        Patch eff;
        FxChain fx;
        fx.prepare (sr, 512);
        Transport tr;
        tr.sampleRate = sr;
        tr.playing = true;
        for (int pos = 0; pos < total; pos += 512)
        {
            set (p, P::SqOn, pos >= (int) (0.5 * sr) && pos < (int) (1.0 * sr) ? 1.0f : 0.0f);
            applyMacros (p, eff);
            tr.ppqAtStart = pos / tr.samplesPerBeat();
            fx.process (b.getWritePointer (0, pos), b.getWritePointer (1, pos), std::min (512, total - pos), eff, tr);
        }
        auto hp = mono (b);
        Svf h[2];
        for (auto& f : h) f.set (prewarp (2000.0f, sr), 1.41421356f);
        double peakOn = 0.0, peakOff = 0.0;
        for (size_t i = 0; i < hp.size(); ++i)
        {
            const float y = h[1].tick (h[0].tick (hp[i]).hp).hp;
            const double t = (double) i / sr;
            if (t > 0.45 && t < 0.6) peakOn = std::max (peakOn, (double) std::abs (y));
            if (t > 0.95 && t < 1.1) peakOff = std::max (peakOff, (double) std::abs (y));
        }
        report.add ("squash_switch_on_click_dbfs", sr, db (peakOn), -60.0);
        report.add ("squash_switch_off_click_dbfs", sr, db (peakOff), -60.0);
    }

    // SQ-07. Auto gain: a bass that swells and fades plus noise, Squash at full depth; the loudness that comes out
    // (the last second) against what went in. Without auto gain for reference (info).
    {
        auto loudness = [&] (bool squashOn, bool autoGain)
        {
            Patch p = fxOff (Patch::defaults());
            set (p, P::SqOn, squashOn ? 1.0f : 0.0f);
            set (p, P::SqDepth, 1.0f);
            set (p, P::SqAutoGain, autoGain ? 1.0f : 0.0f);
            juce::AudioBuffer<float> b (2, n);
            for (int ch = 0; ch < 2; ++ch) b.copyFrom (ch, 0, src.data(), n);
            runFx (p, b, sr);
            const auto out = mono (b);
            const int from = n - (int) sr;
            return rms (out.data() + from, (int) sr);
        };
        const double off = loudness (false, false);                 // the rest of the chain (output gain) alike
        auto loudnessDiff = [&] (bool autoGain) { return db (loudness (true, autoGain) / off); };
        report.add ("squash_auto_gain_loudness_db", sr, std::abs (loudnessDiff (true)), 1.0);
        report.info ("squash_fixed_gain_loudness_db", sr, loudnessDiff (false), 0.0);
    }

    // SQ-07. Per-band amount: a quiet 60 Hz tone (the low band lifts it) keeps its level with Low at 0; the High
    // amount does not touch it.
    {
        auto level = [&] (bool squashOn, float low, float high)
        {
            Patch p = fxOff (Patch::defaults());
            set (p, P::SqOn, squashOn ? 1.0f : 0.0f);
            set (p, P::SqDepth, 1.0f);
            set (p, P::SqLow, low);
            set (p, P::SqHigh, high);
            juce::AudioBuffer<float> b (2, n);
            for (int i = 0; i < n; ++i)
                for (int ch = 0; ch < 2; ++ch)
                    b.setSample (ch, i, 0.005f * (float) std::sin (2.0 * kPi * 60.0 * i / sr));   // -46 dBFS: below the upward threshold
            runFx (p, b, sr);
            const auto out = mono (b);
            return rms (out.data() + n / 2, n / 2);
        };
        const double ref = level (false, 1.0f, 1.0f);
        const double lifted = db (level (true, 1.0f, 1.0f) / ref), lowOff = db (level (true, 0.0f, 1.0f) / ref),
                     highOff = db (level (true, 1.0f, 0.0f) / ref);
        report.add ("squash_band_low0_change_db", sr, std::abs (lowOff - 3.0), 0.1);     // only the fixed +3 dB is left
        report.add ("squash_band_high0_low_change_db", sr, std::abs (highOff - lifted), 0.1);
        std::printf ("    60 Hz tone at -46 dBFS: %+.1f dB with Low 1, %+.1f dB with Low 0\n", lifted, lowOff);
    }
}

//==============================================================================
// SQ-10: the transient layer and GEN-04's transient guard. The generated plucks and stabs (factory prompts, A-D) after
// their guards, then with the layer on (Click, 20 ms, level 0.8): how many still fail.
void transientLayer (Report& report)
{
    if (! report.wants ("transient")) return;
    const double sr = 48000.0;
    int sounds = 0, failOff = 0, failOn = 0;
    std::vector<float> dryOff, dryOn;
    uint32_t seed = 5000;
    const auto bit = guards::bit (guards::Guard::Transient);
    for (const auto& entry : presets::factoryPrompts())
    {
        GenerateOptions options;
        options.seed = ++seed;
        for (auto& g : generator::generate (prompt::parse (entry.first, false), options))
        {
            if (g.role != Role::Pluck && g.role != Role::Stab) continue;
            guards::run (g, 0);
            const auto spec = guards::testSpec (g.role, sr);
            // The guard as it applies to this sound (GEN-07: the attack time, plucks only - stabs are not judged on it).
            const uint32_t mask = bit & guards::applicable (g.role, g.intent, g.character);
            auto fails = [&] (const Patch& p) { return (guards::failing (guards::measure (offline::render (p, spec), spec), g.role, mask) & bit) != 0; };
            Patch layered = g.patch;
            set (layered, P::TrOn, 1.0f);
            set (layered, P::TrType, (float) (int) TransientLayer::Type::Click);
            set (layered, P::TrLength, 20.0f);
            set (layered, P::TrLevel, 0.8f);
            ++sounds;
            const bool off = fails (g.patch), on = fails (layered);
            failOff += off ? 1 : 0;
            failOn += on ? 1 : 0;
            // The share without the time-based effects (their tails are most of what fails), with and without the layer.
            auto share = [&] (const Patch& p) { return guards::measure (offline::render (p, spec), spec).transientShare; };
            Patch dry = g.patch, dryLayered = layered;
            for (auto id : { P::RevOn, P::DlyOn, P::GfxOn }) { set (dry, id, 0.0f); set (dryLayered, id, 0.0f); }
            dryOff.push_back (share (dry));
            dryOn.push_back (share (dryLayered));
        }
    }
    std::printf ("    %d plucks and stabs: %d fail the transient guard, %d with the layer on (the guard's 0.6 share is GEN-07's to tune)\n",
                 sounds, failOff, failOn);
    report.info ("transient_guard_plucks_stabs_fail_off", sr, failOff, 0.0);
    report.add ("transient_guard_plucks_stabs_fail_on", sr, failOn, 0.0);
    auto median = [] (std::vector<float> v) { std::sort (v.begin(), v.end()); return v.empty() ? 0.0 : (double) v[v.size() / 2]; };
    report.info ("transient_share_dry_median_off", sr, median (dryOff), 0.6);
    report.info ("transient_share_dry_median_on", sr, median (dryOn), 0.6);
}

//==============================================================================
// GEN-07: tuning run. The reference library (References/<localfolders::kReferenceLibrary>/manifest.json "use_these": 5 per
// role, rendered from the A1 reference clip) and our factory sounds (every factory prompt's 4 variations after their guards, rendered with the
// guards' own spec - the same clip segments) through the same guard measures. Writes gen07_tuning.csv next to the report
// and counts the failures under the old and the GEN-07 thresholds (set from these numbers in Guards.cpp).
namespace
{
    // The reference library's renders (LocalFolders.h): measurement only, never in the repo.
    juce::File referenceLibraryDir()
    {
        return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Music/VibeForge/References")
                   .getChildFile (localfolders::kReferenceLibrary);
    }

    juce::String referenceRole (Role r)
    {
        switch (r)
        {
            case Role::Bass: case Role::Sub808: case Role::Reese: case Role::AcidBass: case Role::Growl: case Role::Rumble:
            case Role::LogDrum: case Role::OrganBass: return "bass";
            case Role::Lead: case Role::SupersawLead: case Role::Hoover: case Role::Arp: case Role::VocalChop: return "lead";
            case Role::Pluck: return "pluck";
            case Role::Pad: case Role::Atmos: case Role::Drone: return "pad";
            case Role::Keys: return "keys";
            case Role::Stab: return "stab";
            case Role::Bell: case Role::Kick: case Role::Snare: case Role::Clap: case Role::HiHat: case Role::Perc: case Role::Count: break;
        }
        return {};
    }
    // The clip segment each reference role is measured on (start in the 28 s render, note length, notes).
    struct Segment { double start, length; std::vector<int> notes; };
    Segment segmentFor (const juce::String& role)
    {
        if (role == "bass") return { 0.0, 0.5, { 36 } };
        if (role == "lead" || role == "pluck") return { 8.0, 0.5, { 60 } };
        return { 12.0, 1.0, { 48, 51, 55 } };                     // pad, keys, stab
    }
}

void tuning (Report& report)
{
    if (! report.wants ("tuning")) return;
    const double sr = 48000.0;
    const auto refDir = referenceLibraryDir();
    const auto manifest = juce::JSON::parse (refDir.getChildFile ("manifest.json"));
    struct Row { juce::String source, role, name; guards::Measures m; };
    std::vector<Row> rows;
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    if (auto* use = manifest["use_these"].getDynamicObject())
        for (const auto& roleEntry : use->getProperties())
            if (auto* files = roleEntry.value.getDynamicObject())
                for (const auto& f : files->getProperties())
                {
                    const auto role = roleEntry.name.toString();
                    std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (refDir.getChildFile (f.name.toString())));
                    if (reader == nullptr) { std::printf ("    missing %s\n", f.name.toString().toRawUTF8()); continue; }
                    const auto seg = segmentFor (role);
                    const int from = (int) (seg.start * reader->sampleRate), n = (int) (2.0 * reader->sampleRate);
                    juce::AudioBuffer<float> b (2, n);
                    b.clear();
                    reader->read (&b, 0, n, from, true, reader->numChannels > 1);
                    RenderSpec spec;
                    spec.sampleRate = reader->sampleRate;
                    spec.seconds = 2.0;
                    for (int note : seg.notes) spec.notes.push_back ({ 0.0, seg.length, note, 100.0f / 127.0f });
                    rows.push_back ({ "ref", role, f.value.toString(), guards::measure (b, spec) });
                }
    const int refCount = (int) rows.size();
    uint32_t seed = 1000;
    for (const auto& entry : presets::factoryPrompts())
    {
        GenerateOptions options;
        options.seed = ++seed;
        for (auto& g : generator::generate (prompt::parse (entry.first, false), options))
        {
            const auto role = referenceRole (g.role);
            if (role.isEmpty()) continue;
            guards::run (g, 0);
            const auto spec = guards::testSpec (g.role, sr);
            rows.push_back ({ "ours", role, entry.first + " " + g.label, guards::measure (offline::render (g.patch, spec), spec) });
        }
    }

    // Per role: the reference range against ours (what GEN-07's thresholds in Guards.cpp were set from).
    std::printf ("    %-6s %26s %26s %22s\n", "role", "mud dB ref min/med/max", "attack ms ref min/med/max", "ours mud / attack med");
    for (const char* role : { "bass", "lead", "pluck", "pad", "keys", "stab" })
    {
        std::vector<float> mud, att, oursMud, oursAtt;
        for (const auto& r : rows)
            if (r.role == role)
            {
                (r.source == "ref" ? mud : oursMud).push_back (r.m.mudDb);
                (r.source == "ref" ? att : oursAtt).push_back (1000.0f * std::pow (10.0f, r.m.logAttack));
            }
        auto stats = [] (std::vector<float> v) { std::sort (v.begin(), v.end()); return v.empty() ? std::array<float, 3> { NAN, NAN, NAN } : std::array<float, 3> { v.front(), v[v.size() / 2], v.back() }; };
        const auto m = stats (mud), a = stats (att), om = stats (oursMud), oa = stats (oursAtt);
        std::printf ("    %-6s %8.1f %6.1f %6.1f     %8.1f %6.1f %6.1f     %8.1f / %.1f\n", role, m[0], m[1], m[2], a[0], a[1], a[2], om[1], oa[1]);
    }
    // The CSV: every sound, its measures, and its result under the old thresholds (mud -6 dB on every melodic role but basses,
    // transient share 0.6 on plucks and stabs) and the GEN-07 ones (guards::failing, the applicability of Guards.cpp).
    // log_decay: from the maximum before GEN-07e, from the onset's end (50 %) since.
    auto roleOf = [] (const juce::String& r) { return r == "bass" ? Role::Bass : r == "lead" ? Role::Lead : r == "pluck" ? Role::Pluck
                                                    : r == "pad" ? Role::Pad : r == "keys" ? Role::Keys : Role::Stab; };
    const auto csv = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getParentDirectory().getParentDirectory()
                         .getParentDirectory().getChildFile ("gen07_tuning.csv");
    juce::String text = "source,role,name,mud_db,centroid_hz,transient_share,attack_ms,time_to_peak_ms,side_low_db,log_decay,flux,"
                        "mud_fail_old,transient_fail_old,mud_fail_new,transient_fail_new\n";
    std::array<int, 4> oursFails {}, refFails {};
    const auto mudBit = guards::bit (guards::Guard::Mud), trBit = guards::bit (guards::Guard::Transient);
    for (const auto& r : rows)
    {
        const auto role = roleOf (r.role);
        const bool mudOld = r.role != "bass" && r.m.mudDb > -6.0f, trOld = (r.role == "pluck" || r.role == "stab") && r.m.transientShare < 0.6f;
        const uint32_t mask = (role == Role::Stab ? mudBit : 0u) | (role == Role::Pluck ? trBit : 0u);
        const auto now = guards::failing (r.m, role, mask);
        const bool mudNew = (now & mudBit) != 0, trNew = (now & trBit) != 0;
        auto& fails = r.source == "ref" ? refFails : oursFails;
        fails[0] += mudOld; fails[1] += trOld; fails[2] += mudNew; fails[3] += trNew;
        text << r.source << "," << r.role << ",\"" << r.name.replace ("\"", "'") << "\"," << juce::String (r.m.mudDb, 2) << ","
             << juce::String (r.m.centroidHz, 0) << "," << juce::String (r.m.transientShare, 3) << ","
             << juce::String (1000.0f * std::pow (10.0f, r.m.logAttack), 1) << "," << juce::String (r.m.timeToPeakMs, 1) << ","
             << juce::String (r.m.sideLowDb, 1) << "," << juce::String (r.m.logDecay, 3) << "," << juce::String (r.m.flux, 3) << ","
             << (int) mudOld << "," << (int) trOld << "," << (int) mudNew << "," << (int) trNew << "\n";
    }
    csv.replaceWithText (text);
    std::printf ("    %d references, %d of ours -> %s\n", refCount, (int) rows.size() - refCount, csv.getFullPathName().toRawUTF8());

    // The maintainer's review: the 10 of ours furthest from their role's references (mud dB, log attack, log centroid; each
    // as a distance from the reference median in units of the reference range), rendered over the reference clip into
    // ~/Music/VibeForge/Listening/GEN-07 next to the role's reference files for A / B.
    {
        struct Scored { double score; const Row* row; };
        std::vector<Scored> scored;
        std::map<juce::String, std::array<std::array<float, 3>, 3>> ranges;   // role -> (mud, attack, centroid) min / med / max
        for (const char* role : { "bass", "lead", "pluck", "pad", "keys", "stab" })
        {
            std::array<std::vector<float>, 3> v;
            for (const auto& r : rows)
                if (r.source == "ref" && r.role == role)
                {
                    v[0].push_back (r.m.mudDb);
                    v[1].push_back (r.m.logAttack);
                    v[2].push_back (std::log2 (std::max (20.0f, r.m.centroidHz)));
                }
            for (size_t k = 0; k < 3; ++k)
            {
                std::sort (v[k].begin(), v[k].end());
                if (! v[k].empty()) ranges[role][k] = { v[k].front(), v[k][v[k].size() / 2], v[k].back() };
            }
        }
        for (const auto& r : rows)
        {
            if (r.source != "ours" || ranges.count (r.role) == 0) continue;
            const auto& rg = ranges[r.role];
            const float x[3] { r.m.mudDb, r.m.logAttack, std::log2 (std::max (20.0f, r.m.centroidHz)) };
            double worst = 0.0;
            for (size_t k = 0; k < 3; ++k)
                worst = std::max (worst, std::abs ((double) x[k] - rg[k][1]) / std::max (0.1, (double) (rg[k][2] - rg[k][0])));
            scored.push_back ({ worst, &r });
        }
        std::sort (scored.begin(), scored.end(), [] (const Scored& a, const Scored& b) { return a.score > b.score; });
        {
            // At most 2 per role, so the 10 cover every role (the furthest first).
            std::map<juce::String, int> perRole;
            std::vector<Scored> picked;
            for (const auto& sc : scored)
                if (perRole[sc.row->role]++ < 2) picked.push_back (sc);
            scored = picked;
        }
        const auto clipFile = juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Music/VibeForge/References/reference_clip.mid");
        juce::MidiFile clip;
        juce::FileInputStream in (clipFile);
        if (in.openedOk() && clip.readFrom (in))
        {
            clip.convertTimestampTicksToSeconds();
            RenderSpec spec;
            spec.sampleRate = sr;
            spec.seconds = 28.0;
            const auto* track = clip.getTrack (0);
            for (int e = 0; e < track->getNumEvents(); ++e)
            {
                const auto* ev = track->getEventPointer (e);
                if (ev->message.isNoteOn() && ev->noteOffObject != nullptr)
                    spec.notes.push_back ({ ev->message.getTimeStamp(), ev->noteOffObject->message.getTimeStamp() - ev->message.getTimeStamp(),
                                            ev->message.getNoteNumber(), ev->message.getFloatVelocity() });
            }
            const auto folder = listening::packFolder ("GEN-07");
            if (! listening::mayWrite (folder))
                std::printf ("    GEN-07 %s\n", listening::keptMessage (folder).toRawUTF8());
            else
            {
                folder.createDirectory();
                // A new pack replaces this tool's previous one ("NN role - name.wav"; nothing else in the folder is touched).
                for (const auto& old : folder.findChildFiles (juce::File::findFiles, false, "*.wav"))
                    if (old.getFileName().length() > 3 && juce::CharacterFunctions::isDigit (old.getFileName()[0])
                        && juce::CharacterFunctions::isDigit (old.getFileName()[1]) && old.getFileName()[2] == ' ')
                        old.deleteFile();
                // The patches of the 10: regenerate them (rows keep only names and measures).
                int written = 0;
                uint32_t s2 = 1000;
                for (const auto& entry : presets::factoryPrompts())
                {
                    GenerateOptions options;
                    options.seed = ++s2;
                    for (auto& g : generator::generate (prompt::parse (entry.first, false), options))
                        for (size_t k = 0; k < std::min<size_t> (10, scored.size()); ++k)
                            if (scored[k].row->name == entry.first + " " + g.label)
                            {
                                guards::run (g, 0);
                                offline::matchLoudness (g.patch, g.role);
                                const auto audio = offline::render (g.patch, spec);
                                const auto file = folder.getChildFile (juce::String (k + 1).paddedLeft ('0', 2) + " " + scored[k].row->role + " - "
                                                                       + juce::File::createLegalFileName (scored[k].row->name) + ".wav");
                                file.deleteFile();
                                std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
                                juce::WavAudioFormat wav;
                                if (auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}.withSampleRate (sr).withNumChannels (2).withBitsPerSample (24)))
                                {
                                    writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
                                    ++written;
                                }
                                std::printf ("    review %2d: %-5s %-44s distance %.2f\n", (int) k + 1, scored[k].row->role.toRawUTF8(),
                                             scored[k].row->name.toRawUTF8(), scored[k].score);
                            }
                }
                std::printf ("    %d renders of the reference clip -> %s\n", written, folder.getFullPathName().toRawUTF8());
            }
        }
    }
    report.info ("tuning_ref_mud_fail_old", sr, refFails[0], 0.0);
    report.info ("tuning_ref_transient_fail_old", sr, refFails[1], 0.0);
    report.info ("tuning_ours_mud_fail_old", sr, oursFails[0], 0.0);
    report.info ("tuning_ours_transient_fail_old", sr, oursFails[1], 0.0);
    report.add ("tuning_ref_mud_fail_new", sr, refFails[2], 0.0);          // a professional reference never fails
    report.add ("tuning_ref_transient_fail_new", sr, refFails[3], 0.0);
    report.info ("tuning_ours_mud_fail_new", sr, oursFails[2], 0.0);
    report.info ("tuning_ours_transient_fail_new", sr, oursFails[3], 0.0);
}

//==============================================================================
// A1 (PRO §A1): the gap harness against the reference library: its renders of the reference clip
// (References/<localfolders::kReferenceLibrary>/manifest.json "use_these": 5 per role). For each, ours plays the same clip twice: the generator's
// sound for the preset's own words and role (variant A, after its guards), and the patch the previews import made from
// that preset's preview. Every render is loudness-matched (BS.1770 integrated, -18 LUFS) and measured with
// tools/ProMetrics.h. Per role and metric: the reference spread (min / median / max of the 5) against ours (median of the 5);
// the gap is how far ours sits outside the spread, in spread widths (0 inside).
namespace
{
    const char* const kProRoles[] { "bass", "lead", "pluck", "pad", "keys", "stab" };

    juce::File vfHome() { return juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Music/VibeForge"); }

    // "BS Example 808 1" -> "example 808 bass": the preset's words without its category code and number, plus the role.
    juce::String promptFor (const juce::String& presetName, const juce::String& role)
    {
        auto words = juce::StringArray::fromTokens (presetName, " ", "");
        if (words.size() > 1 && words[0].length() == 2 && words[0].toUpperCase() == words[0])
            words.remove (0);
        // One preset index ("1", "01"), not a model number ("808").
        if (words.size() > 1 && words[words.size() - 1].length() <= 2 && words[words.size() - 1].containsOnly ("0123456789"))
            words.remove (words.size() - 1);
        auto text = words.joinIntoString (" ").toLowerCase();
        const juce::String roleWord = role == "keys" ? "keys" : role;
        if (! text.contains (roleWord) && ! (role == "keys" && (text.contains ("piano") || text.contains ("rhodes"))))
            text << " " << roleWord;
        return text;
    }

    juce::File importedPreset (const juce::String& presetName)
    {
        auto words = juce::StringArray::fromTokens (presetName, " ", "");
        if (words.size() > 1 && words[0].length() == 2) words.remove (0);
        const auto file = juce::File::createLegalFileName (words.joinIntoString (" ")) + ".vfpreset";
        for (const auto& dir : { presets::legacyPreviewsDir(), presets::importedDir().getChildFile (presets::kPreviewsFolder),
                                 presets::importedDir() })
            if (dir.isDirectory())
                for (const auto& f : juce::RangedDirectoryIterator (dir, true, file, juce::File::findFiles))
                    return f.getFile();
        return {};
    }

    void writeFloatWav (const juce::File& file, const juce::AudioBuffer<float>& audio, double sr)
    {
        file.deleteFile();
        std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (file);
        juce::WavAudioFormat wav;
        if (auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}.withSampleRate (sr).withNumChannels (2).withBitsPerSample (32)))
            writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
    }
}

void proGap (Report& report, const juce::File& docOut)
{
    if (report.only.isEmpty() || ! report.wants ("pro")) return;   // on demand only: --only pro
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    const double sr = 48000.0;
    const auto refDir = referenceLibraryDir();
    const auto manifest = juce::JSON::parse (refDir.getChildFile ("manifest.json"));

    // The clip.
    std::vector<pro::Note> notes;
    {
        juce::MidiFile midi;
        juce::FileInputStream in (vfHome().getChildFile ("References/reference_clip.mid"));
        if (! in.openedOk() || ! midi.readFrom (in) || midi.getNumTracks() == 0)
        {
            std::printf ("    no reference_clip.mid in ~/Music/VibeForge/References\n");
            return;
        }
        midi.convertTimestampTicksToSeconds();
        for (int t = 0; t < midi.getNumTracks(); ++t)
        {
            const auto* track = midi.getTrack (t);
            for (int e = 0; e < track->getNumEvents(); ++e)
                if (const auto* ev = track->getEventPointer (e); ev->message.isNoteOn() && ev->noteOffObject != nullptr)
                    notes.push_back ({ ev->message.getTimeStamp(), ev->noteOffObject->message.getTimeStamp() - ev->message.getTimeStamp(),
                                       ev->message.getNoteNumber(), ev->message.getFloatVelocity() });
        }
    }
    const auto clip = pro::clipFrom (notes, 28.0);
    RenderSpec spec;
    spec.sampleRate = sr;
    spec.seconds = clip.seconds;
    spec.bpm = 120.0;
    for (const auto& n : notes) spec.notes.push_back ({ n.start, n.length, n.note, n.velocity });

    struct Sound { juce::String source, role, name, detail; pro::Values v; };
    std::vector<Sound> sounds;
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();

    // The listening pack: per role, reference 1 against our generator's sound for it, reference 2 against its import. A / B
    // order balanced within the pack and shuffled (tools/ListeningOrder.h, LISTEN-01), labels only in the hidden key.
    const auto listen = listening::packFolder ("A1");
    const bool writePack = listening::mayWrite (listen);     // a pack on disk is kept unless --replace-pack
    if (writePack)
    {
        listen.createDirectory();
        for (const auto& old : listen.findChildFiles (juce::File::findFiles, false, "*.wav"))
            old.deleteFile();
    }
    else
        std::printf ("    A1 %s\n", listening::keptMessage (listen).toRawUTF8());
    juce::String key ("pair,A,B\n");
    std::map<juce::String, std::array<juce::String, 2>> pairLabel;     // "role|i" -> labels as they are written
    const uint32_t kOrderSeed = listening::packSeed ("A1");
    const auto oursIsA = listening::todayIsA (12, kOrderSeed);     // pair - 1 -> ours (today's sound) plays as A
    auto pairOf = [] (const juce::String& role, int i)
    {
        int r = 0;
        for (int k = 0; k < 6; ++k) if (role == kProRoles[k]) r = k;
        return 2 * r + i + 1;
    };
    auto writePair = [&] (const juce::String& role, int i, bool isRef, const juce::AudioBuffer<float>& audio, const juce::String& label)
    {
        const int pair = pairOf (role, i);
        const auto id = role + "|" + juce::String (i);
        const bool isA = isRef != oursIsA[(size_t) (pair - 1)];
        if (! writePack) return;
        writeFloatWav (listen.getChildFile (juce::String (pair).paddedLeft ('0', 2) + (isA ? " A.wav" : " B.wav")), audio, sr);
        pairLabel[id][isA ? 0 : 1] = label;
    };

    int index = 0;
    for (const char* role : kProRoles)
    {
        const auto* files = manifest["use_these"][role].getDynamicObject();
        if (files == nullptr) continue;
        int i = 0;
        for (const auto& f : files->getProperties())
        {
            const auto presetName = f.value.toString();
            // The reference.
            std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (refDir.getChildFile (f.name.toString())));
            if (reader == nullptr) { std::printf ("    missing %s\n", f.name.toString().toRawUTF8()); ++i; continue; }
            juce::AudioBuffer<float> ref (2, (int) (clip.seconds * reader->sampleRate));
            ref.clear();
            reader->read (&ref, 0, ref.getNumSamples(), 0, true, reader->numChannels > 1);
            pro::matchLoudness (ref, reader->sampleRate);
            sounds.push_back ({ "ref", role, presetName, f.name.toString(), pro::measure (ref, reader->sampleRate, clip, role) });
            if (i < 2) writePair (role, i, true, ref, "Reference: " + presetName);

            // Ours: the generator from the preset's words.
            const auto words = promptFor (presetName, role);
            GenerateOptions options;
            options.seed = (uint32_t) (7000 + index++);
            auto generated = generator::generate (prompt::parse (words, false), options);
            if (! generated.empty())
            {
                guards::run (generated.front(), 0);
                if (juce::SystemStats::getEnvironmentVariable ("VF_PRO_DUMP", {}) == "1")
                {
                    const auto& q = generated.front().patch;
                    std::printf ("      fx %-5s rev %d %.2f dly %d %.2f sq %d %.2f dim %d %.2f drv %d %.2f tilt %.2f hp %.0f width %.2f A %.3f D %.2f S %.2f R %.2f\n",
                                 role, (int) q[P::RevOn], q[P::RevMix], (int) q[P::DlyOn], q[P::DlyMix], (int) q[P::SqOn], q[P::SqDepth],
                                 (int) q[P::DimOn], q[P::DimMix], (int) q[P::DrvOn], q[P::DrvAmt], q[P::OutTilt], q[P::OutHp], q[P::OutWidth],
                                 q[P::AmpA], q[P::AmpD], q[P::AmpS], q[P::AmpR]);
                }
                auto audio = offline::render (generated.front().patch, spec);
                pro::matchLoudness (audio, sr);
                sounds.push_back ({ "gen", role, presetName, "\"" + words + "\" -> " + generated.front().name, pro::measure (audio, sr, clip, role) });
                if (i == 0) writePair (role, 0, false, audio, "Prismatic Forge, generated from \"" + words + "\"");
            }
            // Ours: the import of that preset's preview.
            const auto imported = importedPreset (presetName);
            if (auto data = imported.existsAsFile() ? presets::load (imported) : std::nullopt)
            {
                auto audio = offline::render (data->patch, spec);
                pro::matchLoudness (audio, sr);
                sounds.push_back ({ "imp", role, presetName, imported.getFileName(), pro::measure (audio, sr, clip, role) });
                if (i == 1) writePair (role, 1, false, audio, "Prismatic Forge import of " + presetName);
            }
            else if (i == 1 && ! generated.empty())
            {
                auto audio = offline::render (generated.front().patch, spec);
                pro::matchLoudness (audio, sr);
                writePair (role, 1, false, audio, "Prismatic Forge, generated from \"" + words + "\" (no import found)");
            }
            std::printf ("    %-5s %-28s %s\n", role, presetName.toRawUTF8(), words.toRawUTF8());
            ++i;
        }
    }
    std::vector<bool> keyOrder;     // the pairs in the key, for the README's counts
    for (int pair = 1; pair <= 12; ++pair)
        for (const auto& [id, labels] : pairLabel)
            if (pairOf (id.upToFirstOccurrenceOf ("|", false, false), id.fromFirstOccurrenceOf ("|", false, false).getIntValue()) == pair)
            {
                key << pair << ",\"" << labels[0].replace ("\"", "'") << "\",\"" << labels[1].replace ("\"", "'") << "\"\n";
                keyOrder.push_back (oursIsA[(size_t) (pair - 1)]);
            }
    if (writePack) listen.getChildFile (".key.csv").replaceWithText (key);
    if (writePack) listen.getChildFile ("README.txt").replaceWithText (
        "A1 listening pack (Prismatic Forge vs the reference library), " + juce::Time::getCurrentTime().formatted ("%Y-%m-%d") + "\n\n"
        "12 pairs, 2 per role (01-02 bass, 03-04 lead, 05-06 pluck, 07-08 pad, 09-10 keys, 11-12 stab). In each pair one file\n"
        "is a reference preset and one is Prismatic Forge, both playing the same reference clip, loudness-matched to -18 LUFS.\n"
        "Odd pairs: our generator's sound for the preset's words. Even pairs: our import of that preset's preview.\n"
        "For each pair note which sounds more finished and why (thin, raw, sterile...). The answers are in .key.csv\n"
        "(hidden: Cmd-Shift-. in Finder).\n\n" + listening::orderNote (keyOrder, kOrderSeed, "Prismatic Forge"));

    // Statistics per role and metric.
    // The core spread is the middle three of the five (min and max dropped): one unusual preset does not stretch it.
    struct Stat { double min = NAN, lo = NAN, med = NAN, hi = NAN, max = NAN, gen = NAN, imp = NAN, genGap = 0, impGap = 0; };
    std::map<juce::String, std::array<Stat, pro::NumMetrics>> stats;
    auto valuesOf = [&] (const juce::String& source, const juce::String& role, int m)
    {
        std::vector<double> v;
        for (const auto& s : sounds)
            if (s.source == source && s.role == role && std::isfinite (s.v[(size_t) m])) v.push_back (s.v[(size_t) m]);
        return v;
    };
    auto gapOf = [] (double x, double lo, double hi)
    {
        if (! std::isfinite (x) || ! std::isfinite (lo)) return 0.0;
        const double width = std::max (hi - lo, 1.0e-6 + 0.05 * std::abs (hi));
        return x < lo ? (x - lo) / width : x > hi ? (x - hi) / width : 0.0;
    };
    for (const char* role : kProRoles)
        for (int m = 0; m < pro::NumMetrics; ++m)
        {
            auto& st = stats[role][(size_t) m];
            auto nx = valuesOf ("ref", role, m);
            if (nx.empty()) continue;
            std::sort (nx.begin(), nx.end());
            st.min = nx.front(); st.max = nx.back(); st.med = pro::median (nx);
            st.lo = nx.size() >= 5 ? nx[1] : nx.front();
            st.hi = nx.size() >= 5 ? nx[nx.size() - 2] : nx.back();
            st.gen = pro::median (valuesOf ("gen", role, m));
            st.imp = pro::median (valuesOf ("imp", role, m));
            st.genGap = gapOf (st.gen, st.lo, st.hi);
            st.impGap = gapOf (st.imp, st.lo, st.hi);
        }

    // Rows.
    const auto& info = pro::metricInfo();
    for (const char* role : kProRoles)
    {
        int outGen = 0, outImp = 0;
        for (int m = 0; m < pro::NumMetrics; ++m)
        {
            const auto& st = stats[role][(size_t) m];
            outGen += st.genGap != 0.0;
            outImp += st.impGap != 0.0;
            report.info ("pro_" + juce::String (role) + "_" + info[(size_t) m].key + "_gap", sr, st.genGap, 0.0);
        }
        report.info ("pro_" + juce::String (role) + "_outside_gen", sr, outGen, 0.0);
        report.info ("pro_" + juce::String (role) + "_outside_imp", sr, outImp, 0.0);
    }

    // Every sound's numbers.
    {
        juce::String csv ("source,role,preset,detail");
        for (const auto& mi : info) csv << "," << mi.key;
        csv << "\n";
        for (const auto& s : sounds)
        {
            csv << s.source << "," << s.role << ",\"" << s.name << "\",\"" << s.detail.replace ("\"", "'") << "\"";
            for (double v : s.v) csv << "," << (std::isfinite (v) ? juce::String (v, 3) : juce::String ("nan"));
            csv << "\n";
        }
        docOut.getSiblingFile ("pro_gap.csv").replaceWithText (csv);
    }

    // docs/PRO_GAP.md.
    {
        auto num = [] (double v)
        {
            if (! std::isfinite (v)) return juce::String ("-");
            return std::abs (v) >= 100.0 ? juce::String (juce::roundToInt (v)) : juce::String (v, std::abs (v) >= 10.0 ? 1 : 2);
        };
        auto gapText = [&] (double gap, double x, double lo, double hi)
        {
            if (gap == 0.0) return juce::String ("in");
            const double by = x < lo ? x - lo : x - hi;
            return juce::String (by > 0 ? "+" : "") + num (by) + " (" + juce::String (gap, 1) + "x)";
        };
        juce::String md;
        md << "# PRO gap: Prismatic Forge against the reference library (A1)\n\n"
           << "Generated by `VibeForgeSQ --only pro` (tools/SQ.cpp `proGap`, metrics in tools/ProMetrics.h) on "
           << juce::Time::getCurrentTime().formatted ("%Y-%m-%d") << ". Do not edit by hand: run it again.\n\n"
           << "- **References:** the reference library's renders of `References/reference_clip.mid` (manifest `use_these`, 5 presets per role).\n"
           << "- **Ours:** the same clip through the offline renderer, twice per reference: *generated* = the generator's sound for the\n"
           << "  preset's words and role (variant A after its guards, e.g. \"BS Example 808 1\" -> \"example 808 bass\"); *imported* = the patch the\n"
           << "  previews import made from that preset's preview.\n"
           << "- **Loudness first:** every render is matched to " << juce::String ((int) pro::kTargetLufs) << " LUFS (BS.1770 integrated, gated) before it is measured.\n"
           << "- **Spread:** the core of the 5 reference values: the middle three (min and max dropped, so one unusual preset does not\n"
           << "  stretch it); min and max are shown too. **Gap:** how far our median (of 5) sits outside the core, in the metric's unit and\n"
           << "  in core widths; \"in\" = inside. Later A items name the rows they must move inside.\n"
           << "- Saturation is judged on the notes (odd / even harmonics of a held note): the reference synth is a black box, so a sine probe through\n"
           << "  its patch is not possible.\n"
           << "- Listening pack: `~/Music/VibeForge/Listening/A1` (12 blind pairs, key in `.key.csv`).\n\n";
        md << "## Summary\n\n| Role | Generated: outside the reference core | Worst three (core widths) | Imported: outside |\n|---|---|---|---|\n";
        std::vector<std::tuple<double, juce::String, juce::String>> worstAll;
        for (const char* role : kProRoles)
        {
            std::vector<std::pair<double, int>> gaps;
            int outImp = 0;
            for (int m = 0; m < pro::NumMetrics; ++m)
            {
                const auto& st = stats[role][(size_t) m];
                if (st.genGap != 0.0) gaps.push_back ({ std::abs (st.genGap), m });
                outImp += st.impGap != 0.0;
                if (st.genGap != 0.0) worstAll.push_back ({ std::abs (st.genGap), role, info[(size_t) m].key });
            }
            std::sort (gaps.rbegin(), gaps.rend());
            juce::StringArray worst;
            for (size_t k = 0; k < std::min<size_t> (3, gaps.size()); ++k)
                worst.add (juce::String (info[(size_t) gaps[k].second].key) + " " + juce::String (gaps[k].first, 1));
            md << "| " << role << " | " << (int) gaps.size() << " of " << (int) pro::NumMetrics << " | " << worst.joinIntoString (", ")
               << " | " << outImp << " of " << (int) pro::NumMetrics << " |\n";
        }
        std::sort (worstAll.rbegin(), worstAll.rend());
        md << "\nWorst rows overall (generated): ";
        juce::StringArray top;
        for (size_t k = 0; k < std::min<size_t> (8, worstAll.size()); ++k)
            top.add ("`" + std::get<1> (worstAll[k]) + " " + std::get<2> (worstAll[k]) + "` " + juce::String (std::get<0> (worstAll[k]), 1));
        md << top.joinIntoString (", ") << ".\n\n";
        for (const char* role : kProRoles)
        {
            md << "## " << juce::String (role).substring (0, 1).toUpperCase() << juce::String (role).substring (1) << "\n\n";
            juce::StringArray names;
            for (const auto& s : sounds) if (s.source == "ref" && s.role == role) names.add (s.name);
            md << "References: " << names.joinIntoString (", ") << ".\n\n";
            md << "| Metric | Unit | Ref min | Ref core (median) | Ref max | Generated | Gap | Imported | Gap |\n|---|---|---|---|---|---|---|---|---|\n";
            for (int m = 0; m < pro::NumMetrics; ++m)
            {
                const auto& st = stats[role][(size_t) m];
                md << "| " << info[(size_t) m].key << " | " << info[(size_t) m].unit << " | " << num (st.min) << " | " << num (st.lo) << " .. " << num (st.hi)
                   << " (" << num (st.med) << ") | " << num (st.max)
                   << " | " << num (st.gen) << " | " << gapText (st.genGap, st.gen, st.lo, st.hi)
                   << " | " << num (st.imp) << " | " << gapText (st.impGap, st.imp, st.lo, st.hi) << " |\n";
            }
            md << "\n";
        }
        md << "## Metrics\n\n| Metric | Group | Measures |\n|---|---|---|\n";
        for (const auto& mi : info)
            md << "| " << mi.key << " | " << mi.group << " | " << mi.what << " |\n";
        md << "\nHeld-note metrics use the role's note: bass C2, leads and plucks C4, pads / keys / stabs C3 (two 1-beat hits, 100-450 ms\n"
              "after each onset); pads / keys / stabs measure brightness movement on the two triads (100-950 ms).\n";
        docOut.replaceWithText (md);
    }
    const double seconds = (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0;
    report.add ("pro_runtime_s", sr, seconds, 120.0);                  // A1 acceptance: under 2 minutes
    std::printf ("    %d sounds measured -> %s, %s; listening pack %s %s\n", (int) sounds.size(), docOut.getFullPathName().toRawUTF8(),
                 docOut.getSiblingFile ("pro_gap.csv").getFullPathName().toRawUTF8(), writePack ? "->" : "kept:",
                 listen.getFullPathName().toRawUTF8());
}

//==============================================================================
// B2 (AI §B2): Basic Pitch acceptance, on demand (--only notes). (1) Note F-measure on 20 phrases rendered by our own
// synth from known MIDI (onset within 50 ms, same pitch; offsets not judged - mir_eval's default note F-measure without
// offsets); (2) chords per bar on the maintainer's 10 loops (References/Loops, exact answers in src/loop_NN.json) from Basic
// Pitch's notes against AL-05's HPSS chroma; (3) the time for 8 s of audio. The model: the AI pack built by
// tools/ml/build_ai_pack.py (build-dev/packs/AI) or the installed one.
void notesHarness (Report& report)
{
    if (report.only.isEmpty() || ! report.wants ("notes")) return;
    juce::File model = juce::File::getSpecialLocation (juce::File::currentExecutableFile).getParentDirectory().getParentDirectory()
                           .getParentDirectory().getChildFile ("packs/AI/models/basic_pitch.mlmodelc");
    if (! model.isDirectory())
    {
        packs::setFolders (packs::defaultFolders());
        model = ml::transcribe::basicPitchModel();
    }
    if (! model.isDirectory())
    {
        std::printf ("    no Basic Pitch model: run tools/ml/build_ai_pack.py\n");
        return;
    }
    const double sr = 48000.0;

    // (1) Phrases.
    struct RefNote { double start; int pitch; };
    const char* prompts[] { "warm rhodes keys", "bright pluck", "soft piano keys", "saw lead", "lush pad", "deep bass",
                            "glassy bell", "house organ stab", "lofi keys", "dreamy pluck" };
    int tp = 0, nRef = 0, nEst = 0;
    std::vector<double> perPhrase;
    double eightSecondsMs = 0.0;
    std::mt19937 rng (424242);
    for (int i = 0; i < 20; ++i)
    {
        GenerateOptions options;
        options.seed = (uint32_t) (900 + i);
        auto g = generator::generate (prompt::parse (prompts[i % 10], false), options);
        if (g.empty()) continue;
        guards::run (g.front(), 0);
        RenderSpec spec;
        spec.sampleRate = sr;
        spec.fx = juce::SystemStats::getEnvironmentVariable ("VF_BP_FX", "0") == "1";   // the notes, not their echoes
        std::vector<RefNote> ref;
        const auto role = g.front().role;
        const bool bass = role == Role::Bass || role == Role::Sub808 || role == Role::Reese || role == Role::AcidBass
                       || role == Role::Growl || role == Role::Rumble || role == Role::OrganBass;
        // Chords only where the patch plays them (a mono / legato lead or bass sounds one note at a time).
        const bool poly = g.front().patch.choice (P::VoiceMode) == (int) VoiceMode::Poly;
        if (i % 2 == 0 || ! poly)
        {
            // A melody: 12 notes of 0.3 s, a 0.05 s gap.
            const int lo = bass ? 36 : 55, hi = bass ? 55 : 79;
            for (int k = 0; k < 12; ++k)
            {
                const int note = lo + (int) (rng() % (uint32_t) (hi - lo));
                spec.notes.push_back ({ 0.2 + 0.35 * k, 0.3, note, 0.8f });
                ref.push_back ({ 0.2 + 0.35 * k, note });
            }
            spec.seconds = 0.2 + 0.35 * 12 + 1.5;
        }
        else
        {
            // Chords: 4 triads of 1 s (root position, a minor or a major third).
            for (int k = 0; k < 4; ++k)
            {
                const int root = (bass ? 36 : 48) + (int) (rng() % 12u);
                const int third = (rng() & 1u) != 0 ? 3 : 4;
                for (int iv : { 0, third, 7 })
                {
                    spec.notes.push_back ({ 0.2 + 1.2 * k, 1.0, root + iv, 0.8f });
                    ref.push_back ({ 0.2 + 1.2 * k, root + iv });
                }
            }
            spec.seconds = 0.2 + 1.2 * 4 + 1.5;
        }
        const auto audio = offline::render (g.front().patch, spec);
        std::vector<float> mono ((size_t) audio.getNumSamples());
        for (int s = 0; s < audio.getNumSamples(); ++s) mono[(size_t) s] = 0.5f * (audio.getSample (0, s) + audio.getSample (1, s));
        ml::transcribe::Options opts;
        // Dev sweep: VF_BP_ONSET / VF_BP_FRAME / VF_BP_MELODIA override the product defaults.
        if (const auto v = juce::SystemStats::getEnvironmentVariable ("VF_BP_ONSET", {}); v.isNotEmpty()) opts.onsetThreshold = (float) v.getDoubleValue();
        if (const auto v = juce::SystemStats::getEnvironmentVariable ("VF_BP_FRAME", {}); v.isNotEmpty()) opts.frameThreshold = (float) v.getDoubleValue();
        if (const auto v = juce::SystemStats::getEnvironmentVariable ("VF_BP_MELODIA", {}); v.isNotEmpty()) opts.melodiaTrick = v == "1";
        const auto r = ml::transcribe::transcribe (mono.data(), (int) mono.size(), sr, model, opts);
        if (! r.ok) { std::printf ("    phrase %d: %s\n", i, r.error.toRawUTF8()); continue; }
        std::vector<bool> used (r.notes.size(), false);
        int hit = 0;
        for (const auto& rn : ref)
            for (size_t e = 0; e < r.notes.size(); ++e)
                if (! used[e] && r.notes[e].pitch == rn.pitch && std::abs (r.notes[e].start - rn.start) <= 0.05)
                {
                    used[e] = true;
                    ++hit;
                    break;
                }
        tp += hit; nRef += (int) ref.size(); nEst += (int) r.notes.size();
        const double p = r.notes.empty() ? 0.0 : (double) hit / (double) r.notes.size(), rc = (double) hit / (double) ref.size();
        perPhrase.push_back (p + rc > 0.0 ? 2.0 * p * rc / (p + rc) : 0.0);
        std::printf ("    phrase %2d %-18s %-8s ref %2d est %2d hit %2d  F %.2f  %.0f ms\n", i, prompts[i % 10], (i % 2 == 0 || ! poly) ? "melody" : "chords",
                     (int) ref.size(), (int) r.notes.size(), hit, perPhrase.back(), r.totalMs);
        if (i == 1)
        {
            // 8 s of audio, the model already loaded.
            std::vector<float> eight ((size_t) (8.0 * sr));
            for (size_t s = 0; s < eight.size(); ++s) eight[s] = mono[s % mono.size()];
            eightSecondsMs = ml::transcribe::transcribe (eight.data(), (int) eight.size(), sr, model).totalMs;
        }
    }
    const double precision = nEst > 0 ? (double) tp / nEst : 0.0, recall = nRef > 0 ? (double) tp / nRef : 0.0;
    report.add ("notes_f_measure", sr, precision + recall > 0.0 ? 2.0 * precision * recall / (precision + recall) : 0.0, 0.8, false);
    report.info ("notes_precision", sr, precision, 0.0);
    report.info ("notes_recall", sr, recall, 0.0);
    report.add ("notes_8s_audio_ms", sr, eightSecondsMs, 1000.0);

    // (2) Loops.
    const auto loopsDir = vfHome().getChildFile ("References/Loops");
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    int barsJudged = 0, rightNotes = 0, rightHpss = 0;
    int onsetHits = 0, onsetRef = 0, onsetEst = 0;          // AL-05: drum onsets within 50 ms
    auto rootOf = [] (const juce::String& name)
    {
        static const juce::StringArray letters { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        juce::String root = name.substring (0, 1);
        if (name.length() > 1 && (name[1] == '#' || name[1] == 'b')) root = name.substring (0, 2);
        if (root.endsWith ("b")) return (letters.indexOf (root.substring (0, 1)) + 11) % 12;
        return letters.indexOf (root);
    };
    auto minorOf = [] (const juce::String& name)
    {
        const auto rest = name.fromFirstOccurrenceOf (name.length() > 1 && (name[1] == '#' || name[1] == 'b') ? name.substring (0, 2) : name.substring (0, 1), false, false);
        return rest.startsWith ("m") && ! rest.startsWith ("maj");
    };
    for (int n = 1; n <= 10; ++n)
    {
        const auto id = "loop_" + juce::String (n).paddedLeft ('0', 2);
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (loopsDir.getChildFile (id + ".wav")));
        const auto truth = juce::JSON::parse (loopsDir.getChildFile ("src/" + id + ".json"));
        if (reader == nullptr || ! truth.isObject()) { std::printf ("    %s missing\n", id.toRawUTF8()); continue; }
        juce::AudioBuffer<float> buffer ((int) reader->numChannels, (int) reader->lengthInSamples);
        reader->read (&buffer, 0, buffer.getNumSamples(), 0, true, true);
        const auto sample = sampleio::fromBuffer (buffer, reader->sampleRate, id);
        std::vector<float> mono ((size_t) buffer.getNumSamples());
        for (int s = 0; s < buffer.getNumSamples(); ++s)
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch) mono[(size_t) s] += buffer.getSample (ch, s) / (float) buffer.getNumChannels();
        const auto heard = ml::transcribe::transcribe (mono.data(), (int) mono.size(), reader->sampleRate, model,
                                                        ml::transcribe::Options::forChords());
        std::vector<loops::HeardNote> notes;
        for (const auto& nt : heard.notes) notes.push_back ({ nt.start, nt.end, nt.pitch, nt.amplitude });
        const double bpm = (double) truth["bpm"];
        const auto withNotes = loops::analyse (*sample, bpm, nullptr, &notes);
        const auto withHpss = loops::analyse (*sample, bpm, nullptr);
        juce::String line;
        for (int bar = 0; bar < withNotes.bars; ++bar)
        {
            juce::String want;
            if (const auto* chords = truth["chords"].getArray())
                for (const auto& c : *chords)
                    if ((int) c["start_beat"] == 4 * bar) want = c["name"].toString();
            if (want.isEmpty()) continue;
            ++barsJudged;
            auto matches = [&] (const loops::Result& res)
            {
                if (! res.hasChords || bar >= (int) res.chords.size()) return false;
                const auto& ch = res.chords[(size_t) bar];
                return ch.root == rootOf (want) && (ch.third() == 3) == minorOf (want);
            };
            const bool a = matches (withNotes), b = matches (withHpss);
            rightNotes += a; rightHpss += b;
            line << want << (a ? "+" : "-") << (b ? "+" : "-") << " ";
        }
        // AL-05: the drum onsets of the bars it read (several drums on one time count once).
        {
            const double span = withHpss.bars * 240.0 / bpm;
            std::vector<double> ref, est;
            if (const auto* drums = truth["drums"].getArray())
                for (const auto& d : *drums)
                {
                    const double t = (double) d["seconds"];
                    if (t < span - 0.02 && (ref.empty() || std::abs (ref.back() - t) > 0.005)) ref.push_back (t);
                }
            for (const auto& o : withHpss.onsets)
                if (est.empty() || std::abs (est.back() - o.seconds) > 0.005) est.push_back (o.seconds);
            std::sort (ref.begin(), ref.end());
            std::vector<bool> used (est.size(), false);
            int hits = 0;
            for (double t : ref)
                for (size_t e = 0; e < est.size(); ++e)
                    if (! used[e] && std::abs (est[e] - t) <= 0.05) { used[e] = true; ++hits; break; }
            onsetHits += hits; onsetRef += (int) ref.size(); onsetEst += (int) est.size();
            line << " | onsets " << hits << "/" << (int) ref.size() << " (" << (int) est.size() << " found)";
        }
        std::printf ("    %s %3.0f BPM  notes %3d  bars [notes/hpss] %s\n", id.toRawUTF8(), bpm, (int) heard.notes.size(), line.toRawUTF8());
    }
    report.add ("notes_loops_chord_acc_basic_pitch", sr, barsJudged > 0 ? (double) rightNotes / barsJudged : 0.0, 0.70, false);
    report.info ("notes_loops_chord_acc_hpss", sr, barsJudged > 0 ? (double) rightHpss / barsJudged : 0.0, 0.70);
    report.info ("notes_loops_bars_judged", sr, barsJudged, 0.0);
    const double op = onsetEst > 0 ? (double) onsetHits / onsetEst : 0.0, orc = onsetRef > 0 ? (double) onsetHits / onsetRef : 0.0;
    report.add ("notes_loops_onset_f", sr, op + orc > 0.0 ? 2.0 * op * orc / (op + orc) : 0.0, 0.8, false);   // AL-05
}

//==============================================================================
// SQ-09: the Dimension expander alone. §1: its mono sum nulls against the dry mono sum to -90 dB. Also: the width it
// adds to a mono sound (info), the side it adds below 120 Hz (none: SQ-06's filter) and its on / off switch.
void dimension (Report& report)
{
    if (! report.wants ("dimension")) return;
    const double sr = 48000.0;
    const int n = (int) (2.0 * sr);
    std::mt19937 rng (5);
    std::uniform_real_distribution<float> u (-1.0f, 1.0f);
    // A stereo pad (a saw chord, noise on the right) and a mono bass + lead.
    juce::AudioBuffer<float> pad (2, n), bassLead (2, n);
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr;
        double saw = 0.0;
        for (double f : { 220.0, 277.18, 329.63 }) saw += 2.0 * (t * f - std::floor (t * f + 0.5));
        pad.setSample (0, i, (float) (0.15 * saw));
        pad.setSample (1, i, (float) (0.12 * saw) + 0.05f * u (rng));
        const float bl = (float) (0.4 * std::sin (2.0 * kPi * 55.0 * t) + 0.1 * (2.0 * (t * 880.0 - std::floor (t * 880.0 + 0.5))));
        bassLead.setSample (0, i, bl);
        bassLead.setSample (1, i, bl);
    }
    auto through = [&] (const juce::AudioBuffer<float>& in, bool dimOn)
    {
        Patch p = fxOff (Patch::defaults());
        set (p, P::OutMonoBass, 0.0f);
        set (p, P::DimOn, dimOn ? 1.0f : 0.0f);
        set (p, P::DimMix, 1.0f);
        set (p, P::DimDepth, 1.0f);
        juce::AudioBuffer<float> b (in);
        runFx (p, b, sr);
        return b;
    };

    {
        const auto wet = through (pad, true), dry = through (pad, false);
        double diff = 0.0, peak = 0.0;
        for (int i = 0; i < n; ++i)
        {
            const double a = wet.getSample (0, i) + wet.getSample (1, i), b = dry.getSample (0, i) + dry.getSample (1, i);
            diff = std::max (diff, std::abs (a - b));
            peak = std::max (peak, std::abs (b));
        }
        report.add ("dimension_mono_null_db", sr, db (diff / peak), -90.0);
    }
    {
        const auto wet = through (bassLead, true);
        std::vector<float> mid ((size_t) n), side ((size_t) n);
        for (int i = 0; i < n; ++i)
        {
            mid[(size_t) i] = 0.5f * (wet.getSample (0, i) + wet.getSample (1, i));
            side[(size_t) i] = 0.5f * (wet.getSample (0, i) - wet.getSample (1, i));
        }
        report.info ("dimension_side_added_db", sr, db (rms (side.data() + n / 2, n / 2) / rms (mid.data() + n / 2, n / 2)), 0.0);
        constexpr int len = 32768;
        const auto pm = powerSpectrum (mid.data() + n - len, len, hannWindow (len)), ps = powerSpectrum (side.data() + n - len, len, hannWindow (len));
        double m = 0.0, sd = 0.0;
        for (int k = 1; k * sr / len < 120.0; ++k) { m += pm[(size_t) k]; sd += ps[(size_t) k]; }
        report.add ("dimension_side_bass_db", sr, powDb (sd / m), -40.0);
    }
    {
        // On at 0.5 s, off at 1.0 s, under the held bass + lead: the 2 kHz high-passed side around each switch.
        Patch p = fxOff (Patch::defaults());
        set (p, P::DimMix, 1.0f);
        Patch eff;
        FxChain fx;
        fx.prepare (sr, 512);
        Transport tr;
        tr.sampleRate = sr;
        tr.playing = true;
        juce::AudioBuffer<float> b (bassLead);
        for (int pos = 0; pos < n; pos += 512)
        {
            set (p, P::DimOn, pos >= (int) (0.5 * sr) && pos < (int) (1.0 * sr) ? 1.0f : 0.0f);
            applyMacros (p, eff);
            tr.ppqAtStart = pos / tr.samplesPerBeat();
            fx.process (b.getWritePointer (0, pos), b.getWritePointer (1, pos), std::min (512, n - pos), eff, tr);
        }
        double steady = 0.0, around = 0.0;
        Svf h[2];
        for (auto& f : h) f.set (prewarp (2000.0f, sr), 1.41421356f);
        for (int i = 0; i < n; ++i)
        {
            const float side = 0.5f * (b.getSample (0, i) - b.getSample (1, i));
            const float y = h[1].tick (h[0].tick (side).hp).hp;
            const double t = i / sr;
            if (t > 0.6 && t < 0.95) steady = std::max (steady, (double) std::abs (y));   // most of the on-time: the slow
                                                                                            // modulation's peaks included
            if ((t > 0.45 && t < 0.6) || (t > 0.95 && t < 1.1)) around = std::max (around, (double) std::abs (y));
        }
        report.add ("dimension_switch_over_steady_db", sr, db (around / steady), 1.0);   // no burst beyond what it adds anyway
    }
}

//==============================================================================
// §1 CPU (SQ-12): 16 voices x 7-voice unison saws with the default effects (reverb), 10 s at 48 kHz, as a share of real
// time on one core of this machine; the median of three runs. (The target's 2x oversampled filter / drive comes with
// SQ-11.)
void cpu (Report& report)
{
    if (! report.wants ("cpu")) return;
    const double sr = 48000.0;
    Patch p = Patch::defaults();
    set (p, P::ATable, (float) archetypes::Analog);
    set (p, P::APos, archetypes::pos::saw);
    set (p, P::AUnison, 7.0f);
    set (p, P::AmpS, 1.0f);
    set (p, P::PatchLevel, -18.0f);
    RenderSpec spec;
    spec.sampleRate = sr;
    for (int i = 0; i < SynthEngine::kMaxVoices; ++i) spec.notes.push_back ({ 0.0, 10.0, 40 + 2 * i, 0.7f });
    spec.seconds = 0.5;
    (void) offline::render (p, spec);                   // warm the tables and caches
    spec.seconds = 10.0;
    std::vector<double> runs;
    for (int k = 0; k < 3; ++k)
    {
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        (void) offline::render (p, spec);
        runs.push_back (juce::Time::getMillisecondCounterHiRes() - t0);
    }
    std::sort (runs.begin(), runs.end());
    report.add ("cpu_16v_unison7_pct", sr, runs[1] / 10000.0 * 100.0, 30.0);

    // SQ-12: the reverb alone (Hall, 2.5 s, full mix) on 10 s of noise, engine 3 against engine 4 (SQ-08).
    for (int engine : { 3, 4 })
    {
        Patch rp = fxOff (Patch::defaults());
        set (rp, P::RevOn, 1.0f);
        set (rp, P::RevMix, 0.5f);
        rp[P::EngineVersion] = (float) engine;
        Reverb rev;
        rev.prepare (sr, 64);
        rev.settle (rp);
        std::vector<float> l (64), r (64);
        std::mt19937 rng (9);
        std::uniform_real_distribution<float> u (-0.5f, 0.5f);
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        for (int pos = 0; pos < (int) (10.0 * sr); pos += 64)
        {
            for (int i = 0; i < 64; ++i) { l[(size_t) i] = u (rng); r[(size_t) i] = l[(size_t) i]; }
            rev.process (l.data(), r.data(), 64, rp);
        }
        report.info ("cpu_reverb_engine" + juce::String (engine) + "_pct", sr, (juce::Time::getMillisecondCounterHiRes() - t0) / 10000.0 * 100.0, 30.0);
    }

    // SQ-12: every factory sound (variation A after its guards, as the library keeps it) holding 16 notes for 3 s with
    // its effects, at Standard: the share of real time on this machine. The heaviest are listed (the profiling set).
    if (! report.wants ("cpu_factory")) return;
    struct Cost { double pct; juce::String name; Patch patch; };
    std::vector<Cost> costs;
    uint32_t seed = 1000;
    RenderSpec chord;
    chord.sampleRate = sr;
    chord.seconds = 3.0;
    for (int i = 0; i < SynthEngine::kMaxVoices; ++i) chord.notes.push_back ({ 0.0, 3.0, 36 + 3 * i, 0.8f });
    for (const auto& entry : presets::factoryPrompts())
    {
        GenerateOptions options;
        options.seed = ++seed;
        auto sounds = generator::generate (prompt::parse (entry.first, false), options);
        if (sounds.empty()) continue;
        auto& g = sounds.front();
        guards::run (g, 0);
        double best = 1.0e9;
        for (int k = 0; k < 2; ++k)
        {
            const double t0 = juce::Time::getMillisecondCounterHiRes();
            (void) offline::render (g.patch, chord);
            best = std::min (best, juce::Time::getMillisecondCounterHiRes() - t0);
        }
        costs.push_back ({ best / (chord.seconds * 1000.0) * 100.0, entry.first, g.patch });
    }
    std::sort (costs.begin(), costs.end(), [] (const Cost& a, const Cost& b) { return a.pct > b.pct; });
    for (size_t i = 0; i < std::min<size_t> (8, costs.size()); ++i)
        std::printf ("    %5.1f %%  %s\n", costs[i].pct, costs[i].name.toRawUTF8());
    report.add ("cpu_factory_worst_pct", sr, costs.empty() ? 0.0 : costs.front().pct, 30.0);
    report.info ("cpu_factory_median_pct", sr, costs.empty() ? 0.0 : costs[costs.size() / 2].pct, 30.0);

    // SEQ-2: four lanes each with its own part playing the heaviest factory sound - an engine at the lane's voice cap
    // (Chords 8, Bass 2, Arp 4, Free 4) holding that many notes, and its own effects - in 64-sample sub-blocks as the
    // processor renders them, at Standard: the share of real time for the four together.
    if (costs.empty()) return;
    Patch heavy;
    applyMacros (costs.front().patch, heavy);
    heavy[P::Quality] = 1.0f;                                                   // Standard
    struct Part { SynthEngine engine; FxChain fx; };
    auto lanes = std::make_unique<std::array<Part, vibe::kLanes>>();
    Transport t;
    t.sampleRate = sr;
    t.playing = true;
    for (int i = 0; i < vibe::kLanes; ++i)
    {
        auto& part = (*lanes)[(size_t) i];
        part.engine.prepare (sr, 64);
        part.engine.setVoiceLimit (vibe::partVoiceLimit (i));
        part.fx.prepare (sr, 64);
        part.fx.settle (heavy);
        for (int n = 0; n < vibe::partVoiceLimit (i); ++n)
            part.engine.noteOn (36 + 12 * (i % 3) + 3 * n, 0.8f, heavy);
    }
    std::array<float, 64> l {}, r {};
    const int total = (int) (3.0 * sr);
    double pct = 1.0e9;
    for (int run = 0; run < 3; ++run)                                           // the best of 3, as cpu_factory
    {
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        for (int pos = 0; pos < total; pos += 64)
            for (auto& part : *lanes)
            {
                l.fill (0.0f);                                                  // each part from silence (render adds)
                r.fill (0.0f);
                part.engine.render (l.data(), r.data(), 64, heavy, t);
                part.fx.process (l.data(), r.data(), 64, heavy, t);
            }
        pct = std::min (pct, (juce::Time::getMillisecondCounterHiRes() - t0) / 3000.0 * 100.0);
    }
    std::printf ("    lanes: 4 x %s\n", costs.front().name.toRawUTF8());
    report.add ("cpu_lanes_worst_pct", sr, pct, 30.0);
}

//==============================================================================
// GEN-04 spectral guards (generator_rules.json thresholds) over every factory prompt's four variations at the factory
// library's seeds: per guard, the sounds it applies to that fail it before its fixes and after them (info: the
// thresholds are tuned in GEN-07). The sounds a fix changed are listed.
void guardSurvey (Report& report)
{
    if (! report.wants ("guard")) return;
    const double sr = guards::testSpec (Role::Pad).sampleRate;
    std::array<int, guards::kNumGuards> applies {}, before {}, after {};
    int sounds = 0, renders = 0, lowered = 0, factoryChanged = 0;
    std::array<std::vector<double>, 4> featureValues;
    double worstPeak = -300.0;
    uint32_t seed = 1000;
    for (const auto& entry : presets::factoryPrompts())
    {
        GenerateOptions options;
        options.seed = ++seed;
        for (auto& g : generator::generate (prompt::parse (entry.first, false), options))
        {
            ++sounds;
            const auto generated = g.patch;
            const auto o = guards::run (g, 0);
            renders += o.renders;
            for (size_t f = 0; f < 4; ++f)
                if (std::isfinite (g.features[f])) featureValues[f].push_back (g.features[f]);
            if (g.label == "A" && g.patch.v != generated.v)
                ++factoryChanged;                        // the factory library keeps variation A
            // Clip, as AiService does it: after loudness matching. The peak is exact from the guard render's when that
            // was under the output's soft clip (Patch Level is a plain gain there); rendered otherwise.
            offline::matchLoudness (g.patch, g.role);
            if (guards::limitPeak (g) > 0.01f) { ++lowered; if (g.label == "A") ++factoryChanged; }
            const float predicted = g.guardPeakAt (g.patch[P::PatchLevel]);
            const double peak = std::isfinite (predicted) ? (double) predicted
                                                          : (double) offline::peakDb (offline::render (g.patch, guards::testSpec (g.role)));
            worstPeak = std::max (worstPeak, peak);
            for (int k = 0; k < guards::kNumGuards; ++k)
            {
                const auto b = guards::bit ((guards::Guard) k);
                if ((o.applicable & b) == 0) continue;
                ++applies[(size_t) k];
                if (o.failedBefore & b) ++before[(size_t) k];
                if (o.failedAfter & b) ++after[(size_t) k];
                // Listed: the sounds a fix changed, and those still failing a guard that rarely fails (mud and transient
                // fail on many by design of their thresholds: counted here, listed by GEN-07's tuning run).
                const bool common = k == (int) guards::Guard::Mud || k == (int) guards::Guard::Transient;
                if ((o.failedBefore & b) && (! (o.failedAfter & b) || ! common))
                    std::printf ("    %s %-11s %s %s (%s)\n", (o.failedAfter & b) ? "still" : "fixed", guards::name ((guards::Guard) k),
                                 entry.first.toRawUTF8(), g.label.toRawUTF8(), roleInfo()[(size_t) g.role].key);
            }
        }
    }
    for (int k = 0; k < guards::kNumGuards; ++k)
    {
        const juce::String name (guards::name ((guards::Guard) k));
        report.info ("guard_" + name + "_fail_before", sr, before[(size_t) k], 0.0);
        report.info ("guard_" + name + "_fail_after", sr, after[(size_t) k], 0.0);
        std::printf ("    %d sounds it applies to\n", applies[(size_t) k]);
    }
    report.info ("guard_renders_per_sound", sr, (double) renders / std::max (1, sounds), 2.0);
    // The diversity features' spread over these sounds (the z-score statistics in PatchGenerator.cpp come from here).
    static const char* featureNames[] { "log10 onset s", "log2 centroid Hz", "flux", "log10 decay s" };
    for (size_t f = 0; f < 4; ++f)
    {
        double mean = 0.0, var = 0.0;
        for (double v : featureValues[f]) mean += v;
        mean /= (double) std::max<size_t> (1, featureValues[f].size());
        for (double v : featureValues[f]) var += (v - mean) * (v - mean);
        std::printf ("    feature %-16s mean %8.4f  std %8.4f  (%d sounds)\n", featureNames[f], mean,
                     std::sqrt (var / (double) std::max<size_t> (1, featureValues[f].size())), (int) featureValues[f].size());
    }
    report.info ("guard_clip_lowered", sr, lowered, 0.0);
    // Factory presets the guards change (a fix or a level): the library's version goes up when this is not 0.
    report.info ("guard_factory_changed", sr, factoryChanged, 0.0);
    report.add ("guard_clip_worst_peak_db", sr, worstPeak, guards::kPeakMaxDb);
    std::printf ("    %d sounds\n", sounds);
}

//==============================================================================
// GEN-05 over every factory prompt through AiService::run, with the plugin's own seed (the prompt's hash): the loudness of
// B-D against A on their role phrase (generator_rules: within 1 dB of A; a sibling too spiky to reach A stays under it,
// counted apart), the guard render's peak (clip guard: -1 dBFS), the variations still too close to another (< 0.41) or
// too far from A (> 2.5) in the diversity feature space after the generator's retry, and the generation time (§1: 4
// variants including guards under 600 ms on an M1; this machine's numbers).
void variations (Report& report)
{
    if (! report.wants ("gen")) return;
    double worstSpread = 0.0, quietest = 0.0, worstPeak = -300.0;
    juce::String worstPrompt, quietestPrompt, peakPrompt;
    int over = 0, prompts = 0, close = 0, far = 0, measured = 0, heldCount = 0;
    std::vector<std::vector<GeneratedPatch>> sets;       // each prompt's A-D, for the "too far" limit's derivation
    std::vector<juce::String> setPrompts;                // and its prompt
    std::vector<float> nearest;                          // each measured B-D's distance to its closest earlier variation
    std::vector<double> times;
    double slowestMs = 0.0;
    juce::String slowestPrompt;
    for (const auto& entry : presets::factoryPrompts())
    {
        AiService::Request req;
        req.prompt = entry.first;
        req.current = Patch::defaults();
        req.seed = (uint32_t) entry.first.hashCode() == 0 ? 1u : (uint32_t) entry.first.hashCode();   // AiService::generate
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        const auto r = AiService::run (req);
        times.push_back (juce::Time::getMillisecondCounterHiRes() - t0);
        if (times.back() >= slowestMs) { slowestMs = times.back(); slowestPrompt = entry.first; }
        for (const auto& g : r.variants)
        {
            const double peak = offline::peakDb (offline::render (g.patch, guards::testSpec (g.role)));
            if (peak > worstPeak) { worstPeak = peak; peakPrompt = entry.first + " " + g.label; }
        }
        if (r.variants.size() != 4 || r.parsed.multi) continue;
        ++prompts;
        sets.push_back (r.variants);
        setPrompts.push_back (entry.first);
        // B-D against A; a sibling under A whose peak (phrase or guard render) sits at the -1.1 dBFS ceiling is held there.
        float a = 0.0f, lo = 1000.0f, spread = 0.0f;
        bool miss = false, held = false;
        juce::String detail;
        for (size_t v = 0; v < r.variants.size(); ++v)
        {
            const auto& g = r.variants[v];
            const auto phrase = offline::phraseFor (g.role);
            const auto audio = offline::render (g.patch, phrase);
            const float l = offline::loudnessDb (audio, phrase.sampleRate);
            const float peak = std::max (offline::peakDb (audio), offline::peakDb (offline::render (g.patch, guards::testSpec (g.role))));
            detail << g.label << " " << juce::String (l, 1) << " LU (peak " << juce::String (peak, 1) << ")  ";
            if (v == 0) a = l;
            lo = std::min (lo, l);
            if (v > 0 && std::abs (l - a) > 1.0f)
            {
                if (l < a && peak >= guards::kPeakMaxDb - 0.25f) held = true;
                else { miss = true; spread = std::max (spread, std::abs (l - a)); }
            }
        }
        heldCount += held ? 1 : 0;
        if (miss)
        {
            ++over;
            std::printf ("    %s: %s\n", entry.first.toRawUTF8(), detail.toRawUTF8());
        }
        if (spread > worstSpread) { worstSpread = spread; worstPrompt = entry.first; }
        if (lo < quietest) { quietest = lo; quietestPrompt = entry.first; }
        for (size_t v = 1; v < 4; ++v)
        {
            const float fromA = generator::featureDistance (r.variants[v], r.variants[0]);
            if (! std::isfinite (fromA)) continue;
            ++measured;
            float closest = 1.0e9f;
            for (size_t u = 0; u < v; ++u) closest = std::min (closest, generator::featureDistance (r.variants[v], r.variants[u]));
            close += closest < generator::kMinDistance ? 1 : 0;
            far += fromA > generator::kMaxDistanceFromA ? 1 : 0;
            nearest.push_back (closest);
        }
    }
    report.add ("gen_ab_loudness_off_a_worst_db", 44100.0, worstSpread, 1.0);
    std::printf ("    %s\n", worstPrompt.toRawUTF8());
    report.add ("gen_ab_loudness_over_1db", 44100.0, over, 0.0);
    std::printf ("    of %d prompts\n", prompts);
    report.info ("gen_ab_loudness_held_by_peak", 44100.0, heldCount, 0.0);   // a spiky sibling under A at -1.1 dBFS
    report.info ("gen_ab_loudness_quietest_lu", 44100.0, quietest, offline::kTargetLoudness);
    std::printf ("    %s\n", quietestPrompt.toRawUTF8());
    report.add ("gen_ab_guard_peak_worst_db", 48000.0, worstPeak, guards::kPeakMaxDb);
    std::printf ("    %s\n", peakPrompt.toRawUTF8());
    report.info ("gen_ab_diversity_too_close", 48000.0, close, 0.0);
    report.info ("gen_ab_diversity_too_far", 48000.0, far, 0.0);
    std::printf ("    of %d variations B-D\n", measured);
    // GEN-07b: the "too far" limit derived from today's factory sounds. generator_rules gives 2.5 without a derivation; on
    // the guard render it was used with before GEN-07 (testSpec and kStd as of 6135bcc^, today's patches; a one-off probe), it
    // sat at the 44.9th percentile of the distances between variations of different prompts (16852 of 37536 pairs). The same
    // percentile today, with the generator's z-scores, is the candidate limit; the limit moves only when the candidate's 90 %
    // interval leaves out the current one (2026-11-03: 2.59, bootstrap over the prompts 2.47-2.70, so 2.5 stays).
    // GEN-07c: the 90 % interval is a bootstrap over the prompts (1000 resamples with replacement, fixed seed; pairs of a
    // prompt with its own copy left out), printed with the limit and in the _lo / _hi rows. After its decay fix and the
    // refreshed z-scores: 2.43, interval 2.25-2.61, so 2.5 stays (main before it: 2.59, 2.41-2.73 on 200 resamples).
    const size_t numSets = sets.size();
    std::vector<std::vector<float>> between (numSets * numSets);   // [i * numSets + j], i < j: the finite distances
    for (size_t i = 0; i < numSets; ++i)
        for (size_t j = i + 1; j < numSets; ++j)
            for (const auto& a : sets[i])
                for (const auto& b : sets[j])
                    if (const float d = generator::featureDistance (a, b); std::isfinite (d))
                        between[i * numSets + j].push_back (d);
    auto percentile = [] (std::vector<float>& v, double q)        // reorders v
    {
        const double at = q * (double) (v.size() - 1);
        const auto lo = (std::ptrdiff_t) at;
        std::nth_element (v.begin(), v.begin() + lo, v.end());
        const double below = v[(size_t) lo];
        const double above = lo + 1 < (std::ptrdiff_t) v.size() ? (double) *std::min_element (v.begin() + lo + 1, v.end()) : below;
        return below + (above - below) * (at - (double) lo);
    };
    std::vector<float> unrelated;
    for (const auto& d : between)
        unrelated.insert (unrelated.end(), d.begin(), d.end());
    if (! unrelated.empty())
    {
        const size_t pairs = unrelated.size();
        report.info ("gen_ab_diversity_far_limit", 48000.0, percentile (unrelated, 0.449), generator::kMaxDistanceFromA);
        std::mt19937 rng (0x07c);
        std::uniform_int_distribution<size_t> any (0, numSets - 1);
        std::vector<float> limits, resampled;
        std::vector<size_t> pick (numSets);
        for (int b = 0; b < 1000; ++b)
        {
            for (auto& k : pick) k = any (rng);
            resampled.clear();
            for (size_t x = 0; x < numSets; ++x)
                for (size_t y = x + 1; y < numSets; ++y)
                    if (pick[x] != pick[y])
                    {
                        const auto& d = between[std::min (pick[x], pick[y]) * numSets + std::max (pick[x], pick[y])];
                        resampled.insert (resampled.end(), d.begin(), d.end());
                    }
            if (! resampled.empty())
                limits.push_back ((float) percentile (resampled, 0.449));
        }
        if (! limits.empty())
        {
            const double lo = percentile (limits, 0.05), hi = percentile (limits, 0.95);
            report.info ("gen_ab_diversity_far_limit_lo", 48000.0, lo, generator::kMaxDistanceFromA);
            report.info ("gen_ab_diversity_far_limit_hi", 48000.0, hi, generator::kMaxDistanceFromA);
            std::printf ("    44.9th percentile of %d distances between variations of %d prompts; 90 %% interval %.3f-%.3f: %s\n",
                         (int) pairs, (int) numSets, lo, hi,
                         lo <= generator::kMaxDistanceFromA && generator::kMaxDistanceFromA <= hi ? "the limit stays" : "move the limit");
        }
    }
    // GEN-07d: the "too close" limit, derived the same way. Too close means a variation is not a different sound from one
    // offered before it. The reference for "the same sound" is the patch played again: every note-on in the plugin draws new
    // voice randomness (oscillator phases, unison, drift; SynthEngine's seed counter), so the distance between a sound's
    // guard render and the same patch rendered with other voice seeds is what one preset gives on two keypresses. A sibling
    // closer than the 95th percentile of those replay distances (one in 20 replays goes further: the one-sided 5 % of the
    // 90 % intervals) cannot be told from a replay by these features. Not the distances between prompts (the reference
    // for "too far": unrelated sounds say nothing about the smallest change), nor between variations of one prompt (a
    // percentile of the distances being judged would flag that share of them whatever they are). Same bootstrap as above
    // (over the prompts, 1000 resamples, fixed seed).
    // 2026-11-04: 1.073, interval 0.857-1.371, so the rule would move the limit; the coordinator kept 0.35 (GEN-07d), no
    // re-roll. Two reasons. (1) 94 % of the replay distances squared is attack and decay (printed below the interval), and
    // one-off envelope probes showed the measurement, not the sound: two renders' 1 ms envelopes agree within 1-2 dB, but
    // both times hang on the envelope's loudest millisecond, which moves by hundreds of ms on a level rippling 1-5 dB
    // (unison beating, motion): a lead's attack 5 -> 258 ms, the arp bass B's maximum 483 -> 103 ms (decay 63 -> 444 ms).
    // (2) This row is a two-keypress noise floor (seed 1 against seeds 100-400), while the distances it would judge are all
    // taken on seed 1 (every guard render is a fresh engine), where much of that noise cancels between siblings. Follow-up:
    // make attack and decay read the same on a replay, then re-derive, measuring the siblings across seeds as well (B on
    // seed s against A on seed 1, beside A on seed s against A on seed 1). Re-rendering on the default seed gives every
    // stored feature exactly (checked once: largest distance 0).
    // GEN-07e (2026-11-05): the onset (10-50 %) replaced the attack and the decay starts at the onset's end (Guards.cpp);
    // printed below: how far onset and decay move on a replay, the variations that move furthest, and the siblings across
    // seeds. Before: attack / decay 95th percentile 0.552 / 0.346 log10 s, share 35 / 59 %, limit 1.073 (0.857-1.371).
    // After (kStd refreshed): 0.249 / 0.086, share 22 / 59 %, limit 0.411 (0.370-0.464), median replay 0.088; siblings
    // across seeds median 0.559 (0.545 on one seed). The interval leaves out 0.35, so the limit moved to 0.41; on the set
    // that makes, 0.408 (0.370-0.463); with a gate's gaps no longer ending the decay and kStd's decay 0.385, 0.411
    // (0.373-0.472), decay's largest replay change 0.32 log10 s (1.49 before).
    {
        static constexpr std::array<uint32_t, 4> kReplaySeeds { 100, 200, 300, 400 };   // apart: a chord's voices take s, s+1, s+2
        std::vector<std::vector<float>> replay (numSets);   // per prompt: its variations' distances from their replays
        std::array<double, 4> squared {};                   // each feature's part of the distances squared
        // GEN-07e: each variation's features on each replay seed (NaN where unmeasured), for the siblings across seeds, and
        // how far onset and decay move on a replay (log10 s).
        using Features = std::array<float, 4>;
        constexpr float nan = std::numeric_limits<float>::quiet_NaN();
        std::vector<std::array<std::array<Features, kReplaySeeds.size()>, 4>> heard (numSets);
        for (auto& prompt : heard) for (auto& variation : prompt) for (auto& f : variation) f.fill (nan);
        std::vector<float> onsetMoves, decayMoves;
        struct Jump { float distance; size_t prompt, variation; };
        std::vector<Jump> jumps;                            // each variation's farthest replay
        for (size_t i = 0; i < numSets; ++i)
            for (size_t v = 0; v < sets[i].size() && v < 4; ++v)
            {
                const auto& g = sets[i][v];
                if (! std::all_of (g.features.begin(), g.features.end(), [] (float f) { return std::isfinite (f); }))
                    continue;
                Patch p = g.patch;
                p[P::PatchLevel] = 0.0f;                     // as guards::run measured the features
                auto spec = guards::testSpec (g.role);
                Jump farthest { -1.0f, i, v };
                for (size_t k = 0; k < kReplaySeeds.size(); ++k)
                {
                    spec.seed = kReplaySeeds[k];
                    const auto m = guards::measure (offline::render (p, spec), spec);
                    GeneratedPatch again;
                    again.features = { m.logOnset, std::log2 (std::max (20.0f, m.centroidHz)), m.flux, m.logDecay };
                    if (const float d = generator::featureDistance (g, again); m.finite && std::isfinite (d))
                    {
                        heard[i][v][k] = again.features;
                        onsetMoves.push_back (std::abs (again.features[0] - g.features[0]));
                        decayMoves.push_back (std::abs (again.features[3] - g.features[3]));
                        farthest.distance = std::max (farthest.distance, d);
                        replay[i].push_back (d);
                        for (size_t f = 0; f < 4; ++f)       // that feature alone changed (featureDistance's z-scores)
                        {
                            GeneratedPatch one;
                            one.features = g.features;
                            one.features[f] = again.features[f];
                            const float part = generator::featureDistance (g, one);
                            squared[f] += (double) part * part;
                        }
                    }
                }
                if (farthest.distance >= 0.0f) jumps.push_back (farthest);
            }
        std::vector<float> same;
        for (const auto& d : replay)
            same.insert (same.end(), d.begin(), d.end());
        if (! same.empty())
        {
            const size_t replays = same.size();
            const double median = percentile (same, 0.5);
            const double derived = percentile (same, 0.95);
            report.info ("gen_ab_diversity_close_limit", 48000.0, derived, generator::kMinDistance);
            std::mt19937 rng (0x07d);
            std::uniform_int_distribution<size_t> any (0, numSets - 1);
            std::vector<float> limits, resampled;
            for (int b = 0; b < 1000; ++b)
            {
                resampled.clear();
                for (size_t x = 0; x < numSets; ++x)
                {
                    const auto& d = replay[any (rng)];
                    resampled.insert (resampled.end(), d.begin(), d.end());
                }
                if (! resampled.empty())
                    limits.push_back ((float) percentile (resampled, 0.95));
            }
            if (! limits.empty())
            {
                const double lo = percentile (limits, 0.05), hi = percentile (limits, 0.95);
                report.info ("gen_ab_diversity_close_limit_lo", 48000.0, lo, generator::kMinDistance);
                report.info ("gen_ab_diversity_close_limit_hi", 48000.0, hi, generator::kMinDistance);
                std::printf ("    95th percentile of %d replay distances (%d voice seeds, %d prompts); 90 %% interval %.3f-%.3f: %s\n",
                             (int) replays, (int) kReplaySeeds.size(), (int) numSets, lo, hi,
                             lo <= generator::kMinDistance && generator::kMinDistance <= hi ? "holds the limit" : "leaves out the limit");
            }
            const auto under = std::count_if (nearest.begin(), nearest.end(), [derived] (float d) { return d < derived; });
            std::printf ("    median replay %.3f; %d of %d B-D variations are closer than %.3f to one before them\n", median,
                         (int) under, (int) nearest.size(), derived);
            const double all = std::max (1.0e-12, squared[0] + squared[1] + squared[2] + squared[3]);
            std::printf ("    share of the replay distances squared: onset %.0f %%, centroid %.0f %%, flux %.0f %%, decay %.0f %%\n",
                         100.0 * squared[0] / all, 100.0 * squared[1] / all, 100.0 * squared[2] / all, 100.0 * squared[3] / all);
            report.info ("gen_ab_diversity_replay_onset_share_pct", 48000.0, 100.0 * squared[0] / all, 0.0);
            report.info ("gen_ab_diversity_replay_decay_share_pct", 48000.0, 100.0 * squared[3] / all, 0.0);
            // GEN-07e: how far onset and decay move on a replay, and the variations that move furthest.
            const double onsetMid = percentile (onsetMoves, 0.5), onset95 = percentile (onsetMoves, 0.95),
                         decayMid = percentile (decayMoves, 0.5), decay95 = percentile (decayMoves, 0.95);
            std::printf ("    replay change in log10 s (median / 95th / largest): onset %.3f / %.3f / %.3f, decay %.3f / %.3f / %.3f\n",
                         onsetMid, onset95, (double) *std::max_element (onsetMoves.begin(), onsetMoves.end()),
                         decayMid, decay95, (double) *std::max_element (decayMoves.begin(), decayMoves.end()));
            std::sort (jumps.begin(), jumps.end(), [] (const Jump& a, const Jump& b) { return a.distance > b.distance; });
            auto ms = [] (float logSeconds) { return std::isfinite (logSeconds) ? 1000.0 * std::pow (10.0, (double) logSeconds) : -1.0; };
            for (size_t j = 0; j < std::min<size_t> (6, jumps.size()); ++j)
            {
                const auto& jump = jumps[j];
                const auto& f = sets[jump.prompt][jump.variation].features;
                const auto& again = heard[jump.prompt][jump.variation];
                std::printf ("      %.2f %s %s: onset %.0f ms, replays %.0f / %.0f / %.0f / %.0f; decay %.0f ms, replays %.0f / %.0f / %.0f / %.0f\n",
                             jump.distance, setPrompts[jump.prompt].toRawUTF8(), sets[jump.prompt][jump.variation].label.toRawUTF8(),
                             ms (f[0]), ms (again[0][0]), ms (again[1][0]), ms (again[2][0]), ms (again[3][0]),
                             ms (f[3]), ms (again[0][3]), ms (again[1][3]), ms (again[2][3]), ms (again[3][3]));
            }
            // GEN-07e: siblings across seeds (GEN-07d's review). The generator compares siblings on their own guard renders,
            // all on the default seed, where part of the voice randomness is shared; a user hears B on another keypress
            // than A. So beside the default seed's nearest-sibling distance: B-D on each replay seed against the variations
            // before them on the default seed (the same comparison as a replay: A on seed s against A on the default seed).
            std::vector<float> sameSeed, acrossSeeds;
            int siblings = 0, sameUnder = 0, acrossUnder = 0, sameUnderNow = 0, acrossUnderNow = 0;
            for (size_t i = 0; i < numSets; ++i)
                for (size_t v = 1; v < sets[i].size() && v < 4; ++v)
                {
                    float oneSeed = std::numeric_limits<float>::infinity();
                    for (size_t u = 0; u < v; ++u) oneSeed = std::min (oneSeed, generator::featureDistance (sets[i][v], sets[i][u]));
                    if (! std::isfinite (oneSeed)) continue;
                    std::vector<float> perSeed;
                    for (size_t k = 0; k < kReplaySeeds.size(); ++k)
                    {
                        GeneratedPatch b;
                        b.features = heard[i][v][k];
                        float nearestOne = std::numeric_limits<float>::infinity();
                        for (size_t u = 0; u < v; ++u) nearestOne = std::min (nearestOne, generator::featureDistance (b, sets[i][u]));
                        if (std::isfinite (nearestOne)) { perSeed.push_back (nearestOne); acrossSeeds.push_back (nearestOne); }
                    }
                    if (perSeed.empty()) continue;
                    ++siblings;
                    sameSeed.push_back (oneSeed);
                    const double mid = percentile (perSeed, 0.5);
                    sameUnder += oneSeed < derived ? 1 : 0;
                    acrossUnder += mid < derived ? 1 : 0;
                    sameUnderNow += oneSeed < generator::kMinDistance ? 1 : 0;
                    acrossUnderNow += mid < generator::kMinDistance ? 1 : 0;
                }
            if (siblings > 0)
            {
                std::printf ("    nearest earlier sibling, median: default seed %.3f, B-D on seeds 100-400 %.3f (a replay %.3f)\n",
                             percentile (sameSeed, 0.5), percentile (acrossSeeds, 0.5), median);
                std::printf ("    of %d B-D: under %.3f %d (default seed) / %d (across seeds, median of 4); under %.2f %d / %d\n",
                             siblings, derived, sameUnder, acrossUnder, (double) generator::kMinDistance, sameUnderNow, acrossUnderNow);
            }
        }
    }
    std::sort (times.begin(), times.end());
    if (! times.empty())
    {
        // Section 1's 600 ms (M1) target: the maintainer accepted exceeding it on 2026-10-13 for SQ-11b's 4x accuracy (guard and
        // diversity renders play at the heard quality: ~840 ms worst, ~600 ms p95 on this M4). The row now guards against
        // regressions past that: 900 ms on this machine.
        report.add ("gen_4variants_ms", 44100.0, times.back(), 900.0);
        report.info ("gen_4variants_ms_p95", 44100.0, times[(size_t) std::min (times.size() - 1, (size_t) (0.95 * (double) times.size()))], 600.0);
        std::printf ("    over %d factory prompts, this machine; the slowest: %s\n", (int) times.size(), slowestPrompt.toRawUTF8());
    }
}

//==============================================================================
// B3: the CLAP judge (on demand: --only clap, ~3 minutes), with the AI pack built by tools/ml/build_ai_pack.py (build-dev/packs/AI; skipped
// without it). (1) Its own cost: a guard-length render per candidate, the log-mel, the encoders cold and warm, RAM.
// (2) The 10 golden prompts: today's A (Request::clap off: the generator before B3, bit for bit) against the judged A,
// both scored by the same judge after the guards and loudness matching (the text the judge uses: the parser's English
// description, averaged with the words as typed for an English prompt), plus the match with the typed words alone.
// (3) All factory prompts: the same comparison and the generation time, old and new interleaved on this machine.
juce::File builtPacks()
{
    return juce::File::getSpecialLocation (juce::File::currentExecutableFile)
               .getParentDirectory().getParentDirectory().getParentDirectory().getChildFile ("packs");
}

// Points the pack scanner at build-dev/packs and waits for its hashes; false (and why) without CLAP in it.
bool useBuiltPacks (juce::String& why)
{
    const auto packsDir = builtPacks();
    packs::setFolders ({ packsDir, packsDir.getChildFile ("none"), packsDir.getChildFile ("none.json"),
                         packsDir.getChildFile (".pack-hashes.json") });
    // The scanner hashes the large model files on a worker (the first time ~1 s; then from its hash cache).
    for (int wait = 0; packs::current().find ("ai") != nullptr && packs::current().checking() && wait < 1200; ++wait)
        juce::Thread::sleep (50);
    return ml::clap::available (&why);
}

void useNoPacks()
{
    const auto none = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("vf-sq-no-packs");
    packs::setFolders ({ none.getChildFile ("Packs"), none.getChildFile ("Expansions"),
                         none.getChildFile ("styles.user.json"), none.getChildFile (".pack-hashes.json") });
}

AiService::Request clapRequest (const juce::String& prompt, bool clap)
{
    AiService::Request req;
    req.prompt = prompt;
    req.current = Patch::defaults();
    req.seed = (uint32_t) prompt.hashCode() == 0 ? 1u : (uint32_t) prompt.hashCode();   // AiService::generate
    req.clap = clap;
    return req;
}

// The audio embedding of a sound as the judge hears it (its guard test render, loudness-normalised).
std::optional<ml::clap::Embedding> heard (const GeneratedPatch& g)
{
    const auto spec = guards::testSpec (g.role);
    auto audio = offline::render (g.patch, spec);
    if (const float loud = offline::loudnessDb (audio, spec.sampleRate); loud > -70.0f)
        audio.applyGain (juce::Decibels::decibelsToGain (juce::jlimit (-40.0f, 40.0f, offline::kTargetLoudness - loud)));
    const auto e = ml::clap::embedMels ({ ml::clap::melOf (audio) });
    if (e.empty()) return std::nullopt;
    return e.front();
}

// The text the judge scores a single-sound prompt against (match::textFor: the description, plus the typed words when
// English), as one unit embedding.
std::optional<ml::clap::Embedding> judgeText (const ParsedPrompt& parsed, const juce::String& text)
{
    if (parsed.sounds.empty()) return std::nullopt;
    const auto t = match::textFor (parsed.sounds.front(), text);
    auto a = ml::clap::embedText (t.described);
    if (! a) return std::nullopt;
    if (t.typed.isNotEmpty())
    {
        const auto b = ml::clap::embedText (t.typed);
        if (! b) return std::nullopt;
        double n = 0.0;
        for (size_t i = 0; i < a->size(); ++i) { (*a)[i] += (*b)[i]; n += (double) (*a)[i] * (*a)[i]; }
        for (auto& x : *a) x = (float) (x / std::sqrt (n));
    }
    return a;
}

// Today's A and the judged A of one prompt, both scored the same way (a fresh render each).
struct AbScore { float today = 0.0f, judged = 0.0f; bool same = false; };
std::optional<AbScore> scoreAb (const AiService::Result& today, const AiService::Result& judged, const juce::String& text)
{
    if (today.variants.empty() || judged.variants.empty()) return std::nullopt;
    const auto t = judgeText (judged.parsed, text);
    const auto a = heard (today.variants.front()), b = heard (judged.variants.front());
    if (! t || ! a || ! b) return std::nullopt;
    AbScore r;
    r.today = ml::clap::cosine (*a, *t);
    r.judged = ml::clap::cosine (*b, *t);
    const auto& pa = today.variants.front().patch.v;
    r.same = std::memcmp (pa.data(), judged.variants.front().patch.v.data(), sizeof (float) * pa.size()) == 0;
    return r;
}

// The process's memory: its footprint (what Activity Monitor shows; Core ML maps the weights from the pack, which this
// leaves out) and its resident size (mapped weights included, once paged in).
struct Memory { size_t footprint = 0, resident = 0; };
Memory memoryNow()
{
    task_vm_info_data_t info {};
    mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
    if (task_info (mach_task_self(), TASK_VM_INFO, (task_info_t) &info, &count) != KERN_SUCCESS) return {};
    return { (size_t) info.phys_footprint, (size_t) info.resident_size };
}

const char* const kGoldenPrompts[] {
    "dark rolling techno bass with acid squelch", "dreamy reggaeton pluck", "dark reggaeton in F# minor",
    "bajo reggaeton en la menor 95 bpm", "808 deslizante estilo drill", "pad oscuro sin reverb",
    "very bright punchy ukg stab 130 bpm", "metro boomin bells", "happy house chords", "not too distorted reese",
};

void clapJudge (Report& report)
{
    if (report.only.isEmpty() || ! report.wants ("clap")) return;     // on demand: --only clap (needs the built pack)
    struct Restore { ~Restore() { useNoPacks(); } } restore;
    juce::String why;
    if (! useBuiltPacks (why))
    {
        std::printf ("  clap: skipped (%s; build it with tools/ml/build_ai_pack.py)\n", why.toRawUTF8());
        return;
    }
    auto ms = [] { return juce::Time::getMillisecondCounterHiRes(); };

    // (1) Costs: renders per role at the heard quality and at Draft, the log-mel, the encoders cold and warm, RAM.
    {
        std::vector<juce::AudioBuffer<float>> clips;
        double heardMs = 0.0, draft = 0.0;
        int n = 0;
        for (const char* prompt : { "deep house bass", "supersaw lead", "warm pad", "trance pluck", "rhodes keys", "lazer chord stab" })
        {
            auto sounds = generator::generate (prompt::parse (prompt, false), {});
            for (int k = 0; k < 2 && k < (int) sounds.size(); ++k)
            {
                const auto& g = sounds[(size_t) k];
                const auto spec = guards::testSpec (g.role);
                double t0 = ms();
                clips.push_back (offline::render (g.patch, spec));
                heardMs += ms() - t0;
                Patch p = g.patch;
                set (p, P::Quality, 0.0f);
                t0 = ms();
                offline::render (p, spec);
                draft += ms() - t0;
                ++n;
            }
        }
        double t0 = ms();
        std::vector<std::vector<float>> mels;
        for (const auto& c : clips) mels.push_back (ml::clap::melOf (c));
        const double melMs = (ms() - t0) / (double) clips.size();
        ml::ModelHost::shared().unloadAll();
        const auto before = memoryNow();
        juce::String error;
        t0 = ms();
        ml::clap::embedText ("a warm pad", &error);
        const double textCold = ms() - t0;
        t0 = ms();
        ml::clap::embedText ("a dark techno bass", &error);
        const double textWarm = ms() - t0;
        t0 = ms();
        ml::clap::embedMels ({ mels.front() }, &error);
        const double audioCold = ms() - t0;
        t0 = ms();
        ml::clap::embedMels ({ mels.front() }, &error);
        const double audioOne = ms() - t0;
        t0 = ms();
        ml::clap::embedMels (mels, &error);
        const double audioAll = ms() - t0;
        const auto after = memoryNow();
        std::printf ("    %d renders: heard %.1f ms, draft %.1f ms each; log-mel %.1f ms; text cold %.0f / warm %.1f ms; "
                     "audio cold %.0f / 1 clip %.1f / %d clips %.1f ms; footprint +%.0f MB, resident +%.0f MB %s\n", n,
                     heardMs / n, draft / n, melMs, textCold, textWarm, audioCold, audioOne, (int) mels.size(), audioAll,
                     ((double) after.footprint - (double) before.footprint) / 1048576.0,
                     ((double) after.resident - (double) before.resident) / 1048576.0, error.toRawUTF8());
        report.info ("clap_cost_render_ms", 48000.0, heardMs / n, 0.0);
        report.info ("clap_cost_logmel_ms", 48000.0, melMs, 0.0);
        report.info ("clap_cost_text_ms", 48000.0, textWarm, 0.0);
        report.info ("clap_cost_audio_12_ms", 48000.0, audioAll * 12.0 / (double) std::max<size_t> (1, mels.size()), 0.0);
        report.info ("clap_cost_first_load_ms", 48000.0, textCold + audioCold, 0.0);
        report.info ("clap_ram_footprint_mb", 48000.0, ((double) after.footprint - (double) before.footprint) / 1048576.0, 0.0);
        report.info ("clap_ram_resident_mb", 48000.0, ((double) after.resident - (double) before.resident) / 1048576.0, 0.0);
    }

    // (2) Golden prompts.
    {
        int beats = 0, clear = 0, rawBeats = 0, same = 0;
        double oldSum = 0.0, newSum = 0.0;
        for (const char* text : kGoldenPrompts)
        {
            const auto old = AiService::run (clapRequest (text, false));
            const auto now = AiService::run (clapRequest (text, true));
            const auto ab = scoreAb (old, now, text);
            if (! ab) continue;
            same += ab->same ? 1 : 0;
            beats += ab->judged > ab->today ? 1 : 0;
            clear += ab->judged >= ab->today + 0.01f ? 1 : 0;
            oldSum += ab->today;
            newSum += ab->judged;
            // The typed words alone (Spanish too: CLAP's text encoder is English-only).
            const auto raw = ml::clap::embedText (text);
            const auto eo = heard (old.variants.front()), en = heard (now.variants.front());
            constexpr float none = std::numeric_limits<float>::quiet_NaN();
            const float ro = raw && eo ? ml::clap::cosine (*eo, *raw) : none, rn = raw && en ? ml::clap::cosine (*en, *raw) : none;
            rawBeats += rn > ro ? 1 : 0;
            const auto t = match::textFor (now.parsed.sounds.front(), text);
            const auto& a = now.variants.front();
            std::printf ("    %-44s today %.3f  judged %.3f %s | typed only %.3f -> %.3f | %s (%s) | \"%s\"%s\n", text, ab->today,
                         ab->judged, ab->judged > ab->today ? "beats" : (ab->same ? "same " : "     "), ro, rn, a.name.toRawUTF8(),
                         a.summary.toRawUTF8(), t.described.toRawUTF8(), t.typed.isEmpty() ? " (description only: Spanish or a negation)" : "");
        }
        report.add ("clap_golden_new_a_beats_old", 48000.0, beats, 8.0, false);
        std::printf ("    of 10 golden prompts (%d kept today's A)\n", same);
        report.info ("clap_golden_beats_by_0_01", 48000.0, clear, 8.0);
        report.info ("clap_golden_old_a_match_mean", 48000.0, oldSum / 10.0, 0.0);
        report.info ("clap_golden_new_a_match_mean", 48000.0, newSum / 10.0, 0.0);
        report.info ("clap_golden_typed_only_beats", 48000.0, rawBeats, 8.0);
    }

    // (3) Factory prompts: match, generation time (old and new interleaved), CLAP's share, diversity of B-D.
    {
        std::vector<double> oldTimes, newTimes;
        double slowest = 0.0, text = 0.0, render = 0.0, embed = 0.0, finish = 0.0;
        juce::String slowestPrompt;
        int prompts = 0, beats = 0, same = 0, single = 0, close = 0, far = 0, measured = 0, reused = 0, rendered = 0;
        double gain = 0.0, oldMean = 0.0, newMean = 0.0;
        for (const auto& entry : presets::factoryPrompts())
        {
            double t0 = ms();
            const auto old = AiService::run (clapRequest (entry.first, false));
            oldTimes.push_back (ms() - t0);
            oldMean += oldTimes.back();
            t0 = ms();
            const auto now = AiService::run (clapRequest (entry.first, true));
            newTimes.push_back (ms() - t0);
            newMean += newTimes.back();
            if (newTimes.back() >= slowest) { slowest = newTimes.back(); slowestPrompt = entry.first; }
            ++prompts;
            text += now.clapCosts.text;
            render += now.clapCosts.render;
            embed += now.clapCosts.embed;
            finish += now.clapCosts.finish;
            reused += now.clapCosts.reused;
            rendered += now.clapCosts.rendered;
            if (now.parsed.multi || old.variants.empty() || now.variants.size() != 4) continue;
            ++single;
            if (const auto ab = scoreAb (old, now, entry.first))
            {
                beats += ab->judged > ab->today ? 1 : 0;
                same += ab->same ? 1 : 0;
                gain += ab->judged - ab->today;
            }
            for (size_t v = 1; v < 4; ++v)
            {
                const float fromA = generator::featureDistance (now.variants[v], now.variants[0]);
                if (! std::isfinite (fromA)) continue;
                ++measured;
                float closest = 1.0e9f;
                for (size_t u = 0; u < v; ++u) closest = std::min (closest, generator::featureDistance (now.variants[v], now.variants[u]));
                close += closest < generator::kMinDistance ? 1 : 0;
                far += fromA > generator::kMaxDistanceFromA ? 1 : 0;
            }
        }
        std::sort (oldTimes.begin(), oldTimes.end());
        std::sort (newTimes.begin(), newTimes.end());
        auto p95 = [] (const std::vector<double>& t) { return t[(size_t) std::min (t.size() - 1, (size_t) (0.95 * (double) t.size()))]; };
        report.info ("clap_factory_new_a_beats_old", 48000.0, beats, (double) single);
        std::printf ("    of %d single-sound factory prompts (%d kept today's A; mean gain %+.3f)\n", single, same, gain / std::max (1, single));
        report.add ("clap_gen_ms", 44100.0, newTimes.back(), 1200.0);
        report.info ("clap_gen_ms_p95", 44100.0, p95 (newTimes), 1200.0);
        std::printf ("    over %d factory prompts with the AI pack, this machine; the slowest: %s\n", prompts, slowestPrompt.toRawUTF8());
        report.info ("clap_gen_old_ms", 44100.0, oldTimes.back(), 900.0);
        report.info ("clap_gen_old_ms_p95", 44100.0, p95 (oldTimes), 600.0);
        std::printf ("    the same prompts without CLAP, interleaved with the runs above; means %.0f ms -> %.0f ms\n",
                     oldMean / prompts, newMean / prompts);
        report.info ("clap_gen_cost_text_wait_ms", 48000.0, text / prompts, 0.0);
        report.info ("clap_gen_cost_render_ms", 48000.0, render / prompts, 0.0);
        report.info ("clap_gen_cost_embed_ms", 48000.0, embed / prompts, 0.0);
        report.info ("clap_gen_cost_final_ms", 48000.0, finish / prompts, 0.0);
        std::printf ("    per generation (means): %.1f sounds rendered for CLAP, %.1f delivered sounds kept their embedding\n",
                     (double) rendered / prompts, (double) reused / prompts);
        report.info ("clap_diversity_too_close", 48000.0, close, 0.0);
        report.info ("clap_diversity_too_far", 48000.0, far, 0.0);
        std::printf ("    of %d variations B-D\n", measured);
        // First generation after loading (models unloaded): what the first prompt of a session waits.
        ml::ModelHost::shared().unloadAll();
        const double t0 = ms();
        AiService::run (clapRequest ("warm analog pad", true));
        report.info ("clap_gen_first_ms", 44100.0, ms() - t0, 1200.0);
    }
}

} // namespace

//==============================================================================

int main (int argc, char** argv)
{

    juce::ScopedJuceInitialiser_GUI init;
    // Numbers that do not depend on what packs or styles.user.json this Mac has (F-02 review): an empty folder.
    {
        const auto none = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("vf-sq-no-packs");
        vf::packs::setFolders ({ none.getChildFile ("Packs"), none.getChildFile ("Expansions"),
                                 none.getChildFile ("styles.user.json"), none.getChildFile (".pack-hashes.json") });
    }
    Report report;
    juce::File out = juce::File::getSpecialLocation (juce::File::currentExecutableFile)
                         .getParentDirectory().getParentDirectory().getParentDirectory().getChildFile ("sq_report.csv");
    bool strict = false;
    juce::File proDoc;
    // Listening packs (LISTEN-01): --seed N reproduces a pack's A / B order; --replace-pack lets a writer replace a pack
    // already on disk. Read first, so they apply wherever they stand on the command line.
    for (int i = 1; i < argc; ++i)
    {
        const juce::String a (argv[i]);
        if (a == "--seed" && i + 1 < argc) vf::listening::options().seed = (uint32_t) juce::String (argv[i + 1]).getLargeIntValue();
        else if (a == "--replace-pack") vf::listening::options().replace = true;
    }
    for (int i = 1; i < argc; ++i)
    {
        const juce::String a (argv[i]);
        const juce::String next = i + 1 < argc ? juce::String (argv[i + 1]) : juce::String();
        if (a == "--out") { out = juce::File::getCurrentWorkingDirectory().getChildFile (next); ++i; }
        else if (a == "--only") { report.only = next; ++i; }
        else if (a == "--strict") strict = true;
        else if (a == "--seed") ++i;              // read above
        else if (a == "--replace-pack") {}        // read above
        else if (a == "--pro-doc") { proDoc = juce::File::getCurrentWorkingDirectory().getChildFile (next); ++i; }
        else if (a == "--render-hash")
        {
            // SQ-12: a fingerprint of every factory sound (A after its guards) holding 16 notes for 1 s at Draft, Standard
            // and HQ: an optimisation that keeps it keeps every sample bit for bit.
            uint64_t hash = 1469598103934665603ull;
            uint32_t seed = 1000;
            RenderSpec chord;
            chord.sampleRate = 48000.0;
            chord.seconds = 1.0;
            for (int n = 0; n < SynthEngine::kMaxVoices; ++n) chord.notes.push_back ({ 0.0, 0.7, 36 + 3 * n, 0.8f });
            for (const auto& entry : presets::factoryPrompts())
            {
                GenerateOptions options;
                options.seed = ++seed;
                auto sounds = generator::generate (prompt::parse (entry.first, false), options);
                if (sounds.empty()) continue;
                guards::run (sounds.front(), 0);
                for (int q = 0; q < 3; ++q)
                {
                    Patch p = sounds.front().patch;
                    set (p, P::Quality, (float) q);
                    const auto b = offline::render (p, chord);
                    for (int ch = 0; ch < b.getNumChannels(); ++ch)
                        for (int i = 0; i < b.getNumSamples(); ++i)
                        {
                            uint32_t bits;
                            const float v = b.getSample (ch, i);
                            std::memcpy (&bits, &v, 4);
                            hash = (hash ^ bits) * 1099511628211ull;
                        }
                }
            }
            std::printf ("%016llx\n", (unsigned long long) hash);
            return 0;
        }
        else if (a == "--gen-time")
        {
            // SQ-12: one prompt's generation time (ms, best of 3) with the set on engine 3 and on engine 4.
            const int repeats = juce::SystemStats::getEnvironmentVariable ("VF_GEN_REPEATS", "3").getIntValue();
            for (int engine : { 3, 4 })
            {
                double best = 1.0e9;
                for (int k = 0; k < repeats; ++k)
                {
                    AiService::Request req;
                    req.prompt = next;
                    req.current = Patch::defaults();
                    req.current[P::EngineVersion] = (float) engine;
                    req.seed = (uint32_t) next.hashCode() == 0 ? 1u : (uint32_t) next.hashCode();
                    const double t0 = juce::Time::getMillisecondCounterHiRes();
                    const auto r = AiService::run (req);
                    best = std::min (best, juce::Time::getMillisecondCounterHiRes() - t0);
                }
                std::printf ("engine %d: %.0f ms\n", engine, best);
            }
            return 0;
        }
        else if (a == "--b3-pack")
        {
            // B3 [ask]: blind A / B of the CLAP judge - each golden prompt's A as generated today (Request::clap off) and
            // as judged, over the reference clip, loudness-matched. ~/Music/VibeForge/Listening/B3. Needs the built pack.
            const auto folder = listening::packFolder ("B3");
            if (! listening::mayWrite (folder)) { std::printf ("B3 %s\n", listening::keptMessage (folder).toRawUTF8()); return 1; }
            juce::String why;
            if (! useBuiltPacks (why))
            {
                std::printf ("no CLAP in build-dev/packs (%s): run tools/ml/build_ai_pack.py\n", why.toRawUTF8());
                return 1;
            }
            juce::MidiFile midi;
            juce::FileInputStream in (vfHome().getChildFile ("References/reference_clip.mid"));
            if (! in.openedOk() || ! midi.readFrom (in)) return 1;
            midi.convertTimestampTicksToSeconds();
            const auto* track = midi.getTrack (0);
            RenderSpec spec;
            spec.sampleRate = 48000.0;
            spec.seconds = 28.0;
            for (int e = 0; e < track->getNumEvents(); ++e)
                if (const auto* ev = track->getEventPointer (e); ev->message.isNoteOn() && ev->noteOffObject != nullptr)
                    spec.notes.push_back ({ ev->message.getTimeStamp(), ev->noteOffObject->message.getTimeStamp() - ev->message.getTimeStamp(),
                                            ev->message.getNoteNumber(), ev->message.getFloatVelocity() });
            folder.createDirectory();
            for (const auto& old : folder.findChildFiles (juce::File::findFiles, false, "*.wav")) old.deleteFile();
            // Every prompt is judged first, so the A / B order is balanced over the pairs actually written (LISTEN-01).
            struct Made { const char* words; Patch today, judged; AbScore ab; };
            std::vector<Made> made;
            for (const char* words : kGoldenPrompts)
            {
                const auto today = AiService::run (clapRequest (words, false));
                const auto judged = AiService::run (clapRequest (words, true));
                if (const auto ab = scoreAb (today, judged, words))
                    made.push_back ({ words, today.variants.front().patch, judged.variants.front().patch, *ab });
            }
            // Balanced over the pairs that are scored: a "same" pair (the judge kept today's sound, identical audio) is
            // marked Same, so it plays today's sound on both letters and stays out of the count.
            const uint32_t kOrderSeed = listening::packSeed ("B3");
            std::vector<bool> same;
            for (const auto& m : made) same.push_back (m.ab.same);
            const auto todayIsA = listening::todayIsAScored (same, kOrderSeed);
            juce::String key ("pair,A,B,prompt,today_match,judged_match,same_sound\n");
            const int pairs = (int) made.size();
            for (int pair = 1; pair <= pairs; ++pair)
            {
                const auto& m = made[(size_t) (pair - 1)];
                const bool todayA = todayIsA[(size_t) (pair - 1)];
                for (int k = 0; k < 2; ++k)
                {
                    auto audio = offline::render ((k == 0) == todayA ? m.today : m.judged, spec);
                    pro::matchLoudness (audio, spec.sampleRate);
                    writeFloatWav (folder.getChildFile (juce::String (pair).paddedLeft ('0', 2) + (k == 0 ? " A.wav" : " B.wav")), audio, spec.sampleRate);
                }
                key << pair << "," << (todayA ? "today" : "judged") << "," << (todayA ? "judged" : "today") << ",\"" << m.words
                    << "\"," << juce::String (m.ab.today, 3) << "," << juce::String (m.ab.judged, 3) << "," << (m.ab.same ? "yes" : "no") << "\n";
            }
            folder.getChildFile (".key.csv").replaceWithText (key);
            folder.getChildFile ("README.txt").replaceWithText (
                "B3 listening pack (CLAP judge): for each of the 10 golden prompts, variation A as the generator makes it today "
                "and as the CLAP judge picks it (the best prompt match of 12 candidates), over the reference clip, loudness-matched "
                "to -18 LUFS. Which one sounds more like the prompt? The prompts are in .key.csv with the answers (hidden: "
                "Cmd-Shift-. in Finder); note your picks first. A pair that sounds the same is the same sound: the judge kept "
                "today's A there - mark it \"same\".\n\n"
                "01-10 in order: dark rolling techno bass with acid squelch; dreamy reggaeton pluck; dark reggaeton in F# minor; "
                "bajo reggaeton en la menor 95 bpm; 808 deslizante estilo drill; pad oscuro sin reverb; very bright punchy ukg "
                "stab 130 bpm; metro boomin bells; happy house chords; not too distorted reese.\n\n"
                + listening::orderNote (listening::scoredOnly (todayIsA, same), kOrderSeed, "today")
                + "Pairs that sound the same are left out of that count.\n");
            useNoPacks();
            std::printf ("%d pairs -> %s\n", pairs, folder.getFullPathName().toRawUTF8());
            return 0;
        }
        else if (a == "--a3-pack")
        {
            // A3 [ask]: blind A / B of the finishing chains - each prompt's sound with and without them, over the reference
            // clip, loudness-matched. ~/Music/VibeForge/Listening/A3.
            const auto folder = listening::packFolder ("A3");
            if (! listening::mayWrite (folder)) { std::printf ("A3 %s\n", listening::keptMessage (folder).toRawUTF8()); return 1; }
            std::vector<pro::Note> notes;
            juce::MidiFile midi;
            juce::FileInputStream in (vfHome().getChildFile ("References/reference_clip.mid"));
            if (! in.openedOk() || ! midi.readFrom (in)) return 1;
            midi.convertTimestampTicksToSeconds();
            const auto* track = midi.getTrack (0);
            RenderSpec spec;
            spec.sampleRate = 48000.0;
            spec.seconds = 28.0;
            for (int e = 0; e < track->getNumEvents(); ++e)
                if (const auto* ev = track->getEventPointer (e); ev->message.isNoteOn() && ev->noteOffObject != nullptr)
                    spec.notes.push_back ({ ev->message.getTimeStamp(), ev->noteOffObject->message.getTimeStamp() - ev->message.getTimeStamp(),
                                            ev->message.getNoteNumber(), ev->message.getFloatVelocity() });
            folder.createDirectory();
            for (const auto& old : folder.findChildFiles (juce::File::findFiles, false, "*.wav")) old.deleteFile();
            const char* prompts[] { "big 808 bass", "ballistic lead", "party pluck", "analog and lush pad", "darkest rhodes",
                                    "lazer chord stab", "warm house keys", "trance pluck" };
            // Every prompt is generated first, so the A / B order is balanced over the pairs actually written (LISTEN-01).
            struct Made { const char* words; Patch finished, before; };
            std::vector<Made> made;
            for (const char* words : prompts)
            {
                Patch p[2];
                bool ok = true;
                for (int k = 0; k < 2 && ok; ++k)
                {
                    GenerateOptions options;
                    options.seed = 7001;
                    options.finish = k == 0;
                    auto g = generator::generate (prompt::parse (words, false), options);
                    ok = ! g.empty();
                    if (! ok) break;
                    guards::run (g.front(), 0);
                    p[k] = g.front().patch;
                }
                if (ok) made.push_back ({ words, p[0], p[1] });
            }
            const uint32_t kOrderSeed = listening::packSeed ("A3");
            const auto beforeIsA = listening::todayIsA ((int) made.size(), kOrderSeed);
            juce::String key ("pair,A,B,prompt\n");
            const int pairs = (int) made.size();
            for (int pair = 1; pair <= pairs; ++pair)
            {
                const auto& m = made[(size_t) (pair - 1)];
                const bool beforeA = beforeIsA[(size_t) (pair - 1)];
                for (int k = 0; k < 2; ++k)
                {
                    auto audio = offline::render ((k == 0) == beforeA ? m.before : m.finished, spec);
                    pro::matchLoudness (audio, spec.sampleRate);
                    writeFloatWav (folder.getChildFile (juce::String (pair).paddedLeft ('0', 2) + (k == 0 ? " A.wav" : " B.wav")), audio, spec.sampleRate);
                }
                key << pair << "," << (beforeA ? "before" : "finished") << "," << (beforeA ? "finished" : "before") << "," << m.words << "\n";
            }
            folder.getChildFile (".key.csv").replaceWithText (key);
            folder.getChildFile ("README.txt").replaceWithText ("A3 listening pack (finishing chains): each pair is the same generated sound over the reference clip, "
                                                                "loudness-matched to -18 LUFS, with and without A3's finishing chain (low cut and tilt, glue, width, "
                                                                "room / delay). Which one sounds more finished? Answers in .key.csv (hidden: Cmd-Shift-. in Finder).\n\n"
                                                                + listening::orderNote (beforeIsA, kOrderSeed, "before"));
            std::printf ("%d pairs -> %s\n", pairs, folder.getFullPathName().toRawUTF8());
            return 0;
        }
        else if (a == "--a2-pack")
        {
            // A2 [ask]: blind A / B of analog life - the same generated sound with and without it (and the old random
            // oscillator starts), over the reference clip, loudness-matched. ~/Music/VibeForge/Listening/A2.
            const auto folder = listening::packFolder ("A2");
            if (! listening::mayWrite (folder)) { std::printf ("A2 %s\n", listening::keptMessage (folder).toRawUTF8()); return 1; }
            std::vector<pro::Note> notes;
            juce::MidiFile midi;
            juce::FileInputStream in (vfHome().getChildFile ("References/reference_clip.mid"));
            if (! in.openedOk() || ! midi.readFrom (in)) return 1;
            midi.convertTimestampTicksToSeconds();
            const auto* track = midi.getTrack (0);
            RenderSpec spec;
            spec.sampleRate = 48000.0;
            spec.seconds = 28.0;
            for (int e = 0; e < track->getNumEvents(); ++e)
                if (const auto* ev = track->getEventPointer (e); ev->message.isNoteOn() && ev->noteOffObject != nullptr)
                    spec.notes.push_back ({ ev->message.getTimeStamp(), ev->noteOffObject->message.getTimeStamp() - ev->message.getTimeStamp(),
                                            ev->message.getNoteNumber(), ev->message.getFloatVelocity() });
            folder.createDirectory();
            for (const auto& old : folder.findChildFiles (juce::File::findFiles, false, "*.wav")) old.deleteFile();
            const char* prompts[] { "big 808 bass", "ballistic lead", "party pluck", "analog and lush pad", "darkest rhodes", "lazer chord stab",
                                    "warm supersaw lead", "dark analog pad" };
            // Every prompt is generated first, so the A / B order is balanced over the pairs actually written (LISTEN-01).
            struct Made { const char* words; Patch life, flat; };
            std::vector<Made> made;
            for (const char* words : prompts)
            {
                GenerateOptions options;
                options.seed = 7001;
                auto g = generator::generate (prompt::parse (words, false), options);
                if (g.empty()) continue;
                guards::run (g.front(), 0);
                Patch life = g.front().patch, flat = life;
                life[P::EngineVersion] = 5.0f;
                flat[P::EngineVersion] = 5.0f;
                for (auto prm : { P::Drift, P::VoiceVariance, P::Warmth, P::UnisonStack }) flat[prm] = 0.0f;
                flat[P::APhase] = 0.0f; flat[P::BPhase] = 0.0f; flat[P::OscPhase] = 1.0f;     // before A2: random starts
                made.push_back ({ words, life, flat });
            }
            const uint32_t kOrderSeed = listening::packSeed ("A2");
            const auto beforeIsA = listening::todayIsA ((int) made.size(), kOrderSeed);
            juce::String key ("pair,A,B,prompt\n");
            const int pairs = (int) made.size();
            for (int pair = 1; pair <= pairs; ++pair)
            {
                const auto& m = made[(size_t) (pair - 1)];
                const bool beforeA = beforeIsA[(size_t) (pair - 1)];
                for (int k = 0; k < 2; ++k)
                {
                    auto audio = offline::render ((k == 0) == beforeA ? m.flat : m.life, spec);
                    pro::matchLoudness (audio, spec.sampleRate);
                    writeFloatWav (folder.getChildFile (juce::String (pair).paddedLeft ('0', 2) + (k == 0 ? " A.wav" : " B.wav")), audio, spec.sampleRate);
                }
                key << pair << ",\"" << (beforeA ? "before" : "analog life") << "\",\"" << (beforeA ? "analog life" : "before") << "\"," << m.words << "\n";
                std::printf ("  %02d %s\n", pair, m.words);
            }
            folder.getChildFile (".key.csv").replaceWithText (key);
            folder.getChildFile ("README.txt").replaceWithText (
                "A2 listening pack (analog life), " + juce::Time::getCurrentTime().formatted ("%Y-%m-%d") + "\n\n"
                "Each pair is the same generated sound over the reference clip, loudness-matched to -18 LUFS: one with A2's analog life\n"
                "(drift, voice variance, warmth, unison stack where the unison is wide, consistent oscillator starts), one as before.\n"
                "Note which one you prefer and why. Answers in .key.csv (hidden: Cmd-Shift-. in Finder).\n\n"
                + listening::orderNote (beforeIsA, kOrderSeed, "before"));
            std::printf ("%d pairs -> %s\n", pairs, folder.getFullPathName().toRawUTF8());
            return 0;
        }
        else if (a == "--variation-probe")
        {
            // A2: what makes generated sounds vary between two hits of the same note (PRO_GAP "variation").
            std::vector<pro::Note> notes;
            juce::MidiFile midi;
            juce::FileInputStream in (vfHome().getChildFile ("References/reference_clip.mid"));
            if (! in.openedOk() || ! midi.readFrom (in)) return 1;
            midi.convertTimestampTicksToSeconds();
            const auto* track = midi.getTrack (0);
            for (int e = 0; e < track->getNumEvents(); ++e)
                if (const auto* ev = track->getEventPointer (e); ev->message.isNoteOn() && ev->noteOffObject != nullptr)
                    notes.push_back ({ ev->message.getTimeStamp(), ev->noteOffObject->message.getTimeStamp() - ev->message.getTimeStamp(), ev->message.getNoteNumber(), ev->message.getFloatVelocity() });
            const auto clip = pro::clipFrom (notes, 12.0);
            RenderSpec spec;
            spec.sampleRate = 48000.0;
            spec.seconds = 12.0;
            for (const auto& n : notes) if (n.start < 11.0) spec.notes.push_back ({ n.start, n.length, n.note, n.velocity });
            const std::pair<const char*, const char*> probes[] { { "big 808 bass", "bass" }, { "ballistic lead", "lead" }, { "party pluck", "pluck" },
                                                                 { "analog and lush pad", "pad" }, { "darkest rhodes", "keys" }, { "lazer chord stab", "stab" } };
            std::printf ("%-22s %8s %8s %8s %8s %8s %8s %8s\n", "prompt", "as is", "phase", "lfo", "both", "no mods", "fx off", "odd/even");
            for (const auto& [words, role] : probes)
            {
                GenerateOptions options;
                options.seed = 7001;
                auto g = generator::generate (prompt::parse (words, false), options);
                if (g.empty()) continue;
                guards::run (g.front(), 0);
                auto variation = [&] (Patch p)
                {
                    auto audio = offline::render (p, spec);
                    pro::matchLoudness (audio, spec.sampleRate);
                    return pro::measure (audio, spec.sampleRate, clip, role)[pro::Variation];
                };
                Patch base = g.front().patch, phase = base, lfo = base, both = base, none = base;
                for (auto* q : { &phase, &both }) { set (*q, P::OscPhase, 0.0f); set (*q, P::APhase, 0.0f); set (*q, P::BPhase, 0.0f); }
                for (auto* q : { &lfo, &both }) { set (*q, P::Lfo1Retrig, 1.0f); set (*q, P::Lfo2Retrig, 1.0f); }
                for (int slot = 0; slot < kNumModSlots; ++slot) none[modAmt (slot)] = 0.0f;
                auto dryVariation = [&] (Patch p)
                {
                    RenderSpec dry = spec;
                    dry.fx = false;
                    auto audio = offline::render (p, dry);
                    pro::matchLoudness (audio, spec.sampleRate);
                    return pro::measure (audio, spec.sampleRate, clip, role)[pro::Variation];
                };
                auto oddEvenAt = [&] (float warmth)
                {
                    Patch p = base;
                    p[P::Warmth] = warmth;
                    auto audio = offline::render (p, spec);
                    pro::matchLoudness (audio, spec.sampleRate);
                    return pro::measure (audio, spec.sampleRate, clip, role)[pro::OddEven];
                };
                std::printf ("%-22s %8.2f %8.2f %8.2f %8.2f %8.2f %8.2f   w0 %.1f w.5 %.1f w1 %.1f\n", words, variation (base), variation (phase), variation (lfo),
                             variation (both), variation (none), dryVariation (base), oddEvenAt (0.0f), oddEvenAt (0.5f), oddEvenAt (1.0f));
            }
            return 0;
        }
        else if (a == "--profile")
        {
            // SQ-12: render one factory prompt's sound (16 held notes, effects on) for 30 s of wall time, for a profiler.
            GenerateOptions options;
            auto sounds = generator::generate (prompt::parse (next, false), options);
            if (sounds.empty()) return 1;
            guards::run (sounds.front(), 0);
            RenderSpec chord;
            chord.sampleRate = 48000.0;
            chord.seconds = 3.0;
            for (int n = 0; n < SynthEngine::kMaxVoices; ++n) chord.notes.push_back ({ 0.0, 3.0, 36 + 3 * n, 0.8f });
            const double until = juce::Time::getMillisecondCounterHiRes() + 30000.0;
            int renders = 0;
            while (juce::Time::getMillisecondCounterHiRes() < until) { (void) offline::render (sounds.front().patch, chord); ++renders; }
            std::printf ("%d renders of 3 s\n", renders);
            return 0;
        }
        else { std::printf ("usage: VibeForgeSQ [--out file.csv] [--only test-prefix] [--strict] [--profile \"prompt\"]\n"); return 2; }
    }

    const double t0 = juce::Time::getMillisecondCounterHiRes();
    (void) Wavetables::get();
    aliasing (report);
    aliasingFmSync (report);
    glide (report);
    filters (report);
    clicks (report);
    unisonStart (report);
    monoSafety (report);
    reverb (report);
    squash (report);
    dimension (report);
    transientLayer (report);
    tuning (report);
    cpu (report);
    guardSurvey (report);
    variations (report);
    proGap (report, proDoc != juce::File() ? proDoc : out.getSiblingFile ("pro_gap.md"));
    notesHarness (report);
    clapJudge (report);

    int missed = 0;
    for (const auto& r : report.rows) missed += r.pass() ? 0 : 1;          // info rows always "pass"
    std::printf ("%d tests, %d miss their target, %.1f s -> %s\n", (int) report.rows.size(), missed,
                 (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0, out.getFullPathName().toRawUTF8());
    if (! report.write (out))
    {
        std::printf ("could not write %s\n", out.getFullPathName().toRawUTF8());
        return 1;
    }
    return strict && missed > 0 ? 1 : 0;
}
