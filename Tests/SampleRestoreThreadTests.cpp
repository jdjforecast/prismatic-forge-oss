#include <juce_audio_processors/juce_audio_processors.h>
#include "TestHelpers.h"
#include "PluginProcessor.h"
#include "analysis/SampleIO.h"
#include "analysis/SampleService.h"
#include <CoreFoundation/CoreFoundation.h>
#include <cmath>
#include <vector>

using namespace vf;

namespace
{
    // A stereo tone with samples above 0.5 (where re-encoding used to move them, FIX-01).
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

    // The embedded FLAC as the state holds it (base64), or an empty string when the state has no sample.
    juce::String embeddedSample (const juce::MemoryBlock& state)
    {
        const auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
        const auto* smp = xml != nullptr ? xml->getChildByName ("Sample") : nullptr;
        return smp != nullptr ? smp->getAllSubText().trim() : juce::String();
    }

    juce::MemoryBlock saveOf (VibeForgeProcessor& p)
    {
        juce::MemoryBlock m;
        p.getStateInformation (m);
        return m;
    }

    // The message queue is a CFRunLoop source on macOS: run it a moment to deliver the queued work.
    void pump()
    {
        for (int i = 0; i < 10; ++i)
            CFRunLoopRunInMode (kCFRunLoopDefaultMode, 0.005, false);
    }

    // A host thread that restores one or more sets and saves straight away, before the message thread catches up.
    struct HostThread final : juce::Thread
    {
        HostThread (VibeForgeProcessor& p, std::vector<const juce::MemoryBlock*> s) : juce::Thread ("host restore"), target (p), sets (std::move (s)) {}
        void run() override
        {
            for (auto* s : sets)
                target.setStateInformation (s->getData(), (int) s->getSize());
            target.getStateInformation (saved);
        }
        VibeForgeProcessor& target;
        std::vector<const juce::MemoryBlock*> sets;
        juce::MemoryBlock saved;
    };

    // Two restores on a host thread with a save queued between them: the save runs on the message thread after the first
    // restore's work and before the second's.
    struct HostThreadSaveBetween final : juce::Thread
    {
        HostThreadSaveBetween (VibeForgeProcessor& p, const juce::MemoryBlock& a, const juce::MemoryBlock& b)
            : juce::Thread ("host restore"), target (p), first (a), second (b) {}
        void run() override
        {
            target.setStateInformation (first.getData(), (int) first.getSize());
            juce::MessageManager::callAsync ([this] { target.getStateInformation (between); });
            target.setStateInformation (second.getData(), (int) second.getSize());
        }
        VibeForgeProcessor& target;
        const juce::MemoryBlock& first;
        const juce::MemoryBlock& second;
        juce::MemoryBlock between;
    };
}

class SampleRestoreThreadTests final : public juce::UnitTest
{
public:
    SampleRestoreThreadTests() : juce::UnitTest ("A restored sample saves at once from any thread (FIX-03)", "SampleRestore") {}

    void runTest() override
    {
        beginTest ("the sets: one with a sample, one with another, one without");
        juce::MemoryBlock withSample, withoutSample, otherSample;
        {
            auto a = std::make_unique<VibeForgeProcessor>();
            withoutSample = saveOf (*a);
            a->getSamples().adopt (tone (110.0, 1.0, "my bass"));
            withSample = saveOf (*a);
            a->getSamples().adopt (tone (330.0, 0.5, "my lead"));
            otherSample = saveOf (*a);
        }
        const auto held = embeddedSample (withSample), other = embeddedSample (otherSample);
        expect (held.isNotEmpty() && other.isNotEmpty() && held != other && embeddedSample (withoutSample).isEmpty());

        struct Case { const char* name; std::vector<const juce::MemoryBlock*> sets; juce::String expected; const char* sampleName; };
        const Case cases[] = {
            { "a set with a sample over a loaded one", { &withSample }, held, "my bass" },
            { "a set without a sample over a loaded one", { &withoutSample }, {}, nullptr },
            { "two sets restored back to back, the last one wins", { &otherSample, &withSample }, held, "my bass" },
            { "a set with a sample, then one without", { &withSample, &withoutSample }, {}, nullptr },
        };

        beginTest ("restored on a host thread and saved at once: the state holds the restored sample's FLAC as the set did");
        for (const auto& c : cases)
        {
            auto p = std::make_unique<VibeForgeProcessor>();
            p->getSamples().adopt (tone (220.0, 0.5, "previous"));
            HostThread host (*p, c.sets);
            host.startThread();
            expect (host.waitForThreadToExit (20000), c.name);
            expect (p->getSample() != nullptr && p->getSample()->name == "previous",
                    juce::String (c.name) + ": the message thread has not adopted the restored sample yet");

            expect (embeddedSample (host.saved) == c.expected, juce::String (c.name) + ": saved on the restoring thread");
            p->tickForTests();                               // the timer runs before the queued work
            expect (embeddedSample (saveOf (*p)) == c.expected, juce::String (c.name) + ": saved on the message thread before it catches up");

            pump();
            const auto now = p->getSample();
            expect (c.sampleName == nullptr ? now == nullptr : (now != nullptr && now->name == c.sampleName),
                    juce::String (c.name) + ": then the message thread holds the restored sample");
            p->tickForTests();
            expect (embeddedSample (saveOf (*p)) == c.expected, juce::String (c.name) + ": and later saves keep it");
        }

        beginTest ("restored on the message thread and saved at once: the same (nothing regresses)");
        for (const auto& c : cases)
        {
            auto p = std::make_unique<VibeForgeProcessor>();
            p->getSamples().adopt (tone (220.0, 0.5, "previous"));
            for (auto* s : c.sets)
                p->setStateInformation (s->getData(), (int) s->getSize());
            expect (embeddedSample (saveOf (*p)) == c.expected, juce::String (c.name) + ": saved at once");
            const auto now = p->getSample();
            expect (c.sampleName == nullptr ? now == nullptr : (now != nullptr && now->name == c.sampleName),
                    juce::String (c.name) + ": the restored sample is current");
            pump();
            p->tickForTests();
            expect (embeddedSample (saveOf (*p)) == c.expected, juce::String (c.name) + ": and later saves keep it");
        }

        beginTest ("the first of two queued host-thread restores, once adopted, does not let go of the second's sample");
        for (const auto& [second, expected] : { std::make_pair (&withSample, held), std::make_pair (&withoutSample, juce::String()) })
        {
            auto p = std::make_unique<VibeForgeProcessor>();
            p->getSamples().adopt (tone (220.0, 0.5, "previous"));
            HostThreadSaveBetween host (*p, otherSample, *second);
            host.startThread();
            expect (host.waitForThreadToExit (20000));
            pump();
            expect (host.between.getSize() > 0, "the queued save ran");
            expect (embeddedSample (host.between) == expected, "saved between the two restores' work: the second set's sample");
            expect (embeddedSample (saveOf (*p)) == expected, "and after both");
        }

        beginTest ("a sample loaded after a host-thread restore has landed is the one saved");
        {
            auto p = std::make_unique<VibeForgeProcessor>();
            HostThread host (*p, { &withSample });
            host.startThread();
            expect (host.waitForThreadToExit (20000));
            pump();
            p->getSamples().adopt (tone (330.0, 0.5, "my lead"));
            expect (embeddedSample (saveOf (*p)) == other, "the newly loaded sample, not the restored one");
        }
    }
};

static SampleRestoreThreadTests sampleRestoreThreadTests;
