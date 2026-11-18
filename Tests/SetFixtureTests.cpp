// EXP-02: every frozen set (Tests/fixtures/sets, made by main) renders bit for bit as main rendered it, reports the same
// latency, and saves again what main saved again after restoring it. A branch that changes one of these on purpose lists
// it in known_differences.json with the reason, the queue item that removes it and the hash it produces instead; a
// listed render that matches main again fails, so the item that fixes it also removes it. The fixtures themselves are
// pinned by kFrozenDigest. See SetFixtures.h for the tool that finds where two builds differ.
#include "SetFixtures.h"
#include <juce_events/juce_events.h>
#include <map>

using namespace vftest::sets;

namespace
{
// Every state file and reference (fixturesDigest). Only main changes it, re-recording for a change approved by the maintainer, and the
// commit says why: a branch that edits the fixtures to pass fails here.
// FIX-01 (queue item, approved): 30_sample_layer's round trip re-recorded, its sample now saved again bit-exact.
// FIX-02, approved by the maintainer 2026-11-03: reported latency rounded from the summed fractional delays (55 latencies
// re-recorded, every hash unchanged).
// FIX-04, approved by the maintainer 2026-11-04: the drums wait for the voices (9 samples, 8 at 96 kHz realtime); 8 renders and 3
// round trips of 20_vibe_lanes, 21_vibe_solo_keys and 92_au_vibe_lanes re-recorded, latencies unchanged.
constexpr const char* kFrozenDigest = "2f51e075c1417d24";

#if defined(__has_feature)
 #if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
  #define VF_SETS_SANITIZER 1
 #endif
#endif
#ifndef VF_SETS_SANITIZER
 #define VF_SETS_SANITIZER 0
#endif
constexpr double kBudgetSeconds = 60.0;
} // namespace

class SetFixtureTests final : public juce::UnitTest
{
public:
    SetFixtureTests() : juce::UnitTest ("Saved sets render as main rendered them (EXP-02)", "Sets") {}

    void runTest() override
    {
        juce::ScopedJuceInitialiser_GUI gui;
        const bool update = juce::SystemStats::getEnvironmentVariable ("VF_UPDATE_SETS", {}) == "1";
        const double start = juce::Time::getMillisecondCounterHiRes();

        beginTest ("the fixtures are main's, untouched");
        References refs;
        juce::String error;
        expect (readReferences (refs, error), error);
        std::vector<KnownDifference> known;
        juce::String knownError;
        expect (readKnownDifferences (known, knownError), knownError);
        if (update)
        {
            const auto branch = currentBranch();
            if (branch != "main")
            {
                expect (false, "VF_UPDATE_SETS re-records main's references: only on main (this is \"" + branch + "\")");
                return;
            }
        }
        else
        {
            const auto digest = fixturesDigest (refs);
            expect (digest == kFrozenDigest, "the fixtures changed (digest " + digest + ", frozen " + kFrozenDigest
                                                 + "): only main re-records them, for a change approved by the maintainer");
        }
        std::map<juce::String, const KnownDifference*> byName;
        for (const auto& k : known)
        {
            const bool names = std::any_of (refs.renders.begin(), refs.renders.end(), [&] (const Reference& r) { return r.name == k.render; })
                            || std::any_of (refs.states.begin(), refs.states.end(), [&] (const StateCheck& s)
                                            { return s.state + "#resave" == k.render || s.state + "#resave-render" == k.render; });
            expect (names, "a known difference names no render or state: " + k.render);
            byName[k.render] = &k;
        }

        // Main's hash, or the branch's known one. Returns whether `got` is acceptable; logs or fails.
        int same = 0, knownDiffering = 0;
        auto check = [&] (const juce::String& name, const juce::String& got, const juce::String& want, const juce::String& detail)
        {
            const auto k = byName.find (name);
            if (got == want)
            {
                ++same;
                expect (k == byName.end(), name + " is as main again: remove its known difference (" + (k != byName.end() ? k->second->item : "") + ")");
            }
            else if (k != byName.end())
            {
                expect (got == k->second->hash, name + " differs from main and from its known difference (" + k->second->item + "): hash "
                                                    + got + ", listed " + k->second->hash + "; " + detail);
                ++knownDiffering;
                logMessage ("known difference " + name + " (" + k->second->item + ", " + k->second->reason + "): " + detail);
            }
            else
                expect (false, name + " differs from main (hash " + got + ", main " + want + "): " + detail + ". Where: VibeForgeTests "
                                   + (name.contains ("#") ? "--resave-set " + name.upToFirstOccurrenceOf ("#", false, false)
                                                                + " out.state (here and on main), then compare the two"
                                                          : "--diff-set " + name + " <main's VibeForgeTests>"));
        };

        beginTest ("every saved set renders bit-identically to main, with main's latency and no NaN / Inf");
        References recorded;
        recorded.madeBy = "main, re-recorded " + juce::Time::getCurrentTime().formatted ("%Y-%m-%d");
        std::map<juce::String, juce::MemoryBlock> states;
        for (const auto& ref : refs.renders)
        {
            auto& state = states[ref.state];
            juce::String loadError;
            if (state.isEmpty() && ! loadState (folder().getChildFile (ref.state), state, loadError))
            {
                expect (false, loadError);
                continue;
            }
            const auto r = render (state, ref.spec);
            if (update)
            {
                recorded.renders.push_back (referenceFor (ref.name, ref.state, ref.spec, r));
                continue;
            }
            expectEquals (r.nonFinite, 0, ref.name + ": NaN / Inf samples");
            expect (r.peakDb() > kSilenceDb, ref.name + " renders silence");
            expectEquals (r.latency, ref.latency, ref.name + ": the latency the host is told");
            check (ref.name, hashString (r.hash), ref.hash,
                   juce::String::formatted ("peak %.2f dBFS (main %.2f), rms %.2f dBFS (main %.2f), MIDI out %d (main %d)", r.peakDb(),
                                            ref.peakDb, r.rmsDb(), ref.rmsDb, (int) r.midi.size(), ref.midiEvents));
        }

        beginTest ("restored, saved again and restored once more: the same set (what it keeps and how it renders)");
        for (const auto& s : refs.states)
        {
            auto& state = states[s.state];
            juce::String loadError;
            if (state.isEmpty() && ! loadState (folder().getChildFile (s.state), state, loadError))
            {
                expect (false, loadError);
                continue;
            }
            const auto again = resave (state);
            // The saved-again set plays as main's saved-again set did (its first render's settings).
            const auto first = std::find_if (refs.renders.begin(), refs.renders.end(), [&] (const Reference& r) { return r.state == s.state; });
            if (first == refs.renders.end())
            {
                expect (false, s.state + " has no render");
                continue;
            }
            const auto r = render (again.state, first->spec);
            if (update)
            {
                recorded.states.push_back ({ s.state, again.digest, hashString (r.hash) });
                continue;
            }
            check (s.state + "#resave", again.digest, s.resave, "MidiLearn / Extra / Sample / Morph / Sequencer / LaneSounds or a parameter");
            check (s.state + "#resave-render", hashString (r.hash), s.resaveRender, "the saved-again set renders " + first->name + " differently");
        }

        beginTest ("the hot drive states feed Drive at least 12 dB above the defaults");
        {
            const auto level = [&] (const juce::String& file)
            {
                juce::MemoryBlock state;
                juce::String loadError;
                expect (loadState (folder().getChildFile (file), state, loadError), loadError);
                return voiceLevelDb (state);
            };
            const double gain = level ("50_drive_tube_hot.state") - level ("00_defaults.state");
            expect (gain >= kHotGainDb, "hot input is only +" + juce::String (gain, 1) + " dB");
        }

        if (update)
        {
            juce::String writeError;
            expect (writeReferences (recorded, writeError), writeError);
            logMessage ("re-recorded " + juce::String ((int) recorded.renders.size()) + " renders in " + referencesFile().getFullPathName()
                        + "; new digest " + fixturesDigest (recorded) + ": put it in kFrozenDigest and say why in the commit");
            return;
        }
        const double seconds = (juce::Time::getMillisecondCounterHiRes() - start) / 1000.0;
        logMessage (juce::String::formatted ("%d renders and %d round trips: %d as main, %d known differences, %.1f s", (int) refs.renders.size(),
                                             (int) refs.states.size(), same, knownDiffering, seconds));
        if (! VF_SETS_SANITIZER)
            expect (seconds < kBudgetSeconds, "the set fixtures took " + juce::String (seconds, 1) + " s (budget 60 s)");
    }
};

static SetFixtureTests setFixtureTests;
