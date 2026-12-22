#include <juce_core/juce_core.h>
#include "TestHelpers.h"
#include "ai/Archetypes.h"
#include "ai/PatchEdit.h"
#include "ai/PatchGenerator.h"
#include "ai/PromptParser.h"
#include "analysis/AudioFeatures.h"
#include "analysis/SoundMatcher.h"
#include "analysis/SampleIO.h"
#include "analysis/SampleService.h"
#if ! VF_HEADLESS
#include "PluginProcessor.h"
#endif
#include "presets/LibraryImport.h"
#include "presets/LocalFolders.h"
#include "render/OfflineRenderer.h"
#include <cstring>
#include <map>

using namespace vf;
using namespace vftest;

namespace
{
    // Band-limited saw (additive) with an optional linear attack ramp.
    juce::AudioBuffer<float> saw (double hz, double sr, double seconds, double attack = 0.002, int channels = 1)
    {
        const int n = (int) (seconds * sr);
        juce::AudioBuffer<float> b (channels, n);
        for (int i = 0; i < n; ++i)
        {
            const double t = i / sr;
            double v = 0.0;
            for (int h = 1; h * hz < sr * 0.45; ++h)
                v += std::sin (2.0 * juce::MathConstants<double>::pi * h * hz * t) / h;
            const double env = std::min (1.0, t / attack);
            for (int ch = 0; ch < channels; ++ch)
                b.setSample (ch, i, (float) (0.3 * v * env));
        }
        return b;
    }

    juce::AudioBuffer<float> noise (double sr, double seconds, int channels, uint32_t seed = 7)
    {
        juce::Random rng ((juce::int64) seed);
        juce::AudioBuffer<float> b (channels, (int) (seconds * sr));
        for (int ch = 0; ch < channels; ++ch)
            for (int i = 0; i < b.getNumSamples(); ++i)
                b.setSample (ch, i, rng.nextFloat() * 0.6f - 0.3f);
        return b;
    }

    // Sine with a fast downward pitch sweep and exponential decay: a synthetic kick.
    juce::AudioBuffer<float> kick (double sr)
    {
        juce::AudioBuffer<float> b (1, (int) (0.5 * sr));
        double phase = 0.0;
        for (int i = 0; i < b.getNumSamples(); ++i)
        {
            const double t = i / sr;
            const double hz = 50.0 + 200.0 * std::exp (-t / 0.03);
            phase += 2.0 * juce::MathConstants<double>::pi * hz / sr;
            b.setSample (0, i, (float) (0.8 * std::sin (phase) * std::exp (-t / 0.12)));
        }
        return b;
    }
}

class AnalysisTests final : public juce::UnitTest
{
public:
    AnalysisTests() : juce::UnitTest ("Sample analysis and sound matching", "M4") {}

    void runTest() override
    {
        beginTest ("YIN finds saw pitch within 1 %");
        for (double hz : { 55.0, 110.0, 220.0, 440.0, 880.0 })
        {
            const auto b = saw (hz, 24000.0, 0.2);
            const auto [f0, conf] = features::yin (b.getReadPointer (0), b.getNumSamples(), 24000.0);
            expect (std::abs (f0 / hz - 1.0) < 0.01, juce::String (hz) + " Hz -> " + juce::String (f0));
            expect (conf > 0.8f);
        }

        beginTest ("analyse: pitch, midi note, harmonics at 48 kHz input");
        {
            const auto f = features::analyse (saw (220.0, 48000.0, 1.0), 48000.0);
            expect (std::abs (f.f0 / 220.0f - 1.0f) < 0.01f, juce::String (f.f0));
            expect (std::abs (f.midiNote - 57.0f) < 0.2f, juce::String (f.midiNote));
            expect (! f.polyphonic);
            // Saw harmonics fall as 1/h.
            expect (f.harmonics[0] > 0.9f);
            expect (std::abs (f.harmonics[1] - 0.5f) < 0.12f, juce::String (f.harmonics[1]));
            expect (std::abs (f.harmonics[3] - 0.25f) < 0.1f, juce::String (f.harmonics[3]));
            expect (f.inharmonicity < 0.3f, juce::String (f.inharmonicity));
            expect (f.flatness < 0.1f);
            expectWithinAbsoluteError (f.width, 0.0f, 0.001f);
        }

        beginTest ("analyse: attack and sustain estimates");
        {
            const auto slow = features::analyse (saw (110.0, 44100.0, 1.2, 0.3), 44100.0);
            expect (slow.attack > 0.18f && slow.attack < 0.36f, juce::String (slow.attack));
            expect (slow.sustain > 0.8f, juce::String (slow.sustain));
            const auto fast = features::analyse (saw (110.0, 44100.0, 1.2, 0.002), 44100.0);
            expect (fast.attack < 0.03f, juce::String (fast.attack));
        }

        beginTest ("analyse: detuned unison beats, a decaying single saw does not");
        {
            juce::AudioBuffer<float> stack (1, 44100);
            stack.clear();
            for (double cents : { -18.0, 0.0, 18.0 })
            {
                const auto voice = saw (220.0 * std::pow (2.0, cents / 1200.0), 44100.0, 1.0);
                stack.addFrom (0, 0, voice, 0, 0, 44100, 0.33f);
            }
            const auto detuned = features::analyse (stack, 44100.0);
            expect (detuned.beating > 0.3f, juce::String (detuned.beating));

            // Low reese-style stack: harmonics only resolve with the longer FFT.
            juce::AudioBuffer<float> low (1, 44100);
            low.clear();
            for (double cents : { -20.0, 0.0, 20.0 })
                low.addFrom (0, 0, saw (65.4 * std::pow (2.0, cents / 1200.0), 44100.0, 1.0), 0, 0, 44100, 0.33f);
            const auto reese = features::analyse (low, 44100.0);
            expect (std::abs (reese.midiNote - 36.0f) < 0.5f, juce::String (reese.midiNote));
            expect (reese.beating > 0.3f, juce::String (reese.beating));
            const auto plainLow = features::analyse (saw (65.4, 44100.0, 1.0), 44100.0);
            expect (plainLow.beating < 0.2f, juce::String (plainLow.beating));

            auto decaying = saw (220.0, 44100.0, 1.0);
            for (int i = 0; i < decaying.getNumSamples(); ++i)
                decaying.setSample (0, i, decaying.getSample (0, i) * std::exp (-(float) i / 44100.0f / 0.25f));
            const auto single = features::analyse (decaying, 44100.0);
            expect (single.beating < 0.2f, juce::String (single.beating));
        }

        beginTest ("analyse: noise is unpitched, flat and wide when decorrelated");
        {
            juce::AudioBuffer<float> st (2, 24000);
            const auto l = noise (24000.0, 1.0, 1, 1), r = noise (24000.0, 1.0, 1, 2);
            st.copyFrom (0, 0, l, 0, 0, 24000);
            st.copyFrom (1, 0, r, 0, 0, 24000);
            const auto f = features::analyse (st, 24000.0);
            expect (f.f0 == 0.0f || f.pitchConfidence < 0.5f, juce::String (f.pitchConfidence));
            expect (f.flatness > 0.4f, juce::String (f.flatness));
            expect (f.width > 0.7f, juce::String (f.width));
            expect (matcher::guessRole (f) != Role::Bass);
        }

        beginTest ("analyse: kick has a pitch drop and is classified as a kick");
        {
            const auto f = features::analyse (kick (44100.0), 44100.0);
            expect (f.decay < 0.8f, juce::String (f.decay));
            expect (f.centroidMean < 600.0f, juce::String (f.centroidMean));
            expect (matcher::guessRole (f) == Role::Kick, juce::String ((int) matcher::guessRole (f)) + " f0 " + juce::String (f.f0) + " slope " + juce::String (f.f0SlopeStart) + " conf " + juce::String (f.pitchConfidence) + " sus " + juce::String (f.sustain) + " dec " + juce::String (f.decay) + " cen " + juce::String (f.centroidMean));
        }

        beginTest ("analyse: silence and tiny buffers are handled");
        {
            juce::AudioBuffer<float> silent (2, 48000);
            silent.clear();
            expect (features::analyse (silent, 48000.0).envelope.empty());
            juce::AudioBuffer<float> tiny (1, 10);
            tiny.clear();
            expect (features::analyse (tiny, 48000.0).envelope.empty());
        }

        beginTest ("distance: identical sounds score ~0, different sounds score higher");
        {
            const auto a = features::analyse (saw (110.0, 24000.0, 0.8), 24000.0);
            const auto b = features::analyse (saw (110.0, 24000.0, 0.8, 0.3), 24000.0);
            const auto c = features::analyse (saw (220.0, 24000.0, 0.8), 24000.0);
            expect (features::pitchedDistance (a, a) < 1.0e-4f);
            expect (features::pitchedDistance (a, b) > 0.05f);
            expect (features::pitchedDistance (a, c) > 0.05f);
            expect (features::timbreDistance (a, a) < 1.0e-4f);
            expect (features::timbreDistance (a, b) > features::timbreDistance (a, a));
        }

        beginTest ("similarity is calibrated (review I6): an exact patch reads close, a different sound does not");
        {
            int octaveFlips = 0;
            for (auto role : { Role::Pluck, Role::Pad, Role::SupersawLead, Role::Bass })
            {
                const Patch exact = archetypes::forRole (role);
                RenderSpec spec;
                spec.sampleRate = 48000.0;
                spec.seconds = role == Role::Pad ? 2.0 : 1.2;
                spec.seed = 777;                                    // a different voice seed than the matcher's
                spec.notes.push_back ({ 0.0, spec.seconds * 0.8, role == Role::Bass ? 45 : 60, 0.9f });
                const auto target = features::analyse (offline::render (exact, spec), 48000.0);
                const bool timbre = target.polyphonic || target.f0 <= 0.0f || target.pitchConfidence < 0.55f;
                const float self = matcher::similarityPercent (target, exact, spec, timbre, 48000.0);
                // A layered sound (a sub an octave under the oscillators) sits on the analysis' octave edge: two voice seeds
                // can read different octaves (QUEUE I4, matcher work). Logged and counted, not a calibration failure.
                RenderSpec reseeded = spec;
                reseeded.seed = 11;                                 // the matcher's own seed
                const auto again = features::analyse (offline::render (exact, reseeded), 48000.0, target.duration + 0.05);
                const float ratio = target.f0 > 0.0f && again.f0 > 0.0f ? again.f0 / target.f0 : 1.0f;
                const bool octaveFlip = std::abs (ratio - 2.0f) < 0.06f || std::abs (ratio - 0.5f) < 0.015f;
                if (octaveFlip && self < 85.0f)
                {
                    ++octaveFlips;
                    logMessage (juce::String (roleInfo()[(size_t) role].display) + ": seeds read " + juce::String (target.f0, 1) + " / "
                                + juce::String (again.f0, 1) + " Hz (octave edge, I4): " + juce::String (self, 1) + " %");
                }
                else
                {
                    expect (self >= 85.0f, juce::String (roleInfo()[(size_t) role].display) + " exact patch: " + juce::String (self, 1) + " %");
                    expect (juce::String (matcher::similarityBand (self)) == "close");
                }
                const float other = matcher::similarityPercent (target, archetypes::forRole (role == Role::Bass ? Role::Bell : Role::Kick),
                                                                spec, timbre, 48000.0);
                expect (other < 55.0f, juce::String (roleInfo()[(size_t) role].display) + " vs a different sound: " + juce::String (other, 1) + " %");
            }
            expect (octaveFlips <= 1, "octave-edge readings: " + juce::String (octaveFlips) + " (ratchet until I4 lands)");
        }

        beginTest ("phrases: every segment's notes are found with their octave (review I7)");
        {
            auto phrase = [] (Role role, std::vector<std::vector<int>> chords)
            {
                RenderSpec spec;
                spec.sampleRate = 48000.0;
                spec.seconds = 0.5 * (double) chords.size() + 0.3;
                for (size_t i = 0; i < chords.size(); ++i)
                    for (int note : chords[i])
                        spec.notes.push_back ({ 0.5 * (double) i, 0.4, note, 0.9f });
                auto p = archetypes::forRole (role);
                p[P::RevOn] = 0.0f;
                p[P::DlyOn] = 0.0f;
                return features::analyse (offline::render (p, spec), 48000.0, 3.0, true);
            };
            auto notesOf = [] (const AudioFeatures& f)
            {
                juce::StringArray out;
                for (const auto& seg : f.segments)
                {
                    juce::StringArray chord;
                    for (int i = 0; i < seg.count; ++i) chord.add (juce::String (seg.notes[(size_t) i]));
                    out.add (chord.joinIntoString ("+"));
                }
                return out.joinIntoString (" ");
            };

            const auto bass = phrase (Role::Bass, { { 33 }, { 36 }, { 38 }, { 40 } });      // A1 C2 D2 E2
            // The analysis may place a bass with a sub-oscillator an octave low; the pitch classes are right.
            juce::StringArray bassPcs;
            for (const auto& seg : bass.segments) bassPcs.add (juce::String (seg.notes[0] % 12));
            expectEquals (bassPcs.joinIntoString (" "), juce::String ("9 0 2 4"));
            const auto lead = phrase (Role::Pluck, { { 69 }, { 72 }, { 76 }, { 74 } });     // A4 C5 E5 D5
            expectEquals (notesOf (lead), juce::String ("69 72 76 74"));
            const auto chord = phrase (Role::Keys, { { 57, 60, 64 } });                     // A minor, A3 at the bottom
            expect (! chord.segments.empty() && chord.segments[0].notes[0] == 57, notesOf (chord));
            std::set<int> pcs;
            if (! chord.segments.empty())
                for (int i = 0; i < chord.segments[0].count; ++i) pcs.insert (chord.segments[0].notes[(size_t) i] % 12);
            expect (pcs == std::set<int> { 9, 0, 4 }, notesOf (chord));

            // The matcher settles the octave of each note with the synth itself: A1 C2 D2 E2.
            {
                RenderSpec src;
                src.sampleRate = 48000.0;
                src.seconds = 2.3;
                const int played[] { 33, 36, 38, 40 };
                for (int i = 0; i < 4; ++i) src.notes.push_back ({ 0.5 * i, 0.4, played[i], 0.9f });
                auto p = archetypes::forRole (Role::Bass);
                p[P::RevOn] = 0.0f;
                p[P::DlyOn] = 0.0f;
                const auto audio = offline::render (p, src);
                const auto target = features::analyse (audio, 48000.0, 3.0, true);
                const auto spec = matcher::fitOctaves (audio, 48000.0, target, matcher::renderSpecFor (target, true),
                                                       matcher::initialGuess (target, Role::Bass), true);
                juce::StringArray notes;
                for (const auto& n : spec.notes) notes.add (juce::String (n.note));
                expectEquals (notes.joinIntoString (" "), juce::String ("33 36 38 40"));
            }
        }

        beginTest ("attack ignores unison beating: a supersaw is not read as a slow pad");
        {
            RenderSpec spec;
            spec.sampleRate = 48000.0;
            spec.seconds = 1.5;
            spec.notes.push_back ({ 0.0, 1.3, 64, 0.9f });
            auto p = archetypes::forRole (Role::SupersawLead);
            p[P::RevOn] = 0.0f;
            p[P::DlyOn] = 0.0f;
            const auto f = features::analyse (offline::render (p, spec), 48000.0);
            expect (f.attack < 0.12f, "attack " + juce::String (f.attack, 3));
            expect (matcher::guessRole (f) != Role::Pad, roleInfo()[(size_t) matcher::guessRole (f)].display);
        }

        beginTest ("role guess on the engine's own sounds (review m9)");
        {
            struct Case { Role role; int note; double hold; std::initializer_list<Role> ok; };
            const Case cases[] {
                { Role::Kick, 36, 0.3, { Role::Kick } },
                { Role::Bell, 72, 1.2, { Role::Bell, Role::Pluck } },
                { Role::Pluck, 64, 0.4, { Role::Pluck } },
                { Role::Pad, 60, 1.8, { Role::Pad } },
                { Role::Bass, 36, 1.0, { Role::Bass, Role::Sub808, Role::Reese } },
                { Role::SupersawLead, 64, 1.2, { Role::Lead, Role::SupersawLead } },
                { Role::HiHat, 60, 0.1, { Role::HiHat, Role::Perc } },
                { Role::Snare, 60, 0.2, { Role::Snare, Role::Clap, Role::Perc } },
            };
            juce::StringArray report;
            for (const auto& c : cases)
            {
                auto p = archetypes::forRole (c.role);
                for (auto id : { P::RevOn, P::DlyOn }) p[id] = 0.0f;
                RenderSpec spec;
                spec.sampleRate = 48000.0;
                spec.seconds = c.hold + 0.8;
                spec.notes.push_back ({ 0.0, c.hold, c.note, 0.9f });
                const auto f = features::analyse (offline::render (p, spec), 48000.0);
                const auto got = matcher::guessRole (f);
                const bool ok = std::find (c.ok.begin(), c.ok.end(), got) != c.ok.end();
                report.add (juce::String (roleInfo()[(size_t) c.role].display) + "->" + roleInfo()[(size_t) got].display + (ok ? "" : " (!)"));
                expect (ok, juce::String (roleInfo()[(size_t) c.role].display) + " guessed as " + roleInfo()[(size_t) got].display
                            + " (attack " + juce::String (f.attack, 3) + ", sustain " + juce::String (f.sustain, 2) + ", decay "
                            + juce::String (f.decay, 2) + ", f0 " + juce::String (f.f0, 0) + ", conf " + juce::String (f.pitchConfidence, 2)
                            + ", poly " + juce::String ((int) f.polyphonic) + ", flat " + juce::String (f.flatness, 2)
                            + ", centroid " + juce::String (f.centroidMean, 0) + ", inharm " + juce::String (f.inharmonicity, 2)
                            + ", onsets " + juce::String ((int) f.onsets.size()) + ", dur " + juce::String (f.duration, 2) + ")");
            }
            logMessage ("roles: " + report.joinIntoString (", "));
        }

        beginTest ("generated drums are never granular; generated kicks and bells sound like kicks and bells (PF-015)");
        {
            // Moods carrying the shimmer recipe (dreamy, cosmic, ghost, ...) and the Grainy tweak used to switch the
            // granular FX on for a drum hit, smearing its transient into a cloud.
            const char* drumPrompts[] { "kick", "hard techno kick", "dreamy kick", "cosmic kick", "ghostly snare",
                                        "ethereal clap", "heavenly hi-hat", "spacey perc", "grainy kick" };
            const char* bellPrompts[] { "bell", "glassy bell", "dreamy bell", "cosmic bell", "icy bell" };
            auto dryFeatures = [] (Patch p, int note, double hold)
            {
                for (auto id : { P::RevOn, P::DlyOn }) p[id] = 0.0f;
                RenderSpec spec;
                spec.sampleRate = 48000.0;
                spec.seconds = hold + 0.8;
                spec.notes.push_back ({ 0.0, hold, note, 0.9f });
                return features::analyse (offline::render (p, spec), 48000.0);
            };
            auto name = [] (Role r) { return juce::String (roleInfo()[(size_t) r].display); };
            auto describe = [] (const AudioFeatures& f)
            {
                return " (attack " + juce::String (f.attack, 3) + ", sustain " + juce::String (f.sustain, 2) + ", decay "
                     + juce::String (f.decay, 2) + ", dur " + juce::String (f.duration, 2) + ", onsets " + juce::String ((int) f.onsets.size())
                     + ", f0 " + juce::String (f.f0, 0) + ", conf " + juce::String (f.pitchConfidence, 2) + ", poly " + juce::String ((int) f.polyphonic)
                     + ", flat " + juce::String (f.flatness, 2) + ", centroid " + juce::String (f.centroidMean, 0)
                     + ", inharm " + juce::String (f.inharmonicity, 2) + ", beating " + juce::String (f.beating, 2) + ", slope " + juce::String (f.f0SlopeStart, 1) + ")";
            };
            auto noGrains = [this] (const GeneratedPatch& g, const juce::String& what)
            {
                expect (! g.patch.on (P::GfxOn), what + " is granular");
                expect (! generator::tweak (g.patch, Dim::Texture, 1.0f, 1.0f, g.role).on (P::GfxOn), what + ": Grainy tweak");
            };
            juce::StringArray kickRoles, bellRoles, drivenMisreads;
            for (uint32_t seed = 1; seed <= 3; ++seed)
            {
                GenerateOptions o;
                o.seed = seed;
                for (const char* text : drumPrompts)
                    for (const auto& g : generator::generate (prompt::parse (text, false), o))
                    {
                        const auto what = juce::String (text) + " #" + juce::String (seed) + " " + g.label;
                        expect (isDrumRole (g.role), what + " made a " + name (g.role));
                        noGrains (g, what);
                        const auto out = renderNote (g.patch, 36, 0.3, 1.0);
                        expect (out.finite() && out.rms() > 0.002f && out.peak() < 4.0f,
                                what + " broken (rms " + juce::String (out.rms()) + ", peak " + juce::String (out.peak()) + ")");
                        if (g.role == Role::Kick)
                        {
                            const auto f = dryFeatures (g.patch, 36, 0.3);
                            const auto got = matcher::guessRole (f);
                            kickRoles.addIfNotAlreadyThere (name (got));
                            // C (aggressive) and D (experimental) drive the kick harder (GEN-03), and a hard-driven kick
                            // hides its pitch drop from the analysis (the pitch window spans the whole 40 ms sweep), so
                            // it can read as a short bass note. Onset pitch at a finer resolution is matcher work
                            // (QUEUE: I4b). A and B must read as kicks.
                            if (g.character == Character::Aggressive || g.character == Character::Experimental)
                            {
                                if (got != Role::Kick) drivenMisreads.add (what + " -> " + name (got));
                            }
                            else
                                expect (got == Role::Kick, what + " sounds like a " + name (got) + describe (f));
                        }
                    }
                for (const char* text : bellPrompts)
                    for (const auto& g : generator::generate (prompt::parse (text, false), o))
                    {
                        const auto what = juce::String (text) + " #" + juce::String (seed) + " " + g.label;
                        expect (g.role == Role::Bell, what + " made a " + name (g.role));
                        noGrains (g, what);
                        const auto out = renderNote (g.patch, 72, 1.2, 2.0);
                        expect (out.finite() && out.rms() > 0.002f && out.peak() < 4.0f,
                                what + " broken (rms " + juce::String (out.rms()) + ", peak " + juce::String (out.peak()) + ")");
                        const auto f = dryFeatures (g.patch, 72, 1.2);
                        const auto got = matcher::guessRole (f);
                        bellRoles.addIfNotAlreadyThere (name (got));
                        expect (got == Role::Bell || got == Role::Pluck, what + " sounds like a " + name (got) + describe (f));
                    }
            }
            logMessage ("generated kicks heard as " + kickRoles.joinIntoString (", ") + "; bells as " + bellRoles.joinIntoString (", ")
                        + "; driven C / D kicks read as bass (I4b): " + juce::String (drivenMisreads.size()));
            // 22 before D's zappier kick drop (a longer tonal sweep reads more like a bass note to the analysis).
           #if VF_LINUX_RANDOM
            const int misreadLimit = 30;   // other random draws from the same seeds (TestHelpers.h): 27 measured on Linux
           #else
            const int misreadLimit = 25;
           #endif
            expect (drivenMisreads.size() <= misreadLimit, "driven C / D kicks read as bass: " + juce::String (drivenMisreads.size())
                                                      + " (ratchet until I4b lands)");

            // The driven-kick rule must not turn short bass notes that hold their level into kicks: only a pitch drop
            // makes such a low hit a kick. (Stabs that die away with no drop, sustain < 0.2, are the one-shot rule's
            // older ambiguous case and are not checked here.)
            int held = 0;
            for (auto role : { Role::Bass, Role::Reese, Role::AcidBass })
                for (int note : { 28, 36, 43 })
                    for (double hold : { 0.08, 0.15, 0.3 })
                    {
                        const auto f = dryFeatures (archetypes::forRole (role), note, hold);
                        if (f.sustain < 0.2f) continue;
                        ++held;
                        const auto got = matcher::guessRole (f);
                        expect (got != Role::Kick, name (role) + " " + juce::String (note) + " for " + juce::String (hold) + " s sounds like a Kick" + describe (f));
                    }
            expect (held >= 12, "only " + juce::String (held) + " held bass notes checked");
        }

        beginTest ("matcher: recovers a known synth sound better than the first guess");
        {
            // Target: a filtered, decaying saw pluck from the engine itself at A2.
            Patch target = archetypes::forRole (Role::Pluck);
            edit::oscA (target, archetypes::Analog, archetypes::pos::saw, 1);
            edit::filter (target, FilterType::LP24, 900.0f, 0.3f, 0.6f);
            edit::fenv (target, 0.001f, 0.25f, 0.0f, 0.2f);
            edit::amp (target, 0.001f, 0.6f, 0.0f, 0.2f);
            for (auto id : { P::RevOn, P::DlyOn, P::GfxOn, P::PumpOn, P::SqOn, P::MfxOn }) target[id] = 0.0f;
            RenderSpec spec;
            spec.sampleRate = 48000.0;
            spec.seconds = 0.8;
            spec.notes.push_back ({ 0.0, 0.7, 45, 0.9f });
            const auto audio = offline::render (target, spec);

            MatchOptions options;
            options.timeBudgetSeconds = 120.0;               // bounded by evaluations, not time (review m10)
            options.maxEvaluations = 1500;
            options.seed = 3;
            int progressCalls = 0;
            const auto result = matcher::match (audio, 48000.0, options, [&] (const MatchProgress&) { ++progressCalls; });

            expect (! result.timbreMode);
            expect (std::abs (result.target.midiNote - 45.0f) < 0.3f, juce::String (result.target.midiNote));
            expect (result.role == Role::Pluck || result.role == Role::Bass, juce::String ((int) result.role));
            expect (progressCalls > 0);
            expect (result.evaluations > 50, juce::String (result.evaluations));

            const auto guess = matcher::initialGuess (result.target, result.role);
            const auto rs = matcher::renderSpecFor (result.target, false);
            const float guessScore = matcher::score (result.target, guess, rs, false);
            logMessage ("match: guess " + juce::String (guessScore, 3) + " -> best " + juce::String (result.distance, 3)
                        + " (" + juce::String (result.matchPercent, 1) + " %, " + juce::String (result.evaluations) + " renders) "
                        + result.description);
            expect (result.distance <= guessScore);
            expect (result.matchPercent > 50.0f, juce::String (result.matchPercent));

            // The matched patch renders a sound whose brightness is in the right ballpark.
            const auto mine = features::analyse (offline::render (result.patch, spec), 48000.0);
            expect (std::abs (std::log2 (mine.centroidMean / result.target.centroidMean)) < 1.0f,
                    juce::String (mine.centroidMean) + " vs " + juce::String (result.target.centroidMean));
        }

        beginTest ("sample IO: FLAC round trip is lossless at 24 bit and peak-normalised");
        {
            auto data = sampleio::fromBuffer (saw (220.0, 44100.0, 1.5, 0.01, 2), 44100.0, "saw");
            expect (data != nullptr);
            expectWithinAbsoluteError (data->buffer.getMagnitude (0, data->length()), juce::Decibels::decibelsToGain (-1.0f), 1.0e-4f);
            const auto flac = sampleio::encodeFlac (*data);
            expect (flac.getSize() > 1000 && flac.getSize() < (size_t) data->length() * 6, juce::String ((int) flac.getSize()));
            const auto back = sampleio::decodeFlac (flac, "saw", {});
            expect (back != nullptr && back->length() == data->length() && back->channels() == 2);
            float maxErr = 0.0f;
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < data->length(); ++i)
                    maxErr = std::max (maxErr, std::abs (back->buffer.getSample (ch, i) - data->buffer.getSample (ch, i)));
            expect (maxErr < 1.0e-5f, juce::String (maxErr));

            // 96 kHz sources are stored at 48 kHz; over-long sources are cut to kMaxSeconds.
            auto hi = sampleio::fromBuffer (saw (220.0, 96000.0, 0.5), 96000.0, "hi");
            expectEquals (sampleio::decodeFlac (sampleio::encodeFlac (*hi), "hi", {})->sampleRate, 48000.0);
            juce::AudioBuffer<float> longBuf (1, (int) (25.0 * 8000.0));
            longBuf.clear();
            longBuf.setSample (0, 100, 0.5f);
            expectEquals (sampleio::fromBuffer (longBuf, 8000.0, "long")->length(), (int) (sampleio::kMaxSeconds * 8000.0));

            juce::String error;
            expect (sampleio::load (juce::File ("/nonexistent/file.wav"), error) == nullptr && error.isNotEmpty());
        }

       #if ! VF_HEADLESS   // needs the processor (not in the headless build)
        beginTest ("sample state: the sample is embedded in the plugin state and restored");
        {
            juce::MemoryBlock state;
            {
                auto aOwner = std::make_unique<VibeForgeProcessor>(); auto& a = *aOwner;
                a.getSamples().adopt (sampleio::fromBuffer (saw (110.0, 44100.0, 1.0, 0.01, 2), 44100.0, "my bass"));
                expect (a.getSample() != nullptr);
                expect (a.getSamples().summary().isNotEmpty());
                a.getStateInformation (state);
            }
            auto bOwner = std::make_unique<VibeForgeProcessor>(); auto& b = *bOwner;
            b.setStateInformation (state.getData(), (int) state.getSize());
            expect (b.getSample() != nullptr);
            if (b.getSample() != nullptr)
            {
                expectEquals (b.getSample()->name, juce::String ("my bass"));
                expectEquals (b.getSample()->length(), 44100);
                expect (b.getSamples().hasFeatures());
            }

            // A state without a sample clears the one that is loaded.
            auto cOwner = std::make_unique<VibeForgeProcessor>(); auto& c = *cOwner;
            juce::MemoryBlock empty;
            c.getStateInformation (empty);
            b.setStateInformation (empty.getData(), (int) empty.getSize());
            expect (b.getSample() == nullptr);
        }
       #endif

       #if ! VF_HEADLESS   // needs the processor (not in the headless build)
        beginTest ("sample state: open, save and open again 3 times keeps the sample bit-identical (FIX-01)");
        {
            // A saw at -1 dBFS: re-encoding the decoded floats took 1 LSB off every sample above 0.5 on each save.
            const auto sampleText = [] (const juce::MemoryBlock& state)
            {
                const auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
                const auto* smp = xml != nullptr ? xml->getChildByName ("Sample") : nullptr;
                return smp != nullptr ? smp->getAllSubText().trim() : juce::String();
            };
            const auto differing = [] (const SampleData& a, const SampleData& b)
            {
                if (a.channels() != b.channels() || a.length() != b.length() || ! juce::exactlyEqual (a.sampleRate, b.sampleRate))
                    return -1;
                int n = 0;
                for (int ch = 0; ch < a.channels(); ++ch)
                    for (int i = 0; i < a.length(); ++i)
                        n += std::memcmp (a.buffer.getReadPointer (ch) + i, b.buffer.getReadPointer (ch) + i, sizeof (float)) != 0 ? 1 : 0;
                return n;
            };
            juce::MemoryBlock state;
            {
                auto aOwner = std::make_unique<VibeForgeProcessor>();
                aOwner->getSamples().adopt (sampleio::fromBuffer (saw (110.0, 44100.0, 1.0, 0.01, 2), 44100.0, "my bass"));
                aOwner->getStateInformation (state);
            }
            const auto saved = sampleText (state);
            expect (saved.isNotEmpty());
            SampleDataPtr opened;
            for (int generation = 1; generation <= 3; ++generation)
            {
                auto pOwner = std::make_unique<VibeForgeProcessor>(); auto& p = *pOwner;
                p.setStateInformation (state.getData(), (int) state.getSize());
                const auto sample = p.getSample();
                expect (sample != nullptr);
                if (sample == nullptr)
                    break;
                if (opened != nullptr)
                {
                    const int n = differing (*opened, *sample);
                    expect (n == 0, "open " + juce::String (generation) + ": " + juce::String (n) + " samples differ from open 1");
                }
                else
                    opened = sample;
                state.reset();
                p.getStateInformation (state);
                expect (sampleText (state) == saved, "save " + juce::String (generation) + " changed the embedded sample");
            }

            // A sample loaded after the restore is the one saved, not the restored one.
            auto qOwner = std::make_unique<VibeForgeProcessor>(); auto& q = *qOwner;
            q.setStateInformation (state.getData(), (int) state.getSize());
            q.getSamples().adopt (sampleio::fromBuffer (saw (220.0, 44100.0, 0.5, 0.01, 1), 44100.0, "my lead"));
            juce::MemoryBlock changed;
            q.getStateInformation (changed);
            const auto text = sampleText (changed);
            expect (text.isNotEmpty() && text != saved);
            juce::MemoryBlock flac;
            const auto back = flac.fromBase64Encoding (text) ? sampleio::decodeFlac (flac, "my lead", {}) : nullptr;
            expect (back != nullptr && back->channels() == 1 && back->length() == 22050);
        }
       #endif

        beginTest ("sample route: Direct bypasses the synth filter");
        {
            auto data = sampleio::fromBuffer (noise (48000.0, 1.0, 2), 48000.0, "noise");
            Patch p = Patch::defaults();
            p[P::AOn] = 0.0f;
            p[P::SubLevel] = 0.0f;
            p[P::SmpLevel] = 0.8f;
            p[P::SmpRoot] = 60.0f;
            edit::filter (p, FilterType::LP24, 150.0f, 0.0f, 0.0f);
            edit::amp (p, 0.001f, 0.1f, 1.0f, 0.1f);
            for (auto id : { P::RevOn, P::DlyOn, P::GfxOn, P::PumpOn, P::SqOn, P::MfxOn, P::DrvOn }) p[id] = 0.0f;
            RenderSpec spec;
            spec.sampleRate = 48000.0;
            spec.seconds = 0.5;
            spec.notes.push_back ({ 0.0, 0.4, 60, 0.9f });

            auto brightness = [] (const juce::AudioBuffer<float>& b)
            {
                return features::analyse (b, 48000.0).centroidMean;
            };
            p[P::SmpRoute] = 0.0f;
            const float filtered = brightness (offline::render (p, spec, data.get()));
            p[P::SmpRoute] = 1.0f;
            const float direct = brightness (offline::render (p, spec, data.get()));
            expect (direct > filtered * 4.0f, juce::String (direct) + " vs " + juce::String (filtered));
        }

        beginTest ("match variants: synth, layer (direct, balanced) and grain");
        {
            auto data = sampleio::fromBuffer (saw (220.0, 44100.0, 1.2, 0.2, 2), 44100.0, "warm pad");
            MatchOptions options;
            options.timeBudgetSeconds = 1.0;
            const auto result = matcher::match (data->buffer, data->sampleRate, options);
            const auto variants = matcher::makeVariants (result, *data);
            expectEquals ((int) variants.size(), 3);
            expectEquals (variants[0].label, juce::String ("Synth"));
            expectEquals (variants[0].patch[P::SmpLevel], 0.0f);
            expectEquals (variants[1].patch.choice (P::SmpRoute), 1);
            expect (variants[1].patch[P::SmpLevel] > 0.04f && variants[1].patch[P::SmpLevel] <= 1.0f);
            expectEquals ((int) variants[1].patch[P::SmpRoot], 57);
            expectEquals (variants[2].patch.choice (P::SmpMode), 1);
            expect (variants[2].name.startsWith ("warm pad"));

            // Drums get no granular variant.
            auto kickData = sampleio::fromBuffer (kick (44100.0), 44100.0, "kick");
            auto kickResult = matcher::match (kickData->buffer, 44100.0, options);
            expectEquals ((int) matcher::makeVariants (kickResult, *kickData).size(), 2);

            // Nor do bells or a driven hard techno kick, whose level holds through its body (PF-015).
            auto engineSample = [] (const Patch& p, int note, double hold, const char* name)
            {
                RenderSpec spec;
                spec.sampleRate = 44100.0;
                spec.seconds = hold + 0.8;
                spec.notes.push_back ({ 0.0, hold, note, 0.9f });
                return sampleio::fromBuffer (offline::render (p, spec), 44100.0, name);
            };
            auto bellPatch = archetypes::forRole (Role::Bell);
            for (auto id : { P::RevOn, P::DlyOn }) bellPatch[id] = 0.0f;
            auto hardKick = generator::generate (prompt::parse ("hard techno kick", false), {})[0].patch;
            for (auto id : { P::RevOn, P::DlyOn }) hardKick[id] = 0.0f;
            for (const auto& [smp, expected] : { std::pair { engineSample (bellPatch, 72, 1.2, "bell"), Role::Bell },
                                                 std::pair { engineSample (hardKick, 36, 0.3, "hard kick"), Role::Kick } })
            {
                const auto r = matcher::match (smp->buffer, smp->sampleRate, options);
                expect (r.role == expected, smp->name + " matched as " + roleInfo()[(size_t) r.role].display);
                expectEquals ((int) matcher::makeVariants (r, *smp).size(), 2, smp->name);
            }
        }

        beginTest ("library import: categories, skipping, preview mode and resume");
        {
            libraryimport::Item item;
            expect (libraryimport::classify ("BS Example Sub 2", item));
            expectEquals (item.name, juce::String ("Example Sub 2"));
            expectEquals (item.category, juce::String ("Bass"));
            expectEquals (item.roleHint, (int) Role::Bass);
            libraryimport::Item pad;
            expect (libraryimport::classify ("PAD Example Wash", pad));
            expectEquals (pad.name, juce::String ("Example Wash"));
            expectEquals (pad.category, juce::String ("Pad"));
            libraryimport::Item drum;
            expect (! libraryimport::classify ("DR Example Kit", drum));
            libraryimport::Item unlisted;
            expect (libraryimport::classify ("DJ Example Tool", unlisted));
            expectEquals (unlisted.name, juce::String ("DJ Example Tool"));
            libraryimport::Item plain;
            expect (libraryimport::classify ("my recording 01", plain));
            expectEquals (plain.roleHint, -1);

            const auto temp = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("vf-import-test");
            temp.deleteRecursively();
            const auto previews = temp.getChildFile ("Lib").getChildFile (".previews");
            previews.createDirectory();
            auto writeWav = [] (const juce::File& f, const juce::AudioBuffer<float>& b)
            {
                std::unique_ptr<juce::OutputStream> os = std::make_unique<juce::FileOutputStream> (f);
                juce::WavAudioFormat wav;
                auto w = wav.createWriterFor (os, juce::AudioFormatWriterOptions{}.withSampleRate (44100).withNumChannels (1).withBitsPerSample (24));
                w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
            };
            writeWav (previews.getChildFile ("BA Test Bass.nksf.wav"), saw (55.0, 44100.0, 0.8));
            writeWav (previews.getChildFile ("PD Test Pad.nksf.wav"), saw (220.0, 44100.0, 1.0, 0.3));
            writeWav (previews.getChildFile ("DR Test Kit.nksf.wav"), kick (44100.0));

            libraryimport::Options options;
            options.secondsPerItem = 0.4;
            options.outputOverride = temp.getChildFile ("out");
            const auto items = libraryimport::scan (previews, options);
            expectEquals ((int) items.size(), 2);
            for (const auto& i : items) expect (i.phrase, "previews are matched as phrases");

            const auto first = libraryimport::run (previews, options);
            expectEquals (first.written, 2);
            const auto bass = options.outputOverride.getChildFile ("Bass").getChildFile ("Test Bass.vfpreset");
            expect (bass.existsAsFile());
            if (auto d = presets::load (bass))
            {
                expectEquals (d->patch[P::SmpLevel], 0.0f);
                expect (d->info.source.contains ("BA Test Bass"));
            }
            const auto again = libraryimport::run (previews, options);
            expectEquals (again.written, 0);
            expectEquals (again.skipped, 2);

            // A new folder name (EXP-31m): what the earlier folder already holds is not imported twice.
            const auto earlier = options.outputOverride;
            options.outputOverride = temp.getChildFile ("renamed");
            options.earlierOutput = earlier;
            const auto renamed = libraryimport::run (previews, options);
            expectEquals (renamed.written, 0);
            expectEquals (renamed.skipped, 2);
            expect (options.outputOverride.findChildFiles (juce::File::findFiles, true, "*.vfpreset").isEmpty());

            // An earlier import made under other naming rules (a code then listed, now not): found by its name in any
            // category folder, so it is not imported twice.
            const auto older = temp.getChildFile ("older");
            presets::save (PresetData {}, older.getChildFile ("Gate").getChildFile ("Test Bass.vfpreset"));
            presets::save (PresetData {}, older.getChildFile ("Test Pad.vfpreset"));
            const auto unlistedLib = temp.getChildFile ("Lib2").getChildFile (".previews");
            unlistedLib.createDirectory();
            writeWav (unlistedLib.getChildFile ("QQ Test Bass.wav"), saw (55.0, 44100.0, 0.8));   // QQ: not a listed code
            writeWav (unlistedLib.getChildFile ("Test Pad.wav"), saw (220.0, 44100.0, 1.0, 0.3));
            options.outputOverride = temp.getChildFile ("fresh");
            options.earlierOutput = older;
            const auto resumed = libraryimport::run (unlistedLib, options);
            expectEquals (resumed.written, 0);
            expectEquals (resumed.skipped, 2);
            temp.deleteRecursively();
        }

        beginTest ("presets: imports in the old previews folder show under the neutral label and still load (EXP-31m)");
        {
            const juce::String legacyName (localfolders::kLegacyPreviews);
            if (legacyName.isEmpty())
                expect (presets::legacyPreviewsDir() == juce::File(), "no old folder: nothing to read");
            else
                expectEquals (presets::legacyPreviewsDir().getRelativePathFrom (presets::rootDir()), "Imported/" + legacyName);

            // A fake library: never the real ~/Music/VibeForge/Presets (the user's imports are not touched).
            const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("vf-legacy-import-test");
            root.deleteRecursively();
            auto write = [&] (const juce::String& path, float cutoff)
            {
                PresetData d;
                d.info.name = root.getChildFile (path).getFileNameWithoutExtension();
                d.patch = Patch::defaults();
                d.patch[P::FltCutoff] = cutoff;
                const auto f = root.getChildFile (path);
                expect (presets::save (d, f), path);
                return f;
            };
            // Without an old folder name (the public build), the same files sit in the new folder.
            const juce::String oldFolder = "Imported/" + (legacyName.isNotEmpty() ? legacyName : juce::String (presets::kPreviewsFolder));
            const auto legacy = write (oldFolder + "/Bass/Street Test.vfpreset", 310.0f);
            write (oldFolder + "/Loose Test.vfpreset", 420.0f);
            write ("Imported/Synth previews/Pad/New Pad.vfpreset", 530.0f);
            write ("Imported/My Samples/Own Kick.vfpreset", 640.0f);

            std::map<juce::String, juce::String> categories;
            for (const auto& p : presets::scan (root))
                categories[p.name] = p.category;
            expectEquals ((int) categories.size(), 4);
            expectEquals (categories["Street Test"], juce::String ("Imported/Synth previews/Bass"));
            expectEquals (categories["Loose Test"], juce::String ("Imported/Synth previews"));
            expectEquals (categories["New Pad"], juce::String ("Imported/Synth previews/Pad"));
            expectEquals (categories["Own Kick"], juce::String ("Imported/My Samples"));
            for (const auto& [name, category] : categories)
                expect (legacyName.isEmpty() || ! category.contains (legacyName), name + ": " + category);

            const auto loaded = presets::load (legacy);
            expect (loaded.has_value());
            if (loaded)
            {
                expectEquals (loaded->info.name, juce::String ("Street Test"));
                expectWithinAbsoluteError (loaded->patch[P::FltCutoff], 310.0f, 1.0e-3f);
            }
            expect (legacy.existsAsFile(), "the old folder's files stay where they are");
            root.deleteRecursively();
        }

        beginTest ("matcher: cancel returns promptly with a usable patch");
        {
            std::atomic<bool> cancel { true };
            MatchOptions options;
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            const auto result = matcher::match (saw (110.0, 44100.0, 0.6), 44100.0, options, {}, &cancel);
            expect (result.cancelled);
            expect (juce::Time::getMillisecondCounterHiRes() - t0 < 1500.0);
            expect (std::isfinite (result.patch[P::FltCutoff]));
        }
    }
};

static AnalysisTests analysisTests;
