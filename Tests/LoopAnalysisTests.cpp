// AL-05: groove and chords from audio. The acceptance uses 10 loops the maintainer picks (onset F >= 0.8, chords >= 70 %); these
// synthetic loops have known answers: the drum engine's hits with set micro-timing, the synth playing a progression.
#include "TestHelpers.h"
#if ! VF_HEADLESS
#include "PluginProcessor.h"
#endif
#include "analysis/LoopAnalysis.h"
#include "dsp/drums/DrumEngine.h"
#include "render/OfflineRenderer.h"

using namespace vf;

namespace
{
    struct Hit { double seconds; vibe::DrumVoice voice; float velocity; };

    juce::AudioBuffer<float> drumLoop (const std::vector<Hit>& hits, double seconds, double sr = 44100.0)
    {
        juce::AudioBuffer<float> out (2, (int) (seconds * sr));
        out.clear();
        for (const auto& h : hits)
        {
            drums::DrumEngine e;
            e.prepare (sr);
            const auto row = h.voice == vibe::DrumVoice::Kick ? drums::Row::Kick
                           : h.voice == vibe::DrumVoice::Snare ? drums::Row::Snare : drums::Row::ClosedHat;
            e.trigger (row, h.velocity);
            const int start = (int) std::lround (h.seconds * sr);
            std::vector<float> buf ((size_t) std::max (0, out.getNumSamples() - start));
            for (int pos = 0; pos < (int) buf.size(); pos += 256)
                e.render (buf.data() + pos, nullptr, std::min (256, (int) buf.size() - pos));
            for (int ch = 0; ch < 2; ++ch)
                out.addFrom (ch, start, buf.data(), (int) buf.size(), 0.6f);
        }
        return out;
    }

    // A saw pad playing triads, one per bar.
    juce::AudioBuffer<float> chordLoop (const std::vector<std::vector<int>>& progression, double bpm, double sr = 44100.0)
    {
        auto p = Patch::defaults();
        for (auto id : { P::DrvOn, P::SqOn, P::MfxOn, P::GfxOn, P::DlyOn, P::RevOn, P::PumpOn }) p[id] = 0.0f;
        p[P::APos] = 0.0f;
        p[P::FltCutoff] = 2500.0f;
        p[P::AmpA] = 0.01f; p[P::AmpS] = 1.0f; p[P::AmpR] = 0.05f;
        RenderSpec spec;
        spec.sampleRate = sr;
        const double bar = 240.0 / bpm;
        spec.seconds = bar * (double) progression.size();
        for (size_t b = 0; b < progression.size(); ++b)
            for (int note : progression[b])
                spec.notes.push_back ({ (double) b * bar, bar * 0.95, note, 0.7f });
        return offline::render (p, spec);
    }

    SampleData sample (juce::AudioBuffer<float> audio, double sr = 44100.0)
    {
        SampleData d;
        d.buffer = std::move (audio);
        d.sampleRate = sr;
        return d;
    }

    // Unique onset times (several voices on one hit count once), matched within 30 ms.
    float fMeasure (const std::vector<double>& truth, const std::vector<loops::Onset>& found)
    {
        std::vector<double> times;
        for (const auto& o : found)
            if (times.empty() || std::abs (o.seconds - times.back()) > 0.02) times.push_back (o.seconds);
        std::sort (times.begin(), times.end());
        int hit = 0;
        std::vector<bool> used (times.size(), false);
        for (double t : truth)
            for (size_t i = 0; i < times.size(); ++i)
                if (! used[i] && std::abs (times[i] - t) <= 0.03) { used[i] = true; ++hit; break; }
        const float precision = times.empty() ? 0.0f : (float) hit / (float) times.size();
        const float recall = truth.empty() ? 0.0f : (float) hit / (float) truth.size();
        return precision + recall > 0.0f ? 2.0f * precision * recall / (precision + recall) : 0.0f;
    }
}

class LoopAnalysisTests final : public juce::UnitTest
{
public:
    LoopAnalysisTests() : juce::UnitTest ("Groove and chords from audio (AL-05)", "Prismatic") {}

    void runTest() override
    {
        constexpr double bpm = 120.0, step = 0.125;          // a 1/16 at 120 BPM
        beginTest ("a drum loop: onsets, voices, the pattern and its micro-timing");
        {
            // Two bars: kick on 1 and 3 (and the "a" of 2), snare on 2 and 4 laid back 15 ms, hats on the 8ths.
            std::vector<Hit> hits;
            std::vector<double> truth;
            for (int bar = 0; bar < 2; ++bar)
            {
                const double b = bar * 2.0;
                for (int s : { 0, 7, 8 }) hits.push_back ({ b + s * step, vibe::DrumVoice::Kick, 1.0f });
                for (int s : { 4, 12 }) hits.push_back ({ b + s * step + 0.015, vibe::DrumVoice::Snare, 0.9f });
                for (int s = 0; s < 16; s += 2) hits.push_back ({ b + s * step, vibe::DrumVoice::ClosedHat, 0.6f });
            }
            for (const auto& h : hits)
                if (std::none_of (truth.begin(), truth.end(), [&] (double t) { return std::abs (t - h.seconds) < 0.02; }))
                    truth.push_back (h.seconds);
            const auto r = loops::analyse (sample (drumLoop (hits, 4.0)), bpm);
            expect (r.ok, r.error);
            expect (std::abs (r.bpm - 120.0) < 1.0e-6 && r.bars == 2, juce::String (r.bpm) + " BPM, " + juce::String (r.bars) + " bars");
            const float f = fMeasure (truth, r.onsets);
            expect (f >= 0.8f, "onset F-measure " + juce::String (f, 2));
            // Voices: the kicks and snares where they are.
            const auto& d = r.drums;
            for (int s : { 0, 7, 8, 16, 23, 24 }) expect (d.vel[(size_t) vibe::DrumVoice::Kick][(size_t) s] > 0, "kick at step " + juce::String (s));
            for (int s : { 4, 12, 20, 28 }) expect (d.vel[(size_t) vibe::DrumVoice::Snare][(size_t) s] > 0, "snare at step " + juce::String (s));
            int hats = 0;
            for (int s = 0; s < 32; s += 2) hats += d.vel[(size_t) vibe::DrumVoice::ClosedHat][(size_t) s] > 0 ? 1 : 0;
            expect (hats >= 12, juce::String (hats) + " of 16 hats");
            expect (d.enabled && d.length == 32);
            // The snare's 15 ms lay-back is the groove's.
            for (int s : { 4, 12 })
                expect (std::abs (r.groove.offsetMs[(size_t) s] - 15.0f) <= 4.0f, "snare step " + juce::String (s) + ": " + juce::String (r.groove.offsetMs[(size_t) s], 1) + " ms");
            expect (std::abs (r.groove.offsetMs[0]) <= 3.0f && r.swing < 0.1f, juce::String (r.groove.offsetMs[0], 1) + " ms, swing " + juce::String (r.swing, 2));
            expect (! r.hasChords, "no chords in a drum loop");
            logMessage (r.summary);
        }

        beginTest ("swing: hats on the 16ths, the odd ones late, read as swing (not as groove)");
        {
            std::vector<Hit> hits;
            const double late = 0.4 * 0.5 * step;           // swing 0.4 on the control: 25 ms
            for (int s = 0; s < 32; ++s)
                hits.push_back ({ s * step + ((s & 1) != 0 ? late : 0.0), vibe::DrumVoice::ClosedHat, 0.7f });
            for (int s : { 0, 8, 16, 24 }) hits.push_back ({ s * step, vibe::DrumVoice::Kick, 1.0f });
            const auto r = loops::analyse (sample (drumLoop (hits, 4.0)), bpm);
            expect (r.ok && std::abs (r.swing - 0.4f) <= 0.06f, "swing " + juce::String (r.swing, 2));
            for (int s = 1; s < 32; s += 2)
                expect (std::abs (r.groove.offsetMs[(size_t) s]) <= 4.0f, "step " + juce::String (s) + ": " + juce::String (r.groove.offsetMs[(size_t) s], 1));
        }

        beginTest ("a chord loop: one chord per bar, and the key");
        {
            // Am F C G, A3 area.
            const std::vector<std::vector<int>> prog { { 57, 60, 64 }, { 53, 57, 60 }, { 55, 60, 64 }, { 55, 59, 62 } };
            const auto r = loops::analyse (sample (chordLoop (prog, bpm)), bpm);
            expect (r.ok && r.hasChords && r.bars == 4, r.error);
            const int roots[] { 9, 5, 0, 7 };
            const bool minors[] { true, false, false, false };
            int right = 0;
            for (size_t b = 0; b < r.chords.size() && b < 4; ++b)
                right += r.chords[b].root == roots[b] && r.chords[b].isMinor() == minors[b] ? 1 : 0;
            expect (right >= 3, juce::String (right) + " of 4: " + r.summary);
            const bool aMinor = r.key == 9 && r.scale == theory::Scale::Minor, cMajor = r.key == 0 && r.scale == theory::Scale::Major;
            expect (aMinor || cMajor, r.summary);
            for (int b = 0; b < 4; ++b) expect (r.slots[(size_t) b] != vibe::kEmptySlot);
            expect (! r.hasDrums && ! r.drums.enabled && r.onsets.empty(), "a pad's attacks are not drums: " + r.summary);
            logMessage (r.summary);
        }

        beginTest ("drums and chords together: the separation keeps both");
        {
            std::vector<Hit> hits;
            std::vector<double> truth;
            for (int bar = 0; bar < 4; ++bar)
                for (int s : { 0, 4, 8, 12 })
                {
                    hits.push_back ({ bar * 2.0 + s * step, (s % 8) == 0 ? vibe::DrumVoice::Kick : vibe::DrumVoice::Snare, 1.0f });
                    truth.push_back (bar * 2.0 + s * step);
                }
            auto mix = drumLoop (hits, 8.0);
            const auto pad = chordLoop ({ { 57, 60, 64 }, { 53, 57, 60 }, { 55, 60, 64 }, { 55, 59, 62 } }, bpm);
            for (int ch = 0; ch < 2; ++ch)
                mix.addFrom (ch, 0, pad, ch, 0, std::min (mix.getNumSamples(), pad.getNumSamples()), 0.8f);
            const auto started = juce::Time::getMillisecondCounterHiRes();
            const auto r = loops::analyse (sample (std::move (mix)), bpm);
            const double took = juce::Time::getMillisecondCounterHiRes() - started;
            expect (took < 2000.0, "8 s loop read in " + juce::String (juce::roundToInt (took)) + " ms");
            logMessage ("8 s loop read in " + juce::String (juce::roundToInt (took)) + " ms");
            expect (r.ok && r.hasChords, r.summary);
            const float f = fMeasure (truth, r.onsets);
            expect (f >= 0.8f, "onset F-measure " + juce::String (f, 2) + ": " + r.summary);
            int right = 0;
            const int roots[] { 9, 5, 0, 7 };
            for (size_t b = 0; b < r.chords.size() && b < 4; ++b) right += r.chords[b].root == roots[b] ? 1 : 0;
            expect (right >= 3, r.summary);
            int voices = 0;
            for (int s = 0; s < 64; s += 4)
                voices += r.drums.vel[(size_t) (s % 8 == 0 ? vibe::DrumVoice::Kick : vibe::DrumVoice::Snare)][(size_t) s] > 0 ? 1 : 0;
            expect (voices >= 14, juce::String (voices) + " of 16 kicks and snares under the pad");
            logMessage (r.summary);
        }

        beginTest ("a loop that is not whole bars at the host's tempo is read at one it fits");
        {
            std::vector<Hit> hits;
            for (int s = 0; s < 32; s += 4) hits.push_back ({ s * 0.15, vibe::DrumVoice::Kick, 1.0f });   // 100 BPM
            const auto r = loops::analyse (sample (drumLoop (hits, 4.8)), 120.0);
            expect (r.ok && std::abs (r.bpm - 100.0) < 0.5 && r.bars == 2, juce::String (r.bpm, 2) + " BPM, " + juce::String (r.bars));
            const auto none = loops::analyse (sample (juce::AudioBuffer<float> (1, 100)), 120.0);
            expect (! none.ok && none.error.isNotEmpty());
        }

        beginTest ("a loop with a tail, at 48 kHz, mono: read at the host's tempo, the tail left out (review 2026-10-06 I4)");
        {
            std::vector<Hit> hits;
            for (int bar = 0; bar < 2; ++bar)
            {
                for (int s : { 0, 8 }) hits.push_back ({ bar * 2.0 + s * step, vibe::DrumVoice::Kick, 1.0f });
                for (int s : { 4, 12 }) hits.push_back ({ bar * 2.0 + s * step, vibe::DrumVoice::Snare, 0.9f });
                for (int s = 2; s < 16; s += 4) hits.push_back ({ bar * 2.0 + s * step, vibe::DrumVoice::ClosedHat, 0.6f });
            }
            for (const double tail : { 0.3, 1.2 })
            {
                const auto stereo = drumLoop (hits, 4.0 + tail, 48000.0);
                juce::AudioBuffer<float> mono (1, stereo.getNumSamples());
                mono.copyFrom (0, 0, stereo, 0, 0, stereo.getNumSamples());
                // A decaying echo of the last bar's hits rings into the tail (20 dB and more down).
                for (int i = 192000; i < mono.getNumSamples(); ++i)
                    mono.addSample (0, i, 0.05f * mono.getSample (0, i - 12000) * (float) std::exp (-(i - 192000) / 9600.0));
                const auto r = loops::analyse (sample (std::move (mono), 48000.0), bpm);
                expect (r.ok && std::abs (r.bpm - 120.0) < 1.0e-6 && r.bars == 2, juce::String (tail) + " s tail: " + r.summary);
                int right = 0;
                for (int b = 0; b < 2; ++b)
                {
                    right += r.drums.vel[(size_t) vibe::DrumVoice::Kick][(size_t) (b * 16 + 8)] > 0 ? 1 : 0;
                    right += r.drums.vel[(size_t) vibe::DrumVoice::Snare][(size_t) (b * 16 + 12)] > 0 ? 1 : 0;
                }
                expectEquals (right, 4, juce::String (tail) + " s tail: the second half of each bar on its steps: " + r.summary);
            }
        }

        beginTest ("the extracted groove is a groove file (SPEC 11.3) and the set keeps it as From loop");
        {
            vibe::Groove g;
            g.length = 32;
            g.swing = 0.36f;
            g.offsetMs[4] = 15.25f;
            g.offsetMs[31] = -7.5f;
            g.velocity[3] = 0.8f;
            const auto json = vibe::grooveToJson ({ "from_loop", "From loop", g });
            juce::String error;
            const auto back = vibe::parseGroove (json, &error);
            expect (back.has_value(), error);
            if (back)
            {
                expectEquals (back->groove.length, 32);
                expect (std::abs (back->groove.swing - 0.36f) < 1.0e-4f && std::abs (back->groove.offsetMs[4] - 15.25f) < 1.0e-4f
                        && std::abs (back->groove.offsetMs[31] + 7.5f) < 1.0e-4f && std::abs (back->groove.velocity[3] - 0.8f) < 1.0e-4f);
            }
            vibe::Sequencer s;
            s.loopGroove = g;
            s.grooveIndex = vibe::kLoopGroove;
            s.groove = g;
            const auto restored = vibe::sequencerFromXml (*vibe::toXml (s));
            expect (restored.grooveIndex == vibe::kLoopGroove && restored.groove.length == 32
                    && std::abs (restored.groove.offsetMs[4] - 15.25f) < 1.0e-4f && restored.loopGroove.active());
            // Another groove picked: the loop's stays in the set; a set without one has none.
            s.grooveIndex = 0;
            s.groove = vibe::builtInGrooves()[0].groove;
            const auto other = vibe::sequencerFromXml (*vibe::toXml (s));
            expect (other.grooveIndex == 0 && other.loopGroove.active());
            expect (! vibe::sequencerFromXml (*vibe::toXml (vibe::Sequencer {})).loopGroove.active());
        }

       #if ! VF_HEADLESS   // needs the processor (not in the headless build)
        beginTest ("the processor applies a loop: drum lane, From loop groove, Swing, key, chord track, Vibe on, Jam off");
        {
            std::vector<Hit> hits;
            for (int bar = 0; bar < 4; ++bar)
                for (int s : { 0, 4, 8, 12 })
                    hits.push_back ({ bar * 2.0 + s * step + (s == 4 || s == 12 ? 0.012 : 0.0), s % 8 == 0 ? vibe::DrumVoice::Kick : vibe::DrumVoice::Snare, 1.0f });
            auto mix = drumLoop (hits, 8.0);
            const auto pad = chordLoop ({ { 57, 60, 64 }, { 53, 57, 60 }, { 55, 60, 64 }, { 55, 59, 62 } }, bpm);
            for (int ch = 0; ch < 2; ++ch)
                mix.addFrom (ch, 0, pad, ch, 0, std::min (mix.getNumSamples(), pad.getNumSamples()), 0.8f);
            const auto r = loops::analyse (sample (std::move (mix)), bpm);
            expect (r.ok && r.hasDrums && r.hasChords, r.summary);

            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            auto value = [&proc] (const char* id) { return proc.getApvts().getRawParameterValue (id)->load(); };
            auto before = proc.getSequencer();
            before.drums.level = 0.55f;
            before.drums.lineText[0] = "kick*4";
            before.drums.lines[0] = vibe::compileLine ("kick*4").line;
            proc.setSequencer (before);
            proc.getApvts().getParameter ("vibe_jam")->setValueNotifyingHost (1.0f);
            const auto text = proc.applyLoop (r);
            expect (text == r.summary);
            const auto& s = proc.getSequencer();
            expect (s.drums.enabled && s.drums.length == 64 && s.drums.vel == r.drums.vel && std::abs (s.drums.level - 0.55f) < 1.0e-6f);
            expect (! s.drums.lines[0].active() && s.drums.lineText[0].isEmpty(), "the loop's grid replaces the pattern lines");
            expect (s.grooveIndex == vibe::kLoopGroove && s.groove == r.groove && s.loopGroove == r.groove);
            expect (s.numSlots == 4 && std::abs (s.slotBeats - 4.0f) < 1.0e-6f && s.slots == r.slots);
            expect (value ("vibe_on") > 0.5f && value ("pat_on") > 0.5f && value ("vibe_jam") < 0.5f);
            expectEquals (juce::roundToInt (value ("pat_source")), 1);
            expectEquals (juce::roundToInt (value ("vibe_key")), r.key);
            expectEquals (juce::roundToInt (value ("vibe_scale")), (int) r.scale);
            expect (std::abs (value ("pat_swing") - r.swing) < 1.0e-3f);
            // The set keeps it.
            juce::MemoryBlock state;
            proc.getStateInformation (state);
            auto otherOwner = std::make_unique<VibeForgeProcessor>(); auto& other = *otherOwner;
            other.setStateInformation (state.getData(), (int) state.getSize());
            expect (other.getSequencer().grooveIndex == vibe::kLoopGroove && other.getSequencer().drums.vel == r.drums.vel);
            // A failed read changes nothing.
            loops::Result failed;
            failed.error = "no hits or chords found";
            expect (proc.applyLoop (failed) == failed.error && proc.getSequencer() == s);
        }
       #endif
    }
};

static LoopAnalysisTests loopAnalysisTests;
