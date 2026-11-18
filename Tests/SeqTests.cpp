#include <juce_core/juce_core.h>
#include "PluginProcessor.h"
#include "analysis/LoopAnalysis.h"
#include "theory/LaneLocks.h"
#include "theory/SeqHistory.h"
#include "theory/VibeDescriber.h"

using namespace vf;

// SEQ-1 (spec 2026-10-14 §4.4): lane locks, the merge every lane-rewriting action goes through, and the VIBE undo history.
namespace
{
    vibe::VibeState stateOf (const vibe::Sequencer& s, float key = 9.0f)
    {
        vibe::VibeState v;
        v.seq = s;
        for (auto p : vibe::vibeParams())
            v.params.push_back (p == P::VibeKey ? key : spec (p).def);
        return v;
    }

    int paramSlot (P p)
    {
        const auto& ps = vibe::vibeParams();
        for (size_t i = 0; i < ps.size(); ++i)
            if (ps[i] == p) return (int) i;
        return -1;
    }

    // An action's result: a new Bass pattern (switched on), a Trap drum lane and a new chord track.
    vibe::Sequencer rewritten (const vibe::Sequencer& from)
    {
        auto s = from;
        s.lanes[1] = vibe::makeStyle (5);
        s.settings[1].enabled = true;
        s.settings[1].octave = -1;
        s.drums = vibe::makeDrumStyle (3, s.drums);
        s.drums.enabled = true;
        s.slots = { 0, 3, 4, 0, vibe::kEmptySlot, vibe::kEmptySlot, vibe::kEmptySlot, vibe::kEmptySlot };
        return s;
    }
}

class SeqLockTests final : public juce::UnitTest
{
public:
    SeqLockTests() : juce::UnitTest ("SEQ-1 lane locks and merge", "Vibe") {}

    void runTest() override
    {
        beginTest ("locks: off by default, saved only when on, kept by a round trip, none in old sets");
        {
            vibe::Sequencer s;
            for (bool l : s.locked) expect (! l);
            expect (! vibe::toXml (s)->toString().contains ("locked"), "a set that never used locks saves no lock attribute");

            s.locked[1] = true;
            s.locked[(size_t) vibe::kLanes] = true;
            const auto xml = vibe::toXml (s);
            expect (xml->toString().contains ("locked=\"1\""));
            const auto back = vibe::sequencerFromXml (*xml);
            expect (back.locked == s.locked);
            expect (back == s, "everything else round-trips too");

            // An old set (written before locks) and an older single <Pattern>.
            const auto old = juce::parseXML (vibe::toXml (vibe::Sequencer {})->toString());
            for (bool l : vibe::sequencerFromXml (*old).locked) expect (! l);
            for (bool l : vibe::sequencerFromXml (*vibe::toXml (vibe::makeStyle (3))).locked) expect (! l);
        }

        beginTest ("merge without locks: the action's result, and what it changed");
        {
            const vibe::Sequencer current;
            const auto incoming = rewritten (current);
            const auto m = vibe::mergeKeepingLocks (current, incoming);
            expect (m.seq == incoming);
            expect (m.changed == vibe::LaneMask { false, true, false, false, true });
            expect (m.kept == vibe::LaneMask {});
            expect (m.chordTrack);
        }

        beginTest ("merge keeps a locked lane's pattern and settings, takes the chord track");
        {
            vibe::Sequencer current;
            current.locked[1] = true;                                       // Bass
            current.locked[2] = true;                                       // Arp: the action does not touch it
            const auto incoming = rewritten (current);
            const auto m = vibe::mergeKeepingLocks (current, incoming);
            expect (m.seq.lanes[1] == current.lanes[1] && m.seq.settings[1] == current.settings[1]);
            expect (m.seq.drums == incoming.drums && m.seq.slots == incoming.slots);
            expect (m.kept == vibe::LaneMask { false, true, false, false, false }, "kept: only a lock that protected something");
            expect (m.changed == vibe::LaneMask { false, false, false, false, true });
        }

        beginTest ("merge keeps a locked drum lane whole; the locks stay the current ones");
        {
            vibe::Sequencer current;
            current.locked[(size_t) vibe::kLanes] = true;
            current.drums.level = 0.4f;
            auto incoming = rewritten (current);
            incoming.drums.level = 0.9f;
            incoming.locked = { true, false, false, true, false };        // a vibe file's locks never replace yours
            const auto m = vibe::mergeKeepingLocks (current, incoming);
            expect (m.seq.drums == current.drums);
            expect (m.seq.locked == current.locked);
            expect (m.kept[(size_t) vibe::kLanes] && m.changed[1] && ! m.changed[(size_t) vibe::kLanes]);
        }

        beginTest ("what changed, in words");
        {
            vibe::Merge m;
            m.changed = { false, true, false, false, true };
            expectEquals (vibe::describeChange ("Jam", m), juce::String ("Jam changed Bass and Drums"));
            m.changed = { true, false, false, false, false };
            m.chordTrack = true;
            m.kept = { false, true, false, false, false };
            expectEquals (vibe::describeChange ("Set vibe", m), juce::String ("Set vibe changed Chords and the chord track - kept Bass (locked)"));
            m = {};
            m.changed = { true, true, false, false, true };
            expectEquals (vibe::describeChange ("Load vibe", m), juce::String ("Load vibe changed Chords, Bass and Drums"));
            m = {};
            m.kept = { false, true, false, false, false };
            expectEquals (vibe::describeChange ("Set vibe", m), juce::String ("Set vibe kept Bass (locked)"));
            expectEquals (vibe::describeChange ("Jam", {}), juce::String ("Jam changed nothing"));
            expectEquals (vibe::laneSlotName (vibe::kLanes), juce::String ("Drums"));
        }
    }
};

static SeqLockTests seqLockTests;

class SeqHistoryTests final : public juce::UnitTest
{
public:
    SeqHistoryTests() : juce::UnitTest ("SEQ-1 undo history", "Vibe") {}

    void runTest() override
    {
        beginTest ("the Vibe parameters a step restores");
        {
            const auto& ps = vibe::vibeParams();
            expect (paramSlot (P::VibeKey) >= 0 && paramSlot (P::PatStyle) >= 0 && paramSlot (P::VibeJam) >= 0 && paramSlot (P::PatSwing) >= 0);
            for (auto p : ps) expectEquals (spec (p).group, juce::String ("vibe"));
            expect (paramSlot (P::FltCutoff) < 0, "the sound is not part of the VIBE history");
        }

        beginTest ("undo / redo round trip: sequencer and the parameters the step changed");
        {
            vibe::History h;
            const auto a = stateOf (vibe::Sequencer {}, 9.0f);
            const auto b = stateOf (rewritten (a.seq), 2.0f);
            h.record ("Set vibe", a, b);
            expect (h.canUndo() && ! h.canRedo());
            expectEquals (h.undoName(), juce::String ("Set vibe"));
            const auto u = h.undo (b);
            expect (u.has_value() && u->state.seq == a.seq);
            expectEquals (u->name, juce::String ("Set vibe"));
            const int key = paramSlot (P::VibeKey);
            expect (u->touch[(size_t) key] && std::abs (u->state.params[(size_t) key] - 9.0f) < 1.0e-6f);
            int touched = 0;
            for (bool t : u->touch) touched += t ? 1 : 0;
            expectEquals (touched, 1, "only the parameter the step changed");
            expect (! h.canUndo() && h.canRedo());
            expectEquals (h.redoName(), juce::String ("Set vibe"));
            const auto r = h.redo (a);
            expect (r.has_value() && r->state.seq == b.seq && std::abs (r->state.params[(size_t) key] - 2.0f) < 1.0e-6f);
            expect (h.canUndo() && ! h.canRedo());
            expect (! h.redo (b).has_value());
        }

        beginTest ("redo restores the state at the undo, and a new step clears redo");
        {
            vibe::History h;
            const auto a = stateOf (vibe::Sequencer {});
            auto bSeq = a.seq;
            bSeq.lanes[2].steps[0].velocity = 33;
            const auto b = stateOf (bSeq);
            h.record ("Edit Arp steps", a, b);
            auto later = b;                                     // something no step recorded (a pack scan resolving a kit)
            later.seq.drums.kit = 2;
            const auto u = h.undo (later);
            expect (u.has_value() && u->state.seq == a.seq);
            const auto r = h.redo (a);
            expect (r.has_value() && r->state.seq == later.seq, "redo gives back what was there when you pressed Undo");
            h.undo (later);
            auto c = a;
            c.seq.seed = 77;
            h.record ("Groove", a, c);
            expect (! h.canRedo());
        }

        beginTest ("100 steps: the oldest go");
        {
            vibe::History h;
            auto s = stateOf (vibe::Sequencer {});
            for (int i = 0; i < 101; ++i)
            {
                auto next = s;
                next.seq.seed = (uint32_t) (i + 2);
                h.record ("Step " + juce::String (i), s, next);
                s = next;
            }
            expectEquals (h.size(), vibe::History::kMaxSteps);
            vibe::VibeState at = s;
            int undone = 0;
            while (auto u = h.undo (at)) { at = u->state; ++undone; }
            expectEquals (undone, 100);
            expectEquals ((int) at.seq.seed, 2, "the first step (seed 1 -> 2) was dropped");
        }

        beginTest ("a gesture (a drag) is one step; the next action is a new one");
        {
            vibe::History h;
            const auto first = stateOf (vibe::Sequencer {});
            auto s = first;
            h.beginGesture();
            for (int i = 0; i < 30; ++i)
            {
                auto next = s;
                next.seq.lanes[0].steps[0].velocity = (uint8_t) (40 + i);
                h.record ("Edit Chords steps", s, next);
                s = next;
            }
            h.endGesture();
            expectEquals (h.size(), 1);
            auto other = s;
            other.seq.settings[1].enabled = true;
            h.record ("Bass on", s, other);
            expectEquals (h.size(), 2);
            h.undo (other);
            const auto u = h.undo (s);
            expect (u.has_value() && u->state.seq == first.seq);
            const auto r = h.redo (first);
            expect (r.has_value() && r->state.seq == s.seq);

            // A gesture left open (a lost mouse-up): the next gesture still starts a new step.
            vibe::History g;
            g.beginGesture();
            g.record ("Edit drums", first, s);
            g.beginGesture();
            g.record ("Edit drums", s, other);
            expectEquals (g.size(), 2);
        }

        beginTest ("an action during a drag is its own step; record says which step holds the change");
        {
            vibe::History h;
            auto s0 = stateOf (vibe::Sequencer {});
            auto s1 = s0; s1.seq.drums.vel[0][1] = 90;
            auto s2 = s1; s2.seq.lanes[1].steps[0].on = true;
            auto s3 = s2; s3.seq.drums.vel[0][1] = 60;
            h.beginGesture();
            const auto drag = h.record ("Edit drums", s0, s1);
            const auto jam = h.record ("Jam", s1, s2);                    // Jam re-plans while the mouse is down
            const auto more = h.record ("Edit drums", s2, s3);
            h.endGesture();
            expect (drag != 0 && jam != 0 && jam != drag && more != jam);
            expectEquals (h.size(), 3, "Jam did not disappear into the drag");
            const auto u = h.undo (s3);
            expect (u.has_value() && u->state.seq == s2.seq);
            expectEquals (h.undoName(), juce::String ("Jam"));
            expectEquals ((int) h.record ("Nothing", s2, s2), 0, "no change: no step to undo");
        }

        beginTest ("no change: no step; ids follow the newest step");
        {
            vibe::History h;
            const auto a = stateOf (vibe::Sequencer {});
            h.record ("Nothing", a, a);
            expectEquals (h.size(), 0);
            expectEquals ((int) h.topId(), 0);
            auto b = a;
            b.seq.seed = 5;
            h.record ("One", a, b);
            const auto one = h.topId();
            auto c = b;
            c.seq.seed = 6;
            h.record ("Two", b, c);
            expect (h.topId() != one && h.topId() != 0);
            h.undo (c);
            expect (h.topId() == one);
        }

        beginTest ("stored states leave out compiled pattern lines and compile them again");
        {
            vibe::Sequencer s;
            s.drums.lineText[0] = "kick*4";
            s.drums.lines[0] = vibe::compileLine ("kick*4").line;
            s.drums.lineText[1] = "snare(";                               // does not compile: the grid plays
            expect (s.drums.lines[0].active());
            const auto small = vibe::History::compact (s);
            expect (! small.drums.lines[0].active() && small.drums.lineText[0] == "kick*4");
            expect (vibe::History::expand (small) == s);

            vibe::History h;
            const auto a = stateOf (s);
            auto b = a;
            b.seq.drums.vel[0][3] = 100;
            h.record ("Edit drums", a, b);
            const auto u = h.undo (b);
            expect (u.has_value() && u->state.seq == a.seq, "lines come back compiled");
        }
    }
};

static SeqHistoryTests seqHistoryTests;

class SeqProcessorTests final : public juce::UnitTest
{
public:
    SeqProcessorTests() : juce::UnitTest ("SEQ-1 actions keep locked lanes and can be undone", "Vibe") {}

    static float value (VibeForgeProcessor& p, P id) { return p.getApvts().getRawParameterValue (spec (id).id)->load(); }
    static void set (VibeForgeProcessor& p, P id, float real) { p.getParam (id)->setValueNotifyingHost (spec (id).normalise (real)); }
    static void lock (VibeForgeProcessor& p, int slot)
    {
        auto s = p.getSequencer();
        s.locked[(size_t) slot] = true;
        p.editSequencer (s, "Lock " + vibe::laneSlotName (slot));
    }
    // A loop's reading (AL-05) by hand: kick and snare, a pushed 16th, four chords in D minor.
    static loops::Result loop()
    {
        loops::Result r;
        r.ok = true;
        r.hasDrums = true;
        r.drums.enabled = true;
        r.drums.edited = true;
        r.drums.length = 16;
        r.drums.vel[0][0] = r.drums.vel[0][8] = 110;
        r.drums.vel[1][4] = r.drums.vel[1][12] = 100;
        r.groove.length = 16;
        r.groove.offsetMs[2] = 6.0f;
        r.swing = 0.3f;
        r.hasChords = true;
        r.key = 2;
        r.scale = theory::Scale::Minor;
        r.chords.resize (4);
        r.slots = { 0, 5, 2, 6, vibe::kEmptySlot, vibe::kEmptySlot, vibe::kEmptySlot, vibe::kEmptySlot };
        r.summary = "test loop";
        return r;
    }

    void runTest() override
    {
        beginTest ("an edit is one named step; undo and redo give back each state; a drag is one step");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            const auto original = proc.getSequencer();
            auto s = original;
            s.lanes[1].steps[3].on = true;
            s.lanes[1].edited = true;
            proc.editSequencer (s, "Edit Bass steps");
            expectEquals (proc.vibeHistory().undoName(), juce::String ("Edit Bass steps"));
            expect (proc.undoVibe() && proc.getSequencer() == original);
            expect (proc.redoVibe() && proc.getSequencer() == s);
            expect (! proc.redoVibe());
            proc.beginVibeGesture();
            for (int v = 20; v < 30; ++v)
            {
                auto t = proc.getSequencer();
                t.lanes[1].steps[3].velocity = (uint8_t) v;
                proc.editSequencer (t, "Edit Bass steps");
            }
            proc.endVibeGesture();
            expectEquals (proc.vibeHistory().size(), 2);
            expect (proc.undoVibe() && proc.getSequencer() == s);
        }

        beginTest ("Set vibe: one step with its key and style; a locked Chords lane keeps its grid and the style parameter");
        {
            const juce::String text ("dark reggaeton in F# minor");
            const auto d = theory::describeVibe (text, (uint32_t) text.hashCode());
            expect (d.patternStyle >= 0 && d.key != 9);

            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.tickForTests();
            const auto before = proc.getSequencer();
            const float key = value (proc, P::VibeKey), style = value (proc, P::PatStyle);
            proc.applyVibeDescription (text);
            expectEquals (juce::roundToInt (value (proc, P::VibeKey)), d.key);
            expectEquals (proc.getSequencer().lanes[0].style, d.patternStyle);
            expectEquals (proc.vibeHistory().undoName(), juce::String ("Set vibe"));
            expect (proc.laneReport().text.startsWith ("Set vibe changed Chords"), proc.laneReport().text);
            expect (proc.undoVibe());
            proc.tickForTests();                                   // the style parameter must not regenerate the restored lane
            expect (proc.getSequencer() == before);
            expect (std::abs (value (proc, P::VibeKey) - key) < 1.0e-4f && std::abs (value (proc, P::PatStyle) - style) < 1.0e-4f);

            auto lockedOwner = std::make_unique<VibeForgeProcessor>(); auto& locked = *lockedOwner;
            locked.tickForTests();
            lock (locked, 0);
            const auto chords = locked.getSequencer().lanes[0];
            locked.applyVibeDescription (text);
            locked.tickForTests();
            expect (locked.getSequencer().lanes[0] == chords);
            expect (std::abs (value (locked, P::PatStyle) - style) < 1.0e-4f, "the style parameter stays with the locked lane");
            expectEquals (juce::roundToInt (value (locked, P::VibeKey)), d.key, "the key still changes");
            expect (locked.laneReport().text.contains ("kept Chords (locked)"), locked.laneReport().text);
        }

        beginTest ("Jam: one step; a locked drum lane stays as it was; an undo is not planned over");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            auto s = proc.getSequencer();
            s.drums = vibe::makeDrumStyle (6, s.drums);                    // boom bap, off
            proc.editSequencer (s, "Drums style");
            lock (proc, vibe::kLanes);
            const auto drums = proc.getSequencer().drums;
            const int steps = proc.vibeHistory().size();
            set (proc, P::VibeJam, 1.0f);
            proc.tickForTests();
            expect (proc.getSequencer().drums == drums, "Jam would have switched the drums on");
            expectEquals (proc.vibeHistory().size(), steps + 1);
            expectEquals (proc.vibeHistory().undoName(), juce::String ("Jam"));
            expect (proc.laneReport().text.startsWith ("Jam changed") && proc.laneReport().text.contains ("kept Drums (locked)"),
                    proc.laneReport().text);
            const auto planned = proc.getSequencer();
            expect (proc.undoVibe());
            const auto undone = proc.getSequencer();
            expect (! (undone == planned));
            for (int i = 0; i < 3; ++i)
                proc.tickForTests();
            expect (proc.getSequencer() == undone, "Jam does not plan the lanes again after an undo");
            expect (value (proc, P::VibeJam) > 0.5f && value (proc, P::VibeOn) > 0.5f, "Jam stays on");
        }

        beginTest ("Extract groove and chords: a locked drum lane is kept; the chord track and groove are taken");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            lock (proc, vibe::kLanes);
            const auto drums = proc.getSequencer().drums;
            const auto r = loop();
            proc.applyLoop (r);
            const auto& s = proc.getSequencer();
            expect (s.drums == drums);
            expect (s.slots == r.slots && s.numSlots == 4 && s.grooveIndex == vibe::kLoopGroove);
            expectEquals (proc.vibeHistory().undoName(), juce::String ("Extract groove and chords"));
            expect (proc.laneReport().text.contains ("the chord track") && proc.laneReport().text.contains ("kept Drums (locked)"),
                    proc.laneReport().text);
        }

        beginTest ("undoing Extract switches Jam back on without Jam planning over the restored lanes");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            set (proc, P::VibeJam, 1.0f);
            proc.tickForTests();
            const auto jammed = proc.getSequencer();
            proc.applyLoop (loop());
            proc.tickForTests();
            expect (value (proc, P::VibeJam) < 0.5f);
            expect (proc.undoVibe());
            expect (value (proc, P::VibeJam) > 0.5f);
            for (int i = 0; i < 3; ++i)
                proc.tickForTests();
            expect (proc.getSequencer() == jammed);
        }

        beginTest ("loading a vibe: its lanes and settings; a locked lane and your locks stay; one step");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            lock (proc, 2);
            const auto arp = proc.getSequencer().lanes[2];
            const auto arpSettings = proc.getSequencer().settings[2];
            vibe::Sequencer incoming;
            incoming.lanes[2] = vibe::makeStyle (1);
            incoming.settings[2].enabled = true;
            incoming.lanes[1] = vibe::makeStyle (8);
            incoming.locked[0] = true;
            auto patch = proc.getPatchFromParameters();
            patch[P::VibeKey] = 4.0f;
            proc.loadVibe (patch, &incoming, "dreamy");
            const auto& s = proc.getSequencer();
            expect (s.lanes[2] == arp && s.settings[2] == arpSettings);
            expect (s.lanes[1] == incoming.lanes[1]);
            expect (s.locked == vibe::LaneMask { false, false, true, false, false });
            expectEquals (juce::roundToInt (value (proc, P::VibeKey)), 4);
            expectEquals (proc.vibeHistory().undoName(), juce::String ("Load vibe"));
            expect (proc.laneReport().text.contains ("kept Arp (locked)"), proc.laneReport().text);
            expect (proc.vibeText == "dreamy");
            expect (proc.undoVibe());
            expectEquals (juce::roundToInt (value (proc, P::VibeKey)), 9);
        }

        beginTest ("the Chords lane's style from the lane editor: one step; undo is not regenerated");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.tickForTests();
            const auto before = proc.getSequencer();
            proc.setChordsStyle (5);
            expectEquals (proc.getSequencer().lanes[0].style, 5);
            expectEquals (juce::roundToInt (value (proc, P::PatStyle)), 5);
            proc.tickForTests();
            expect (proc.undoVibe());
            proc.tickForTests();
            expect (proc.getSequencer() == before);
            expectEquals (juce::roundToInt (value (proc, P::PatStyle)), 0);
        }

        beginTest ("a set plays the same with or without locks (audio and MIDI, sample for sample)");
        {
            struct Head final : juce::AudioPlayHead
            {
                double ppq = 0.0;
                juce::Optional<PositionInfo> getPosition() const override
                {
                    PositionInfo info;
                    info.setIsPlaying (true);
                    info.setBpm (120.0);
                    info.setPpqPosition (ppq);
                    info.setTimeSignature (TimeSignature { 4, 4 });
                    return info;
                }
            };
            auto render = [] (bool locked, std::vector<float>& audio, std::vector<juce::String>& midiOut)
            {
                constexpr double sr = 48000.0;
                constexpr int block = 256;
                auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
                Head head;
                proc.setPlayConfigDetails (0, 2, sr, block);
                proc.prepareToPlay (sr, block);
                proc.setPlayHead (&head);
                set (proc, P::VibeOn, 1.0f);
                set (proc, P::PatOn, 1.0f);
                set (proc, P::PatSource, 1.0f);                         // Chord Track: plays with the transport
                set (proc, P::MidiOut, 1.0f);
                auto s = proc.getSequencer();
                for (auto& ls : s.settings) ls.enabled = true;
                s.settings[1].output = vibe::LaneOutput::Both;
                s.drums.enabled = true;
                if (locked)
                    s.locked.fill (true);
                proc.setSequencer (s, true);
                juce::AudioBuffer<float> buffer (2, block);
                juce::MidiBuffer midi;
                for (int b = 0; b < 400; ++b)                            // ~2 s: two bars
                {
                    buffer.clear();
                    midi.clear();
                    proc.processBlock (buffer, midi);
                    for (int i = 0; i < block; ++i)
                        audio.push_back (buffer.getSample (0, i) + 0.5f * buffer.getSample (1, i));
                    for (const auto meta : midi)
                        midiOut.push_back (juce::String (b) + ":" + juce::String (meta.samplePosition) + ":"
                                           + juce::String::toHexString (meta.data, meta.numBytes));
                    head.ppq += block / (sr * 60.0 / 120.0);
                }
            };
            std::vector<float> plain, withLocks;
            std::vector<juce::String> plainMidi, lockedMidi;
            render (false, plain, plainMidi);
            render (true, withLocks, lockedMidi);
            float peak = 0.0f;
            for (float v : plain) peak = std::max (peak, std::abs (v));
            expect (peak > 1.0e-3f, "the set plays");
            expect (! plainMidi.empty(), "the MIDI lane plays");
            expect (plain == withLocks, "locks do not touch the audio");
            expect (plainMidi == lockedMidi, "locks do not touch the MIDI out");
        }

        beginTest ("an action that changes nothing offers no Undo; closing the editor ends a drag");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.applyVibeDescription ("happy house chords");
            const int steps = proc.vibeHistory().size();
            expect (proc.laneReport().step != 0);
            proc.applyVibeDescription ("happy house chords");             // the same again: nothing changes
            expectEquals (proc.vibeHistory().size(), steps);
            expectEquals ((int) proc.laneReport().step, 0, "its toast must not undo the step before it");

            proc.beginVibeGesture();
            auto s = proc.getSequencer();
            s.drums.vel[0][3] = 80;
            proc.editSequencer (s, "Edit drums");
            proc.setEditorOpen (false);                                    // the window closed mid-drag: no mouse-up
            s.drums.vel[0][3] = 70;
            proc.editSequencer (s, "Edit drums");
            expectEquals (proc.vibeHistory().size(), steps + 2);
        }

        beginTest ("a toast's Undo only takes back its own step; a set restore clears the history; old sets: no locks");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            auto s = proc.getSequencer();
            s.seed = 3;
            proc.editSequencer (s, "A");
            const auto id = proc.vibeHistory().topId();
            s.seed = 4;
            proc.editSequencer (s, "B");
            expect (! proc.undoVibeStep (id));
            expect (proc.undoVibeStep (proc.vibeHistory().topId()) && proc.getSequencer().seed == 3);

            juce::MemoryBlock state;
            proc.getStateInformation (state);
            proc.setStateInformation (state.getData(), (int) state.getSize());
            expect (! proc.vibeHistory().canUndo() && ! proc.vibeHistory().canRedo());
            for (bool l : proc.getSequencer().locked)
                expect (! l);
        }
    }
};

static SeqProcessorTests seqProcessorTests;
