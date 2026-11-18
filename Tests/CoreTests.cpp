#include <juce_core/juce_core.h>
#include "TestHelpers.h"
#include "core/Handoff.h"
#include "core/PatchApplier.h"
#include "midi/MidiLearn.h"

using namespace vf;
using namespace vftest;

namespace
{
    struct Tracked
    {
        static inline int alive = 0;
        int value;
        explicit Tracked (int v) : value (v) { ++alive; }
        ~Tracked() { --alive; }
    };
}

class CoreTests final : public juce::UnitTest
{
public:
    CoreTests() : juce::UnitTest ("Core (handoff, patch apply, MIDI learn)", "M1") {}

    void runTest() override
    {
        beginTest ("handoff: audio sees latest, old objects freed only by collectGarbage");
        {
            {
                Handoff<Tracked> h;
                h.publish (std::make_unique<Tracked> (1));
                h.publish (std::make_unique<Tracked> (2));   // replaces unseen pending (freed immediately)
                expectEquals (Tracked::alive, 1);
                auto* cur = h.acquire();
                expect (cur != nullptr && cur->value == 2);
                h.publish (std::make_unique<Tracked> (3));
                cur = h.acquire();
                expectEquals (cur->value, 3);
                expectEquals (Tracked::alive, 2);             // #2 waits in the return FIFO
                h.collectGarbage();
                expectEquals (Tracked::alive, 1);
                h.requestClear();
                expect (h.acquire() == nullptr);
                h.collectGarbage();
                expectEquals (Tracked::alive, 0);
                h.publish (std::make_unique<Tracked> (4));
            }
            expectEquals (Tracked::alive, 0);                 // destructor cleans everything
        }

        beginTest ("patch applier: fade out, swap, ack, host sync, override dropped");
        {
            PatchApplier a;
            Patch target = Patch::defaults();
            Patch wanted = Patch::defaults();
            wanted[P::FltCutoff] = 321.0f;
            wanted[P::VibeKey] = 3.0f;                  // Session scope must NOT be overridden
            expect (a.request (wanted));
            expect (! a.request (wanted), "second request while busy must be refused");

            bool swapped = false;
            for (int block = 0; block < 100 && ! swapped; ++block)
            {
                a.audioBeginBlock();
                swapped = a.audioBeginSubBlock (64, 48000.0);
            }
            expect (swapped);
            expectEquals (a.fadeStartGain(), 0.0f);

            Patch t = target;
            a.audioApplyOverride (t);
            expectEquals (t[P::FltCutoff], 321.0f);
            expectEquals (t[P::VibeKey], target[P::VibeKey]);

            bool synced = false;
            a.messageTick ([&] (const Patch& p) { synced = true; expectEquals (p[P::FltCutoff], 321.0f); });
            expect (synced);

            for (int block = 0; block < 100; ++block)
            {
                a.audioBeginBlock();
                a.audioBeginSubBlock (64, 48000.0);
            }
            expectEquals (a.fadeEndGain(), 1.0f);
            Patch t2 = target;
            a.audioApplyOverride (t2);
            expectEquals (t2[P::FltCutoff], target[P::FltCutoff]);   // override dropped after sync
            expect (! a.busy());
        }

        beginTest ("MIDI learn: arm, learn, apply, xml round-trip");
        {
            MidiLearn ml;
            ControlLayer layer;
            Patch cur = Patch::defaults();
            ml.arm (P::FltCutoff);
            juce::MidiBuffer mb;
            mb.addEvent (juce::MidiMessage::controllerEvent (1, 21, 127), 0);
            ml.process (mb, cur, layer);
            expectEquals (ml.ccForParam (P::FltCutoff), 21);
            int cc = -1, param = -1;
            expect (ml.popLearned (cc, param));
            expectEquals (cc, 21);

            Patch applied = cur;
            layer.applyTo (applied);
            expectWithinAbsoluteError (applied[P::FltCutoff], 20000.0f, 1.0f);

            // mirror -> override stops
            layer.mirrored[(size_t) idx (P::FltCutoff)].store (layer.seq[(size_t) idx (P::FltCutoff)].load());
            Patch applied2 = cur;
            layer.applyTo (applied2);
            expectEquals (applied2[P::FltCutoff], cur[P::FltCutoff]);

            auto xml = ml.toXml();
            MidiLearn ml2;
            ml2.fromXml (*xml);
            expectEquals (ml2.ccForParam (P::FltCutoff), 21);
            expectEquals (ml2.ccForParam (P::MacroEnergy), 70);   // Akai default survived
        }

        beginTest ("MIDI learn: scene pads - notes with a channel, momentary and toggle CC, older absolute maps");
        {
            MidiLearn ml;
            ControlLayer layer;
            Patch cur = Patch::defaults();
            auto hitsFor = [&] (const juce::MidiMessage& msg)
            {
                juce::MidiBuffer mb;
                mb.addEvent (msg, 0);
                MidiLearn::Hits hits;
                ml.process (mb, cur, layer, &hits);
                return hits;
            };

            // A pad that sends a note on channel 10 (Akai MPK default).
            ml.arm (P::SceneBuild, CcMode::PadMomentary);
            expectEquals (hitsFor (juce::MidiMessage::noteOn (10, 36, (juce::uint8) 100)).count, 1, "the learning press already hits");
            int ch = 0;
            expectEquals (ml.noteForParam (P::SceneBuild, &ch), 36);
            expectEquals (ch, 10);
            expect (ml.consumesNote (10, 36) && ! ml.consumesNote (1, 36), "only its own channel is kept from the synth");
            auto h = hitsFor (juce::MidiMessage::noteOn (10, 36, (juce::uint8) 90));
            expect (h.count == 1 && h.params[0] == idx (P::SceneBuild));
            expectEquals (hitsFor (juce::MidiMessage::noteOff (10, 36)).count, 0);
            expectEquals (hitsFor (juce::MidiMessage::noteOn (1, 36, (juce::uint8) 90)).count, 0, "other channels play normally");

            // Momentary CC pad: press fires, release does not; no value is written for it.
            ml.arm (P::SceneDrop, CcMode::PadMomentary);
            hitsFor (juce::MidiMessage::controllerEvent (1, 20, 127));
            expectEquals (ml.ccForParam (P::SceneDrop), 20);
            expectEquals (hitsFor (juce::MidiMessage::controllerEvent (1, 20, 0)).count, 0);
            expectEquals (hitsFor (juce::MidiMessage::controllerEvent (1, 20, 127)).count, 1);
            expectEquals (hitsFor (juce::MidiMessage::controllerEvent (1, 20, 0)).count, 0);
            expect (cur[P::SceneDrop] < 0.5f, "pads hit, they do not set the parameter");

            // Toggle CC pad: every change is a press.
            ml.arm (P::SceneFill, CcMode::PadToggle);
            hitsFor (juce::MidiMessage::controllerEvent (1, 21, 127));
            expectEquals (hitsFor (juce::MidiMessage::controllerEvent (1, 21, 0)).count, 1);
            expectEquals (hitsFor (juce::MidiMessage::controllerEvent (1, 21, 127)).count, 1);

            // A pad learned by an older version (absolute) behaves as momentary.
            ml.arm (P::SceneWashOut, CcMode::Absolute);
            hitsFor (juce::MidiMessage::controllerEvent (1, 22, 127));
            expectEquals (hitsFor (juce::MidiMessage::controllerEvent (1, 22, 0)).count, 0);
            expectEquals (hitsFor (juce::MidiMessage::controllerEvent (1, 22, 127)).count, 1);

            // Learning a note replaces the CC mapping of that scene, and everything survives XML.
            ml.arm (P::SceneDrop, CcMode::PadMomentary);
            hitsFor (juce::MidiMessage::noteOn (10, 37, (juce::uint8) 100));
            expectEquals (ml.ccForParam (P::SceneDrop), -1);
            MidiLearn copy;
            copy.fromXml (*ml.toXml());
            expectEquals (copy.noteForParam (P::SceneDrop, &ch), 37);
            expectEquals (copy.noteForParam (P::SceneBuild, &ch), 36);
            expectEquals (ch, 10);
            expectEquals (copy.ccForParam (P::SceneFill), 21);
            auto maps = copy.mappings();
            const auto fill = std::find_if (maps.begin(), maps.end(), [] (const MidiLearn::Mapping& m) { return m.param == P::SceneFill; });
            expect (fill != maps.end() && fill->mode == CcMode::PadToggle);
        }

        beginTest ("MIDI learn: soft takeover for absolute knobs, relative modes");
        {
            MidiLearn ml;
            ControlLayer layer;
            Patch cur = Patch::defaults();                 // macro energy = 0.5
            auto send = [&] (int cc, int v)
            {
                juce::MidiBuffer mb;
                mb.addEvent (juce::MidiMessage::controllerEvent (1, cc, v), 0);
                ml.process (mb, cur, layer);
            };
            const auto seq0 = layer.seq[(size_t) idx (P::MacroEnergy)].load();
            send (70, 5);                                  // far from 0.5 -> ignored
            expect (layer.seq[(size_t) idx (P::MacroEnergy)].load() == seq0);
            send (70, 70);                                 // crossed 0.5 -> picked up
            expect (layer.seq[(size_t) idx (P::MacroEnergy)].load() != seq0);

            ml.arm (P::MacroTone, CcMode::RelativeTwos);
            send (30, 3);                                  // learn + +3 step
            const float v = layer.value[(size_t) idx (P::MacroTone)].load();
            expectWithinAbsoluteError (v, 0.53f, 1e-3f);
            send (30, 126);                                // -2 step (accumulates on 0.53)
            expectWithinAbsoluteError (layer.value[(size_t) idx (P::MacroTone)].load(), 0.51f, 1e-3f);   // ticks accumulate: 0.53 - 0.02
        }
    }
};

static CoreTests coreTests;
