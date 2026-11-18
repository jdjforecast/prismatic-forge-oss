#include <juce_audio_processors/juce_audio_processors.h>
#include "TestHelpers.h"
#include "PluginProcessor.h"
#include "analysis/SampleIO.h"
#include "analysis/SampleService.h"
#include "core/Morph.h"
#include "params/ParamTable.h"
#include "theory/LaneSounds.h"
#include <CoreFoundation/CoreFoundation.h>
#include <cmath>

using namespace vf;

// FIX-05: two restore gaps FIX-03 found. (1) The newest restore wins, whichever thread each restore came from: a host-thread
// restore still queued when a newer one runs on the message thread used to land afterwards and win. (2) A set whose sample
// can't be read (FLAC unreadable, file missing) saves its <Sample> back as it came instead of dropping it.
namespace
{
    SampleDataPtr tone (double hz, double seconds, const juce::String& name)
    {
        const double sr = 44100.0;
        const int n = (int) (seconds * sr);
        juce::AudioBuffer<float> b (2, n);
        for (int i = 0; i < n; ++i)
        {
            const float v = (float) (0.89 * std::sin (2.0 * juce::MathConstants<double>::pi * hz * i / sr));
            b.setSample (0, i, v);
            b.setSample (1, i, -v * 0.7f);
        }
        return sampleio::fromBuffer (std::move (b), sr, name);
    }

    juce::MemoryBlock saveOf (VibeForgeProcessor& p)
    {
        juce::MemoryBlock m;
        p.getStateInformation (m);
        return m;
    }

    std::unique_ptr<juce::XmlElement> xmlOf (const juce::MemoryBlock& state)
    {
        return juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
    }

    juce::MemoryBlock binaryOf (const juce::XmlElement& xml)
    {
        juce::MemoryBlock m;
        juce::AudioProcessor::copyXmlToBinary (xml, m);
        return m;
    }

    // What a saved state holds of the parts the message thread adopts.
    struct Saved
    {
        juce::String sample, presetName, laneSounds, morph;   // the last two as XML text ("" when the state has none)
        int seed = -1;
    };

    Saved savedParts (const juce::MemoryBlock& state)
    {
        Saved s;
        if (const auto xml = xmlOf (state))
        {
            if (const auto* smp = xml->getChildByName ("Sample"))
                s.sample = smp->getAllSubText().trim();
            if (const auto* extra = xml->getChildByName ("Extra"))
                s.presetName = extra->getStringAttribute ("presetName");
            if (const auto* seq = xml->getChildByName ("Sequencer"))
                s.seed = seq->getIntAttribute ("seed", -1);
            if (const auto* ls = xml->getChildByName ("LaneSounds"))
                s.laneSounds = ls->toString();
            if (const auto* mx = xml->getChildByName ("Morph"))
                s.morph = mx->toString();
        }
        return s;
    }

    // The message queue is a CFRunLoop source on macOS: run it a moment to deliver the queued work.
    void pump()
    {
        for (int i = 0; i < 10; ++i)
            CFRunLoopRunInMode (kCFRunLoopDefaultMode, 0.005, false);
    }

    // A host thread that restores a set and leaves; its message-thread work stays queued until the queue is pumped.
    struct HostRestore final : juce::Thread
    {
        HostRestore (VibeForgeProcessor& p, const juce::MemoryBlock& s) : juce::Thread ("host restore"), target (p), set (s) {}
        void run() override { target.setStateInformation (set.getData(), (int) set.getSize()); }
        VibeForgeProcessor& target;
        const juce::MemoryBlock& set;
    };

    bool restoreOn (bool hostThread, VibeForgeProcessor& p, const juce::MemoryBlock& set)
    {
        if (! hostThread)
        {
            p.setStateInformation (set.getData(), (int) set.getSize());
            return true;
        }
        HostRestore host (p, set);
        host.startThread();
        return host.waitForThreadToExit (20000);
    }

    // A set whose sample, preset name, sequencer, lane sounds and morph corners are its own (`amount` in 0..1 sets the
    // last two apart).
    juce::MemoryBlock makeSet (const juce::String& name, double hz, uint32_t seed, float amount)
    {
        auto p = std::make_unique<VibeForgeProcessor>();
        p->getSamples().adopt (tone (hz, 0.5, name + " sample"));
        p->currentPresetName = name;
        auto s = p->getSequencer();
        s.seed = seed;
        p->setSequencer (s);
        p->tickForTests();                               // the snapshots the save reads follow the members
        auto xml = xmlOf (saveOf (*p));

        vibe::LaneSounds sounds;
        sounds.lanes[1].own = true;
        sounds.lanes[1].name = name + " bass";
        sounds.lanes[1].level = amount;
        xml->addChildElement (vibe::toXml (sounds).release());

        // Default corners with corner 1's first float value at `amount` of its range.
        morph::Corners corners;
        corners.p.fill (Patch::defaults());
        auto morphXml = morph::toXml (corners);
        auto* corner = morphXml->getChildElement (1);
        for (int i = 0; i < corner->getNumAttributes(); ++i)
            if (const auto k = findParamIndex (corner->getAttributeName (i)); k >= 0 && paramTable()[(size_t) k].kind == Kind::Float)
            {
                const auto& spec = paramTable()[(size_t) k];
                corner->setAttribute (spec.id, (double) (spec.min + (spec.max - spec.min) * amount));
                break;
            }
        xml->addChildElement (morphXml.release());
        return binaryOf (*xml);
    }
}

class RestoreGapTests final : public juce::UnitTest
{
public:
    RestoreGapTests() : juce::UnitTest ("The newest restore wins; an unreadable sample is kept (FIX-05)", "RestoreGaps") {}

    void runTest() override
    {
        beginTest ("the sets: A and B differ in sample, preset name, sequencer, lane sounds and morph corners");
        const auto setA = makeSet ("set A", 110.0, 1111, 0.25f), setB = makeSet ("set B", 330.0, 2222, 0.75f);
        const auto a = savedParts (setA), b = savedParts (setB);
        expect (a.sample.isNotEmpty() && b.sample.isNotEmpty() && a.sample != b.sample);
        expectEquals (a.presetName, juce::String ("set A"));
        expectEquals (b.presetName, juce::String ("set B"));
        expectEquals (a.seed, 1111);
        expectEquals (b.seed, 2222);
        expect (a.laneSounds.isNotEmpty() && b.laneSounds.isNotEmpty() && a.laneSounds != b.laneSounds);
        expect (a.morph.isNotEmpty() && b.morph.isNotEmpty() && a.morph != b.morph);
        {
            // Each set reopens as it was saved (the parts round-trip, so a later save can be compared with the set).
            auto p = std::make_unique<VibeForgeProcessor>();
            p->setStateInformation (setB.getData(), (int) setB.getSize());
            const auto again = savedParts (saveOf (*p));
            expect (again.laneSounds == b.laneSounds && again.morph == b.morph, "set B round-trips its lane sounds and corners");
        }

        newestRestoreWins (setA, setB, b);
        unreadableSampleKept();
    }

private:
    void newestRestoreWins (const juce::MemoryBlock& setA, const juce::MemoryBlock& setB, const Saved& b)
    {
        beginTest ("A then B, whichever thread each restore came from: B's sample, preset name, sequencer, lane sounds and corners win");
        struct Order { const char* name; bool aOnHost, bOnHost; };
        const Order orders[] = {
            { "A on a host thread (still queued), then B on the message thread", true, false },
            { "A on the message thread, then B on a host thread", false, true },
            { "A and B on a host thread, both queued", true, true },
            { "A and B on the message thread", false, false },
        };
        for (const auto& o : orders)
        {
            const juce::String n (o.name);
            auto p = std::make_unique<VibeForgeProcessor>();
            p->getSamples().adopt (tone (220.0, 0.5, "previous"));
            expect (restoreOn (o.aOnHost, *p, setA), n);
            expect (restoreOn (o.bOnHost, *p, setB), n);

            const auto atOnce = savedParts (saveOf (*p));       // on the message thread, before its queued work lands
            expect (atOnce.sample == b.sample, n + ": saved at once, B's sample");
            expectEquals (atOnce.presetName, b.presetName, n + ": saved at once, B's preset name");
            expectEquals (atOnce.seed, b.seed, n + ": saved at once, B's sequencer");
            expect (atOnce.laneSounds == b.laneSounds, n + ": saved at once, B's lane sounds");
            expect (atOnce.morph == b.morph, n + ": saved at once, B's morph corners");

            pump();                                              // the queued work lands
            p->tickForTests();                                   // the snapshots follow the members again
            const auto sample = p->getSample();
            expect (sample != nullptr && sample->name == "set B sample", n + ": then B's sample is current");
            expectEquals (p->currentPresetName, juce::String ("set B"), n + ": B's preset name is current");
            expectEquals ((int) p->getSequencer().seed, b.seed, n + ": B's sequencer is current");
            expectEquals (p->getLaneSounds().lanes[1].name, juce::String ("set B bass"), n + ": B's lane sounds are current");

            const auto later = savedParts (saveOf (*p));
            expect (later.sample == b.sample, n + ": a later save holds B's sample");
            expectEquals (later.presetName, b.presetName, n + ": and B's preset name");
            expectEquals (later.seed, b.seed, n + ": and B's sequencer");
            expect (later.laneSounds == b.laneSounds, n + ": and B's lane sounds");
            expect (later.morph == b.morph, n + ": and B's morph corners");

            // Every queued job has landed and been counted off: edits made now reach the save again.
            p->currentPresetName = "edited";
            auto seq = p->getSequencer();
            seq.seed = 3333;
            p->setSequencer (seq);
            p->tickForTests();
            const auto edited = savedParts (saveOf (*p));
            expectEquals (edited.presetName, juce::String ("edited"), n + ": an edit after the restore is saved");
            expectEquals (edited.seed, 3333, n + ": a sequencer edit after the restore is saved");
        }
    }

    void unreadableSampleKept()
    {
        beginTest ("a set whose sample can't be read (FLAC unreadable, file missing) saves its <Sample> back as it came");
        juce::MemoryBlock withSample;
        {
            auto p = std::make_unique<VibeForgeProcessor>();
            p->getSamples().adopt (tone (110.0, 0.5, "my bass"));
            withSample = saveOf (*p);
        }
        const juce::String missing ("/Volumes/No Such Drive/Samples/my bass.wav");
        expect (! juce::File (missing).exists());

        // The same set with its sample made unreadable three ways.
        auto unreadable = [&] (const juce::String& text)
        {
            auto xml = xmlOf (withSample);
            auto* smp = xml->getChildByName ("Sample");
            smp->setAttribute ("file", missing);
            smp->deleteAllTextElements();
            if (text.isNotEmpty())
                smp->addTextElement (text);
            return binaryOf (*xml);
        };
        const juce::String notFlac = juce::MemoryBlock ("this is not a FLAC stream at all, just bytes", 44).toBase64Encoding();
        struct Case { const char* name; juce::MemoryBlock set; };
        const Case cases[] = {
            { "base64 that is not FLAC", unreadable (notFlac) },
            { "text that is not base64", unreadable ("%%% not base64 %%%") },
            { "no embedded data, only the missing file", unreadable ({}) },
        };

        for (const auto& c : cases)
            for (const bool onHost : { true, false })
            {
                const auto n = juce::String (c.name) + (onHost ? " (host thread)" : " (message thread)");
                const auto set = xmlOf (c.set);
                const auto* original = set->getChildByName ("Sample");
                auto sameAsSet = [&] (const juce::MemoryBlock& state, const juce::String& when)
                {
                    const auto xml = xmlOf (state);
                    const auto* smp = xml != nullptr ? xml->getChildByName ("Sample") : nullptr;
                    expect (smp != nullptr && smp->isEquivalentTo (original, false), n + ": " + when + ", the <Sample> as it came");
                    if (smp != nullptr)
                    {
                        expectEquals (smp->getStringAttribute ("file"), missing, n + ": " + when + ", its file path");
                        expectEquals (smp->getAllSubText().trim(), original->getAllSubText().trim(), n + ": " + when + ", its data");
                        expectEquals (smp->getStringAttribute ("name"), juce::String ("my bass"), n + ": " + when + ", its name");
                    }
                };

                auto p = std::make_unique<VibeForgeProcessor>();
                p->getSamples().adopt (tone (220.0, 0.5, "previous"));
                expect (restoreOn (onHost, *p, c.set), n);
                sameAsSet (saveOf (*p), "saved at once");
                pump();
                p->tickForTests();
                expect (p->getSample() == nullptr, n + ": nothing plays (no wrong sample)");
                sameAsSet (saveOf (*p), "saved after the message thread caught up");
                juce::MemoryBlock again = saveOf (*p);
                p->setStateInformation (again.getData(), (int) again.getSize());
                pump();
                sameAsSet (saveOf (*p), "saved, reopened and saved again");
            }

        beginTest ("the kept <Sample> gives way to a sample loaded later, and never comes back");
        {
            auto p = std::make_unique<VibeForgeProcessor>();
            const auto set = cases[0].set;
            p->setStateInformation (set.getData(), (int) set.getSize());
            p->getSamples().adopt (tone (330.0, 0.5, "my lead"));
            const auto xml = xmlOf (saveOf (*p));
            const auto* smp = xml->getChildByName ("Sample");
            expect (smp != nullptr && smp->getStringAttribute ("name") == "my lead", "the newly loaded sample is saved");
            p->getSamples().clear();
            expect (xmlOf (saveOf (*p))->getChildByName ("Sample") == nullptr, "cleared after that: no sample saved");
        }
        {
            auto p = std::make_unique<VibeForgeProcessor>();
            const auto set = cases[0].set;
            p->setStateInformation (set.getData(), (int) set.getSize());
            p->getSamples().clear();
            expect (xmlOf (saveOf (*p))->getChildByName ("Sample") == nullptr, "cleared by the user: no sample saved");
        }
        {
            // A sample loaded while a host-thread restore's work is still queued: the restore lands after it and wins (as
            // FIX-03), so the set's unreadable <Sample> is still the one saved.
            auto p = std::make_unique<VibeForgeProcessor>();
            expect (restoreOn (true, *p, cases[0].set));
            p->getSamples().adopt (tone (330.0, 0.5, "my lead"));
            pump();
            p->tickForTests();
            expect (p->getSample() == nullptr, "loaded while the restore was queued: the restore wins");
            const auto xml = xmlOf (saveOf (*p));
            const auto* smp = xml->getChildByName ("Sample");
            expect (smp != nullptr && smp->isEquivalentTo (xmlOf (cases[0].set)->getChildByName ("Sample"), false),
                    "and the set's unreadable <Sample> is saved");
        }
        {
            juce::MemoryBlock withoutSample;
            {
                auto q = std::make_unique<VibeForgeProcessor>();
                withoutSample = saveOf (*q);
            }
            for (const bool onHost : { true, false })
            {
                auto p = std::make_unique<VibeForgeProcessor>();
                expect (restoreOn (onHost, *p, cases[0].set));
                expect (restoreOn (onHost, *p, withoutSample));
                expect (xmlOf (saveOf (*p))->getChildByName ("Sample") == nullptr, "a set without a sample restored next: none saved, at once");
                pump();
                p->tickForTests();
                expect (xmlOf (saveOf (*p))->getChildByName ("Sample") == nullptr, "and after the message thread caught up");
            }
        }
    }
};

static RestoreGapTests restoreGapTests;
