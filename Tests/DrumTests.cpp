// PF-040: drum voices / engine (SPEC 10). Acceptance (10.2): offline renders at 44.1 / 48 / 96 kHz
// are finite and below 0 dBFS at default settings, measured decay times are within +-10 % of the
// set values at all three rates, and 64 hits in one block allocate nothing (voices steal oldest).
#include "TestHelpers.h"
#include "dsp/drums/DrumEngine.h"

using namespace vf;
using namespace vf::drums;
using namespace vftest;

namespace
{
    std::vector<float> renderHit (Row row, const KitParams& kit, double sr, double seconds, float velocity = 1.0f)
    {
        DrumEngine e;
        e.prepare (sr);
        e.setKit (kit);
        e.trigger (row, velocity);
        std::vector<float> out ((size_t) (seconds * sr), 0.0f);
        constexpr int block = 256;
        for (int pos = 0; pos < (int) out.size(); pos += block)
            e.render (out.data() + pos, nullptr, std::min (block, (int) out.size() - pos));
        return out;
    }

    // T60 of the tail from the energy decay curve (Schroeder backward integration, as for room
    // acoustics): EDC(t) = sum of x^2 from t to the end; a line is fitted to its level between -15
    // and -45 dB and extrapolated to 60 dB. Robust for noisy and metallic tails.
    double measureT60 (const std::vector<float>& x, double sr, double /*windowMs*/)
    {
        std::vector<double> edc (x.size() + 1, 0.0);
        for (size_t i = x.size(); i-- > 0;)
            edc[i] = edc[i + 1] + (double) x[i] * x[i];
        if (edc[0] <= 0.0) return -1.0;
        double st = 0, sd = 0, stt = 0, std2 = 0;
        int count = 0;
        const int step = std::max (1, (int) (0.0002 * sr));
        for (size_t i = 0; i < x.size(); i += (size_t) step)
        {
            const double level = 10.0 * std::log10 (edc[i] / edc[0] + 1.0e-30);
            if (level > -15.0) continue;
            if (level < -45.0) break;
            const double t = (double) i / sr;
            st += t; sd += level; stt += t * t; std2 += t * level;
            ++count;
        }
        if (count < 3) return -1.0;
        const double slope = (count * std2 - st * sd) / (count * stt - st * st);   // dB per second
        return slope < 0.0 ? -60.0 / slope * 1000.0 : -1.0;
    }

    const char* rowName (Row r)
    {
        static const char* names[] { "kick", "snare", "clap", "closed hat", "open hat", "perc" };
        return names[(int) r];
    }
}

class DrumTests final : public juce::UnitTest
{
public:
    DrumTests() : juce::UnitTest ("Drum engine (PF-040)", "Prismatic") {}

    void runTest() override
    {
        const KitParams kit;       // schema defaults

        beginTest ("every row at 44.1 / 48 / 96 kHz: finite, audible, below 0 dBFS at default settings");
        for (double sr : { 44100.0, 48000.0, 96000.0 })
            for (int r = 0; r < kRows; ++r)
            {
                const auto x = renderHit ((Row) r, kit, sr, 2.0);
                float peak = 0.0f;
                bool finite = true;
                for (auto v : x) { finite = finite && std::isfinite (v); peak = std::max (peak, std::abs (v)); }
                const auto what = juce::String (rowName ((Row) r)) + " @ " + juce::String (sr / 1000.0, 1) + " kHz";
                expect (finite, what + " finite");
                expect (peak > 0.05f && peak < 1.0f, what + " peak " + juce::String (peak, 3));
            }

        beginTest ("measured decay (tail T60) within +-10 % of the set value at all rates");
        for (double sr : { 44100.0, 48000.0, 96000.0 })
            for (int r = 0; r < kRows; ++r)
            {
                const auto row = (Row) r;
                const double set = rowDecayMs (kit, row);
                const double windowMs = row == Row::Kick ? 30.0 : (row == Row::Perc ? 6.0 : (row == Row::ClosedHat ? 1.5 : 4.0));
                const auto x = renderHit (row, kit, sr, set * 0.001 * 2.0 + 0.2);
                const double t60 = measureT60 (x, sr, windowMs);
                const auto what = juce::String (rowName (row)) + " @ " + juce::String (sr / 1000.0, 1) + " kHz: set "
                                + juce::String (set, 0) + " ms, measured " + juce::String (t60, 1) + " ms";
                logMessage (what);
                expect (t60 > 0.0 && std::abs (t60 - set) <= 0.1 * set, what);
            }

        beginTest ("snare modes, hat noise source and perc modes are all finite and bounded");
        for (auto mode : { SnareMode::Clap, SnareMode::Rim })
        {
            auto k = kit; k.snare.mode = mode;
            const auto x = renderHit (Row::Snare, k, 48000.0, 1.0);
            float peak = 0.0f; for (auto v : x) peak = std::max (peak, std::abs (v));
            expect (peak > 0.05f && peak < 1.0f, "snare mode " + juce::String ((int) mode) + " peak " + juce::String (peak, 3));
        }
        {
            auto k = kit; k.hat.source = HatSource::Noise;
            const auto x = renderHit (Row::OpenHat, k, 48000.0, 1.0);
            float peak = 0.0f; for (auto v : x) peak = std::max (peak, std::abs (v));
            expect (peak > 0.05f && peak < 1.0f, "noise hat peak " + juce::String (peak, 3));
        }
        for (auto mode : { PercMode::Rim, PercMode::Tom })
        {
            auto k = kit; k.perc.mode = mode; k.perc.freqHz = mode == PercMode::Tom ? 110.0f : 840.0f;
            const auto x = renderHit (Row::Perc, k, 48000.0, 1.0);
            float peak = 0.0f; for (auto v : x) peak = std::max (peak, std::abs (v));
            expect (peak > 0.05f && peak < 1.0f, "perc mode " + juce::String ((int) mode) + " peak " + juce::String (peak, 3));
        }

        beginTest ("the kick's pitch falls from start to end frequency (exponential)");
        {
            const double sr = 48000.0;
            const auto x = renderHit (Row::Kick, kit, sr, 0.6);
            // Frequency from the time between the first and last rising zero crossing in a window.
            auto frequency = [&] (double from, double to)
            {
                int first = -1, last = -1, crossings = 0;
                for (int i = (int) (from * sr) + 1; i < (int) (to * sr); ++i)
                    if (x[(size_t) i - 1] <= 0.0f && x[(size_t) i] > 0.0f)
                    {
                        if (first < 0) first = i;
                        last = i;
                        ++crossings;
                    }
                return crossings > 1 ? (crossings - 1) * sr / (double) (last - first) : 0.0;
            };
            const double early = frequency (0.0, 0.025), late = frequency (0.2, 0.38);
            expect (early > 100.0, "early " + juce::String (early, 1) + " Hz");
            expect (std::abs (late - kit.kick.endHz) < 3.0, "late " + juce::String (late, 1) + " Hz");
        }

        beginTest ("the closed hat chokes the open hat; a row's retrigger chokes its last hit; fadeAll ends everything");
        {
            DrumEngine e;
            e.prepare (48000.0);
            std::vector<float> buf (48000, 0.0f);
            e.trigger (Row::OpenHat, 1.0f);
            e.render (buf.data(), nullptr, 960);
            expectEquals (e.activeVoices(), 1);
            e.trigger (Row::ClosedHat, 1.0f);
            e.render (buf.data(), nullptr, 480);                  // 10 ms: the 3 ms choke is over
            expectEquals (e.activeVoices(), 1);
            e.trigger (Row::Kick, 1.0f);
            e.trigger (Row::Kick, 1.0f);
            e.render (buf.data(), nullptr, 480);
            expectEquals (e.activeVoices(), 2);                   // closed hat + the newest kick
            e.fadeAll (5.0f);
            e.render (buf.data(), nullptr, 480);
            expectEquals (e.activeVoices(), 0);
        }

        beginTest ("64 hits in one block: no allocation, at most 16 voices (oldest stolen)");
        {
            DrumEngine e;
            e.prepare (48000.0);
            std::vector<float> l (512, 0.0f), r (512, 0.0f);
            long allocations = 0;
            {
                ScopedAllocCount counter;
                for (int h = 0; h < 64; ++h)
                {
                    e.trigger ((Row) (h % kRows), 0.8f);
                    e.render (l.data() + (h * 8) % 504, r.data() + (h * 8) % 504, 8);
                }
                e.render (l.data(), r.data(), 512);
                allocations = counter.count();
            }
            expectEquals ((int) allocations, 0);
            expect (e.activeVoices() <= DrumEngine::kVoices);
            bool finite = true;
            for (size_t i = 0; i < l.size(); ++i) finite = finite && std::isfinite (l[i]) && std::isfinite (r[i]);
            expect (finite);
        }
    }
};

static DrumTests drumTests;
