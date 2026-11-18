#include <juce_core/juce_core.h>
#include "TestHelpers.h"
#include "ai/AiService.h"
#include "ai/Archetypes.h"
#include "ai/PatchEdit.h"
#include "ai/PatchGenerator.h"
#include "ai/PromptParser.h"
#include "render/Guards.h"
#include "render/OfflineRenderer.h"

using namespace vf;
using namespace vftest;

namespace
{
    using guards::Guard;

    // A plain voice: one oscillator, no effects, no unison, phase reset (deterministic).
    Patch plain()
    {
        auto p = Patch::defaults();
        for (auto id : { P::DrvOn, P::SqOn, P::MfxOn, P::GfxOn, P::DlyOn, P::RevOn, P::PumpOn })
            p[id] = 0.0f;
        p[P::OscPhase] = 0.0f;
        p[P::AUnison] = 1.0f;
        p[P::ASpread] = 0.0f;
        p[P::FltType] = (float) FilterType::LP24;
        p[P::FltCutoff] = 20000.0f;
        p[P::FltEnvAmt] = 0.0f;
        p[P::M8Amt] = 0.0f;
        return p;
    }

    GeneratedPatch sound (const Patch& p, Role role)
    {
        GeneratedPatch g;
        g.patch = p;
        g.role = role;
        return g;
    }

    guards::Measures measured (const Patch& p, Role role)
    {
        auto patch = p;
        patch[P::PatchLevel] = 0.0f;
        const auto spec = guards::testSpec (role);
        return guards::measure (offline::render (patch, spec), spec);
    }

    // A lead (C5 at the test) with a sine body at 208 Hz, low in the 200-400 Hz band where a high-pass can reach it: mud
    // -5.7 dB at body level 0.2, -4.7 dB at 0.25.
    Patch muddyLead (float body = 0.2f)
    {
        auto p = plain();
        edit::oscB (p, archetypes::Analog, archetypes::pos::sine, body, -1);
        p[P::BSemi] = -4.0f;                                     // 72 - 16 = note 56, 208 Hz
        p[P::ALevel] = 0.25f;
        return p;
    }

    bool fails (const guards::Outcome& o, Guard g) { return (o.failedAfter & guards::bit (g)) != 0; }
    bool failedBefore (const guards::Outcome& o, Guard g) { return (o.failedBefore & guards::bit (g)) != 0; }
}

class GuardTests final : public juce::UnitTest
{
public:
    GuardTests() : juce::UnitTest ("Spectral guards (GEN-04)", "Prismatic") {}

    void runTest() override
    {
        beginTest ("silence: a silent sound is rejected");
        {
            auto p = plain();
            p[P::AOn] = 0.0f;
            auto g = sound (p, Role::Lead);
            const auto o = guards::run (g, 0);
            expect (failedBefore (o, Guard::Silence) && o.reject(), "note RMS " + juce::String (o.before.noteRmsDb, 1) + " dB");
            auto audible = sound (plain(), Role::Lead);
            expect (! guards::run (audible, 0).reject());
        }

        beginTest ("silence: the generator makes a rejected sound again from a seed of its own");
        {
            const auto parsed = prompt::parse ("warm pluck", false);
            GenerateOptions plainOptions;
            plainOptions.seed = 5;
            const auto unchecked = generator::generate (parsed, plainOptions);

            GenerateOptions options = plainOptions;
            int calls = 0;
            std::vector<uint32_t> seenSeeds;
            options.check = [&] (GeneratedPatch& g, int index)
            {
                ++calls;
                if (index == 1) seenSeeds.push_back (g.seed);
                if (index != 1 || seenSeeds.size() > 2) return true;
                g.patch[P::AOn] = 0.0f; g.patch[P::BOn] = 0.0f; g.patch[P::SubLevel] = 0.0f; g.patch[P::NoiseLevel] = 0.0f;
                g.patch[P::SmpLevel] = 0.0f;
                return ! guards::run (g, 0).reject();      // silent: rejected
            };
            const auto checked = generator::generate (parsed, options);
            expectEquals ((int) checked.size(), 4);
            expectEquals ((int) seenSeeds.size(), 3, "B made three times (two silent tries)");
            expectEquals (calls, 6);
            if (checked.size() == 4 && unchecked.size() == 4 && seenSeeds.size() == 3)
            {
                expect (seenSeeds[0] != seenSeeds[1] && seenSeeds[1] != seenSeeds[2], "each try has its own seed");
                expect (checked[1].seed == seenSeeds[2] && checked[1].patch.on (P::AOn) == unchecked[1].patch.on (P::AOn));
                expectEquals (checked[1].label, juce::String ("B"));
                for (int k : { 0, 2, 3 })
                    expect (checked[(size_t) k].patch.v == unchecked[(size_t) k].patch.v, "the other variations are unchanged");
            }

            // A sound that stays silent is kept after three new tries (the last one).
            GenerateOptions always = plainOptions;
            int tries = 0;
            always.check = [&tries] (GeneratedPatch&, int index) { if (index == 0) ++tries; return index != 0; };
            expectEquals ((int) generator::generate (parsed, always).size(), 4);
            expectEquals (tries, 4);
        }

        beginTest ("clip: Patch Level comes down until the guard render peaks at -1 dBFS");
        {
            auto p = plain();
            p[P::ALevel] = 0.9f;
            auto g = sound (p, Role::Lead);
            const auto o = guards::run (g, 0);
            const float peak0 = o.after.peakDb;
            expect (peak0 < -1.0f && peak0 > -20.0f, "peak at 0 dB: " + juce::String (peak0, 1));

            auto loud = g;
            loud.patch[P::PatchLevel] = 12.0f;                   // as if loudness matching had pushed it up
            const auto spec = guards::testSpec (Role::Lead);
            expect (offline::peakDb (offline::render (loud.patch, spec)) > -1.0f, "the fixture clips");
            const float down = guards::limitPeak (loud);
            const float after = offline::peakDb (offline::render (loud.patch, spec));
            expect (down > 0.0f && after <= guards::kPeakMaxDb + 0.01f && after > guards::kPeakMaxDb - 1.0f,
                    "predicted: down " + juce::String (down, 2) + " dB, peak " + juce::String (after, 2) + " dBFS");
            expect ((loud.guardsFailing & guards::bit (Guard::Clip)) == 0);

            // Without a measured peak (or one at the soft clip) it renders, and checks its last step.
            auto unknown = g;
            unknown.patch[P::PatchLevel] = 12.0f;
            unknown.guardPeakDb = std::numeric_limits<float>::quiet_NaN();
            guards::limitPeak (unknown);
            const float rendered = offline::peakDb (offline::render (unknown.patch, spec));
            expect (rendered <= guards::kPeakMaxDb + 0.01f, "rendered: peak " + juce::String (rendered, 2) + " dBFS");
            expect ((unknown.guardsFailing & guards::bit (Guard::Clip)) == 0);

            // A sound under -1 dBFS keeps its level.
            auto quiet = g;
            quiet.patch[P::PatchLevel] = -6.0f;
            expectEquals (guards::limitPeak (quiet), 0.0f);
            expectEquals (quiet.patch[P::PatchLevel], -6.0f);
        }

        beginTest ("mud (GEN-07): flags a stab with a heavy low-mid body; leads, pads, keys and plucks are not judged on it");
        {
            // A stab's C3 triad with a strong sine an octave up (262 / 311 / 392 Hz): mud above the stab limit (-3 dB, the
            // reference stabs reach -5.0). The high-pass may not go above a fifth under the stab's register, so no cut can
            // clear it: the sound is left alone and the guard only reports it.
            auto p = plain();
            p[P::ALevel] = 0.15f;
            edit::oscB (p, archetypes::Analog, archetypes::pos::sine, 0.9f, 1);
            auto stab = sound (p, Role::Stab);
            const auto before = stab.patch;
            const auto o = guards::run (stab, 0);
            expect ((o.applicable & guards::bit (Guard::Mud)) != 0);
            expect (failedBefore (o, Guard::Mud) && fails (o, Guard::Mud) && stab.patch.v == before.v,
                    "mud " + juce::String (o.before.mudDb, 2) + ", high-pass " + juce::String (stab.patch[P::OutHp], 1));
            // The reference library reaches -0.2 dB (plucks), -1.3 (pads), -1.4 (keys), -2.8 (leads) on these notes: no mud
            // judgement for those roles.
            for (auto role : { Role::Lead, Role::Pad, Role::Keys, Role::Pluck, Role::SupersawLead })
            {
                auto g = sound (muddyLead(), role);
                expect ((guards::run (g, 0).applicable & guards::bit (Guard::Mud)) == 0, juce::String (roleInfo()[(size_t) role].key));
            }
        }

        beginTest ("piercing: a dark sound with a bright top comes down");
        {
            auto p = plain();
            p[P::AOn] = 0.0f;
            p[P::NoiseLevel] = 0.6f;
            p[P::NoiseType] = 0.0f;                              // white
            p[P::FltCutoff] = 20000.0f;
            auto g = sound (p, Role::Pad);
            g.intent.dim[(size_t) Dim::Brightness] = 0.15f;     // "dark"
            g.intent.dimWeight[(size_t) Dim::Brightness] = 1.0f;
            const auto o = guards::run (g, 0);
            logMessage ("centroid " + juce::String (o.before.centroidHz, 0) + " -> " + juce::String (o.after.centroidHz, 0) + " Hz, cutoff "
                        + juce::String (g.patch[P::FltCutoff], 0) + ", tilt " + juce::String (g.patch[P::OutTilt], 2));
            expect ((o.applicable & guards::bit (Guard::Piercing)) != 0);
            expect (failedBefore (o, Guard::Piercing), "fixture fails: " + juce::String (o.before.centroidHz, 0));
            expect (! fails (o, Guard::Piercing), "fixed: " + juce::String (o.after.centroidHz, 0));
            expect (g.patch[P::FltCutoff] < 20000.0f);

            // Only for dark words and the darker variation.
            auto bright = sound (p, Role::Pad);
            expect ((guards::run (bright, 0).applicable & guards::bit (Guard::Piercing)) == 0);
            bright.character = Character::Darker;
            expect ((guards::applicable (Role::Pad, bright.intent, Character::Darker) & guards::bit (Guard::Piercing)) != 0);
            expect ((guards::applicable (Role::HiHat, g.intent, Character::Darker) & guards::bit (Guard::Piercing)) == 0);
            expect ((guards::applicable (Role::Sub808, bright.intent, Character::Direct) & guards::bit (Guard::Piercing)) != 0);
        }

        beginTest ("transient (GEN-07: the attack time): a pluck with a slow attack gets a fast one; a fast long one passes");
        {
            auto p = plain();
            p[P::APos] = archetypes::pos::saw;
            p[P::AmpA] = 0.12f; p[P::AmpD] = 0.04f; p[P::AmpS] = 0.0f; p[P::AmpR] = 0.03f;
            auto g = sound (p, Role::Pluck);
            const auto o = guards::run (g, 0);
            auto attackMs = [] (const guards::Measures& m) { return 1000.0f * std::pow (10.0f, m.logAttack); };
            logMessage ("attack " + juce::String (attackMs (o.before), 1) + " -> " + juce::String (attackMs (o.after), 1)
                        + " ms (Amp A " + juce::String (g.patch[P::AmpA] * 1000.0f, 1) + " ms)");
            expect (failedBefore (o, Guard::Transient), "fixture fails: " + juce::String (attackMs (o.before), 1) + " ms");
            expect (! fails (o, Guard::Transient), "fixed: " + juce::String (attackMs (o.after), 1) + " ms");
            expect (g.patch[P::AmpA] <= 0.0015f);

            // Fast but long: its decay is its character, and the reference plucks ring too (0.02-0.58 of their energy in the
            // first 25 ms). It passes.
            auto ringing = plain();
            ringing[P::AmpA] = 0.001f; ringing[P::AmpD] = 0.6f; ringing[P::AmpS] = 0.0f;
            auto r = sound (ringing, Role::Pluck);
            const auto ro = guards::run (r, 0);
            expect (! failedBefore (ro, Guard::Transient) && r.patch.v == ringing.v);
            // Stabs are not judged on it (reference stabs swell for up to 650 ms).
            expect ((guards::run (r, 0).applicable & guards::bit (Guard::Transient)) != 0);
            auto stab = sound (p, Role::Stab);
            expect ((guards::run (stab, 0).applicable & guards::bit (Guard::Transient)) == 0);
        }

        beginTest ("decay feature (GEN-07c): a low note's dips inside a cycle are not its decay; a short decay reads short");
        {
            // The decay runs from the onset's end (50 %) until the 1 ms envelope stays 20 dB down for 25 ms.
            RenderSpec spec;
            spec.sampleRate = 48000.0;
            spec.seconds = 1.01;
            spec.notes.push_back ({ 0.01, 0.5, 36, 0.8f });
            const int n = (int) (spec.seconds * spec.sampleRate), on = (int) (0.01 * spec.sampleRate);
            auto decayMs = [&] (const std::function<float (double)>& wave)
            {
                juce::AudioBuffer<float> audio (2, n);
                audio.clear();
                for (int i = on; i < n; ++i)
                    audio.setSample (0, i, wave ((double) (i - on) / spec.sampleRate));
                audio.copyFrom (1, 0, audio, 0, 0, n);
                return 1000.0f * std::pow (10.0f, guards::measure (audio, spec).logDecay);
            };
            // C2 held for 500 ms, easing from 0.5 to 0.4 (its loudest cycle is the first), silent half of every cycle
            // (7.6 ms: an acid bass at C2 read as a 5 ms decay).
            const float held = decayMs ([] (double t)
            {
                return t < 0.5 ? (float) ((0.5 - 0.2 * t) * std::max (0.0, std::sin (juce::MathConstants<double>::twoPi * 65.406 * t))) : 0.0f;
            });
            expect (held > 450.0f && held < 520.0f, "held C2: " + juce::String (held, 1) + " ms");
            // A 1 kHz ping 20 dB down after 30 ms: the hold does not lengthen a decay that stays down.
            const float ping = decayMs ([] (double t)
            {
                return 0.5f * (float) (std::exp (-t * std::log (10.0) / 0.03) * std::sin (juce::MathConstants<double>::twoPi * 1000.0 * t));
            });
            expect (ping > 25.0f && ping < 35.0f, "ping: " + juce::String (ping, 1) + " ms");
            // A kick's tail: 45 Hz, 20 dB down after 300 ms. Its zero crossings dip under -20 dB long before the tail does.
            const float tail = decayMs ([] (double t)
            {
                return 0.5f * (float) (std::exp (-t * std::log (10.0) / 0.3) * std::sin (juce::MathConstants<double>::twoPi * 45.0 * t));
            });
            expect (tail > 250.0f && tail < 330.0f, "45 Hz tail: " + juce::String (tail, 1) + " ms");
        }

        beginTest ("onset and decay (GEN-07e): a ripple on the held level moves neither; the guard's attack keeps 10-90 %");
        {
            RenderSpec spec;
            spec.sampleRate = 48000.0;
            spec.seconds = 1.01;
            spec.notes.push_back ({ 0.01, 0.5, 72, 0.8f });
            const int n = (int) (spec.seconds * spec.sampleRate), on = (int) (0.01 * spec.sampleRate);
            const double twoPi = juce::MathConstants<double>::twoPi;
            auto measured = [&] (const std::function<double (double)>& level)    // a 1 kHz tone at this level, from the note-on
            {
                juce::AudioBuffer<float> audio (2, n);
                audio.clear();
                for (int i = on; i < n; ++i)
                {
                    const double t = (double) (i - on) / spec.sampleRate;
                    audio.setSample (0, i, (float) (level (t) * std::sin (twoPi * 1000.0 * t)));
                }
                audio.copyFrom (1, 0, audio, 0, 0, n);
                return guards::measure (audio, spec);
            };
            auto ms = [] (float logSeconds) { return 1000.0f * std::pow (10.0f, logSeconds); };
            auto both = [&] (const guards::Measures& a, const guards::Measures& b)
            {
                return "onset " + juce::String (ms (a.logOnset), 1) + " / " + juce::String (ms (b.logOnset), 1) + " ms, decay "
                     + juce::String (ms (a.logDecay), 1) + " / " + juce::String (ms (b.logDecay), 1) + " ms";
            };

            // A lead: 5 ms up, held 500 ms with a 4 Hz, 3 dB ripple (unison beating), then off. On one keypress the ripple
            // starts at its top, on another at its bottom, so the loudest millisecond is at the onset or 125 ms later.
            auto lead = [&] (double phase)
            {
                return measured ([phase, twoPi] (double t)
                {
                    const double rippleDb = -1.5 - 1.5 * std::cos (twoPi * 4.0 * t + phase);
                    return t < 0.5 ? 0.5 * std::min (1.0, t / 0.005) * juce::Decibels::decibelsToGain (rippleDb) : 0.0;
                });
            };
            const auto top = lead (juce::MathConstants<double>::pi), bottom = lead (0.0);
            logMessage ("ripple: " + both (top, bottom) + " (the guard's attack " + juce::String (ms (top.logAttack), 1) + " / "
                        + juce::String (ms (bottom.logAttack), 1) + " ms)");
            expect (ms (top.logOnset) < 5.0f && ms (bottom.logOnset) < 5.0f, both (top, bottom));
            expect (std::abs (top.logDecay - bottom.logDecay) < 0.01f && ms (top.logDecay) > 480.0f && ms (top.logDecay) < 510.0f,
                    both (top, bottom));

            // A note that starts in a trough of its beating: 5 ms up to -5 dB, then 400 ms creeping up to its loudest. The
            // onset is still under 5 ms, and the decay as without the creep.
            const auto creep = measured ([] (double t)
            {
                const double db = -5.0 + 5.0 * std::min (1.0, t / 0.4);
                return t < 0.5 ? 0.5 * std::min (1.0, t / 0.005) * juce::Decibels::decibelsToGain (db) : 0.0;
            });
            expect (ms (creep.logOnset) < 5.0f && std::abs (creep.logDecay - top.logDecay) < 0.01f, both (creep, top));

            // A gated pad: open 75 ms, shut 50 ms (-40 dB) for the 500 ms note. A gap the sound comes back from is not its end:
            // the decay is the note's, not the first gap's.
            const auto gated = measured ([] (double t)
            {
                const bool open = std::fmod (t, 0.125) < 0.075;
                return t < 0.5 ? 0.5 * std::min (1.0, t / 0.005) * (open ? 1.0 : 0.01) : 0.0;
            });
            // The last open step ends at 450 ms (shut until the note-off): about 447 ms from the onset's end.
            expect (ms (gated.logDecay) > 430.0f && ms (gated.logDecay) < 460.0f, "gated decay " + juce::String (ms (gated.logDecay), 1) + " ms");

            // An arp bass: level flat within 0.5 dB, its loudest moment at 100 ms or at 480 ms; onset and decay the same.
            auto bass = [&] (double bumpAt)
            {
                return measured ([bumpAt] (double t)
                {
                    const double bump = 0.5 * std::exp (-std::pow ((t - bumpAt) / 0.01, 2.0));
                    return t < 0.5 ? 0.5 * std::min (1.0, t / 0.002) * juce::Decibels::decibelsToGain (bump - 0.5) : 0.0;
                });
            };
            const auto early = bass (0.1), late = bass (0.48);
            expect (std::abs (early.logDecay - late.logDecay) < 0.01f && std::abs (early.logOnset - late.logOnset) < 0.01f, both (early, late));

            // Smooth attacks: linear over 40 ms (attack 10-90 % 32 ms, onset 10-50 % 16 ms) and the engine's snappiest RC
            // curve (aimed at 1.03, reaching 1.0 in 40 ms: 22.3 and 6.4 ms), each then decaying.
            const auto linear = measured ([] (double t)
            {
                return t < 0.04 ? 0.5 * t / 0.04 : 0.5 * std::exp (-(t - 0.04) / 0.1);
            });
            expect (ms (linear.logAttack) > 30.0f && ms (linear.logAttack) < 34.0f, "linear attack " + juce::String (ms (linear.logAttack), 1));
            expect (ms (linear.logOnset) > 14.5f && ms (linear.logOnset) < 17.5f, "linear onset " + juce::String (ms (linear.logOnset), 1));
            const double target = 1.03, tau = 0.04 / std::log (target / (target - 1.0));
            const auto rc = measured ([target, tau] (double t)
            {
                return t < 0.04 ? 0.5 * target * (1.0 - std::exp (-t / tau)) : 0.5 * std::exp (-(t - 0.04) / 0.1);
            });
            expect (ms (rc.logAttack) > 20.5f && ms (rc.logAttack) < 24.0f, "RC attack " + juce::String (ms (rc.logAttack), 1));
            expect (ms (rc.logOnset) > 5.0f && ms (rc.logOnset) < 8.0f, "RC onset " + juce::String (ms (rc.logOnset), 1));
        }

        beginTest ("kick attack: a kick with a slow attack peaks within 5 ms");
        {
            auto p = plain();
            p[P::APos] = archetypes::pos::sine;
            p[P::PenvAmt] = 24.0f; p[P::PenvDecay] = 0.04f;
            p[P::AmpA] = 0.03f; p[P::AmpD] = 0.3f; p[P::AmpS] = 0.0f;
            auto g = sound (p, Role::Kick);
            const auto o = guards::run (g, 0);
            logMessage ("time to peak " + juce::String (o.before.timeToPeakMs, 1) + " -> " + juce::String (o.after.timeToPeakMs, 1) + " ms");
            expect (failedBefore (o, Guard::KickAttack), "fixture fails: " + juce::String (o.before.timeToPeakMs, 1));
            expect (! fails (o, Guard::KickAttack), "fixed: " + juce::String (o.after.timeToPeakMs, 1));
            expectEquals (g.patch[P::AmpA], spec (P::AmpA).min);

            // A held 808 repeats its peak every cycle: its time to peak is its first one.
            auto held = plain();
            held[P::APos] = archetypes::pos::sine;
            held[P::AmpA] = 0.0005f; held[P::AmpS] = 1.0f;
            expect (measured (held, Role::Sub808).timeToPeakMs < 5.0f, juce::String (measured (held, Role::Sub808).timeToPeakMs, 1));
        }

        beginTest ("sub mono: Mono bass goes on; a wide bass with it locked off narrows; locked sections are left alone");
        {
            auto p = plain();
            p[P::APos] = archetypes::pos::saw;
            p[P::AUnison] = 5.0f; p[P::ADetune] = 0.5f; p[P::ASpread] = 1.0f;
            p[P::OutMonoBass] = 0.0f;
            p[P::OutWidth] = 2.0f;

            // generator_rules' action: Mono bass on in every generated patch.
            auto g = sound (p, Role::Bass);
            const auto o = guards::run (g, 0);
            expect (g.patch.on (P::OutMonoBass) && ! failedBefore (o, Guard::SubMono), "side " + juce::String (o.before.sideLowDb, 1));

            // The user's FX lock keeps it off: the unison spread narrows instead (engine 2's width is not touched).
            auto fxLocked = sound (p, Role::Bass);
            const auto fo = guards::run (fxLocked, LockFx);
            logMessage ("side under 120 Hz " + juce::String (fo.before.sideLowDb, 1) + " -> " + juce::String (fo.after.sideLowDb, 1)
                        + " dB, spread " + juce::String (fxLocked.patch[P::ASpread], 2));
            expect (failedBefore (fo, Guard::SubMono), "fixture fails: " + juce::String (fo.before.sideLowDb, 1));
            expect (! fails (fo, Guard::SubMono), "fixed: " + juce::String (fo.after.sideLowDb, 1));
            expect (! fxLocked.patch.on (P::OutMonoBass) && fxLocked.patch[P::ASpread] < 1.0f && fxLocked.patch[P::OutWidth] == 2.0f);

            auto locked = sound (p, Role::Bass);
            const auto lo = guards::run (locked, LockFx | LockOsc);
            expect (fails (lo, Guard::SubMono) && locked.patch.v == p.v, "FX and oscillators locked: untouched");

            // Engine 1 (an old set): Mono bass alone does not get there (its side filter takes ~20 dB off 65 Hz); the image
            // narrows until it does.
            auto old = sound (p, Role::Bass);
            old.patch[P::EngineVersion] = 1.0f;
            const auto oo = guards::run (old, 0);
            logMessage ("engine 1: " + juce::String (oo.before.sideLowDb, 1) + " -> " + juce::String (oo.after.sideLowDb, 1) + " dB, spread "
                        + juce::String (old.patch[P::ASpread], 2) + ", width " + juce::String (old.patch[P::OutWidth], 2));
            expect (failedBefore (oo, Guard::SubMono) && ! fails (oo, Guard::SubMono) && old.patch.on (P::OutMonoBass));
        }

        beginTest ("sub mono hears a drum's attack, not only its tail (review I2)");
        {
            // A short kick spread wide: its side bass is over in ~100 ms, where the frames used to weigh it at 1e-6.
            auto p = plain();
            p[P::APos] = archetypes::pos::sine;
            p[P::AUnison] = 5.0f; p[P::ADetune] = 0.4f; p[P::ASpread] = 1.0f;
            p[P::AmpA] = 0.0005f; p[P::AmpD] = 0.08f; p[P::AmpS] = 0.0f; p[P::AmpR] = 0.03f;
            p[P::OutMonoBass] = 0.0f;
            auto g = sound (p, Role::Kick);
            const auto o = guards::run (g, LockFx | LockOsc);
            expect (failedBefore (o, Guard::SubMono) && g.patch.v == p.v, "side " + juce::String (o.before.sideLowDb, 1) + " dB");

            // Bass in the side alone (left and right in opposite phase) is the worst case, not "no bass".
            juce::AudioBuffer<float> antiphase (2, 48000);
            for (int i = 0; i < antiphase.getNumSamples(); ++i)
            {
                const float x = 0.5f * std::sin (2.0f * juce::MathConstants<float>::pi * 60.0f * (float) i / 48000.0f);
                antiphase.setSample (0, i, x);
                antiphase.setSample (1, i, -x);
            }
            expect (guards::measure (antiphase, guards::testSpec (Role::Bass)).sideLowDb > 0.0f);
        }

        beginTest ("not checked: a sound playing the sample layer, a cancelled run");
        {
            auto p = plain();
            p[P::AOn] = 0.0f;
            p[P::SmpLevel] = 0.8f;                               // the offline render has no sample: it would read as silence
            auto g = sound (p, Role::Lead);
            const auto o = guards::run (g, 0);
            expect (! o.reject() && o.renders == 0 && ! std::isfinite (g.guardPeakDb));
            expectEquals (guards::limitPeak (g), 0.0f);

            std::atomic<bool> cancel { true };
            auto c = sound (plain(), Role::Lead);
            const auto co = guards::run (c, 0, &cancel);
            expect (! co.reject() && co.renders == 0);
        }

        beginTest ("the mud fix respects an FX lock");
        {
            auto p = plain();
            p[P::ALevel] = 0.15f;
            edit::oscB (p, archetypes::Analog, archetypes::pos::sine, 0.9f, 1);
            p[P::OutMonoBass] = 1.0f;
            auto g = sound (p, Role::Stab);
            const auto o = guards::run (g, LockFx);
            expect (failedBefore (o, Guard::Mud) && fails (o, Guard::Mud) && g.patch.v == p.v);
        }

        beginTest ("prompts: every variation passes clip and sub mono after AiService::run");
        {
            int failing = 0, total = 0;
            for (const char* text : { "dark rolling techno bass", "dreamy house chords", "trap 808 slide", "cold techno drums",
                                      "warm lofi keys", "hard techno hoover" })
            {
                AiService::Request req;
                req.prompt = text;
                req.current = Patch::defaults();
                const auto r = AiService::run (req);
                for (const auto& g : r.variants)
                {
                    ++total;
                    const auto spec = guards::testSpec (g.role);
                    const auto audio = offline::render (g.patch, spec);
                    const auto m = guards::measure (audio, spec);
                    const auto name = juce::String (text) + " " + g.label;
                    expect (std::isfinite (g.guardPeakDb), name + ": checked");
                    expect (m.finite && m.peakDb <= guards::kPeakMaxDb + 0.05f, name + ": peak " + juce::String (m.peakDb, 2));
                    expect (m.sideLowDb <= -40.0f, name + ": side " + juce::String (m.sideLowDb, 1));
                    expect ((g.guardsFailing & (guards::bit (Guard::Silence) | guards::bit (Guard::Clip))) == 0, name);
                    expect (g.patch[P::OutHp] <= 175.0f, name + ": high-pass " + juce::String (g.patch[P::OutHp], 1));
                    failing += g.guardsFailing != 0 ? 1 : 0;
                }
            }
            logMessage (juce::String (failing) + " of " + juce::String (total) + " variations still fail a guard (thresholds: GEN-07)");

            // Tweaks are the user's own sound: no guards.
            AiService::Request tweak;
            tweak.prompt = "darker";
            tweak.hasCurrentSound = true;
            tweak.current = Patch::defaults();
            const auto t = AiService::run (tweak);
            expect (t.tweak && ! t.variants.empty() && ! std::isfinite (t.variants[0].guardPeakDb));
        }
    }
};

static GuardTests guardTests;
