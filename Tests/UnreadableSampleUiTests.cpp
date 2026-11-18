#include <juce_audio_processors/juce_audio_processors.h>
#include "TestHelpers.h"
#include "PluginProcessor.h"
#include "analysis/SampleIO.h"
#include "analysis/SampleService.h"
#include "ui/Help.h"
#include "ui/SamplePage.h"
#include <CoreFoundation/CoreFoundation.h>
#include <cmath>

using namespace vf;

// FIX-06: a set's sample that couldn't be read (FIX-05 keeps it and saves it back) shows in the sample panel - its name, its
// file path and that it couldn't be read - and Clear drops it, so the next save has no <Sample>.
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

    bool savesSample (VibeForgeProcessor& p)
    {
        const auto xml = xmlOf (saveOf (p));
        return xml != nullptr && xml->getChildByName ("Sample") != nullptr;
    }

    // The message queue is a CFRunLoop source on macOS: run it for `ms` to deliver queued work and timer callbacks.
    void pump (int ms = 50)
    {
        for (int i = 0; i < ms / 5; ++i)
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

    template <typename T>
    T* find (juce::Component& c)
    {
        for (auto* child : c.getChildren())
        {
            if (auto* t = dynamic_cast<T*> (child)) return t;
            if (auto* found = find<T> (*child)) return found;
        }
        return nullptr;
    }

    juce::TextButton* clearButton (juce::Component& info)
    {
        for (auto* child : info.getChildren())
            if (auto* b = dynamic_cast<juce::TextButton*> (child); b != nullptr && b->getButtonText() == "Clear")
                return b;
        return nullptr;
    }
}

class UnreadableSampleUiTests final : public juce::UnitTest
{
public:
    UnreadableSampleUiTests() : juce::UnitTest ("The sample panel shows a set's sample that couldn't be read; Clear drops it (FIX-06)", "SampleUi") {}

    void runTest() override
    {
        const juce::String name ("my bass"), missing ("/Volumes/No Such Drive/Samples/my bass.wav");
        juce::MemoryBlock unreadableSet, setWithoutSample;
        {
            auto p = std::make_unique<VibeForgeProcessor>();
            setWithoutSample = saveOf (*p);
            p->getSamples().adopt (tone (110.0, 0.5, name));
            auto xml = xmlOf (saveOf (*p));
            auto* smp = xml->getChildByName ("Sample");
            smp->setAttribute ("file", missing);
            smp->deleteAllTextElements();
            smp->addTextElement (juce::MemoryBlock ("not a FLAC stream, just bytes", 29).toBase64Encoding());
            unreadableSet = binaryOf (*xml);
        }
        const auto words = help::forTopic ("sample_unreadable");

        beginTest ("the words come from the help table (one place for I18N-01) and say it couldn't be read");
        expect (! juce::File (missing).exists());
        expect (words.has_value());
        if (! words.has_value())
            return;
        expect (words->title.containsIgnoreCase ("couldn't be read"), words->title);
        expect (words->what.isNotEmpty() && words->how.isNotEmpty());

        beginTest ("the processor reports the kept sample's name and path, and nothing without one");
        {
            auto p = std::make_unique<VibeForgeProcessor>();
            expect (! p->getUnreadableSample().has_value(), "a new instance has none");
            const auto before = p->unreadableSampleChanges();
            p->setStateInformation (unreadableSet.getData(), (int) unreadableSet.getSize());
            const auto kept = p->getUnreadableSample();
            expect (kept.has_value());
            if (kept.has_value())
            {
                expectEquals (kept->name, name);
                expectEquals (kept->file, missing);
            }
            expect (p->unreadableSampleChanges() != before, "the change count moves, so the panel notices");
            p->getSamples().adopt (tone (220.0, 0.5, "loaded"));
            expect (! p->getUnreadableSample().has_value(), "a loaded sample replaces it");
        }

        enum class Order { restoreThenOpen, openThenRestore, openThenHostRestore };
        for (const auto order : { Order::restoreThenOpen, Order::openThenRestore, Order::openThenHostRestore })
        {
            const bool editorFirst = order != Order::restoreThenOpen;
            const juce::String when (order == Order::restoreThenOpen   ? "set restored, then the panel opened"
                                     : order == Order::openThenRestore ? "panel open, then the set restored"
                                                                       : "panel open, then the set restored on a host thread");
            beginTest ("with an unreadable sample kept, the panel names it, its path and that it couldn't be read (" + when + ")");
            auto p = std::make_unique<VibeForgeProcessor>();
            std::unique_ptr<juce::AudioProcessorEditor> editor;
            auto restore = [&]
            {
                if (order == Order::openThenHostRestore)
                {
                    // The panel shows the kept sample only once the restore's message-thread work has run, so Clear can
                    // drop it (before that, FIX-05 keeps the newest restore's sample whatever the user does).
                    const auto before = p->unreadableSampleChanges();
                    HostRestore host (*p, unreadableSet);
                    host.startThread();
                    expect (host.waitForThreadToExit (20000), when);
                    expect (p->getUnreadableSample().has_value(), when + ": kept at once (a save now writes it back)");
                    expect (p->unreadableSampleChanges() == before, when + ": the panel isn't told before the restore lands");
                }
                else
                    p->setStateInformation (unreadableSet.getData(), (int) unreadableSet.getSize());
                pump();
            };
            if (! editorFirst) restore();
            editor.reset (p->createEditor());
            editor->setSize (1180, 802);
            if (editorFirst) restore();
            pump (200);                                  // the drop area re-reads it on its 20 Hz timer

            auto* info = find<ui::SampleInfo> (*editor);
            auto* view = find<ui::SampleView> (*editor);
            expect (info != nullptr && view != nullptr);
            if (info == nullptr || view == nullptr)
                continue;
            auto* clear = clearButton (*info);
            expect (clear != nullptr);
            if (clear == nullptr)
                continue;

            for (const auto& shown : { info->shownMissing(), view->shownMissing() })
            {
                expect (shown.has_value(), when + ": the missing sample is shown");
                if (! shown.has_value())
                    continue;
                expectEquals (shown->name, name, when + ": its name");
                expectEquals (shown->file, missing, when + ": its file path");
                expectEquals (shown->headline, words->title, when + ": the help table's words");
                expect (shown->headline.containsIgnoreCase ("couldn't be read"), when + ": says it couldn't be read");
            }
            expect (info->shownMissing().has_value() && info->shownMissing()->detail == words->what, when + ": the explanation");
            expect (clear->isEnabled(), when + ": Clear can drop it");
            expectEquals (clear->getTooltip(), words->how, when + ": Clear says what it does");
            expect (savesSample (*p), when + ": still saved back before Clear (FIX-05)");

            beginTest ("Clear drops it: the next save has no <Sample> and the panel is empty again (" + when + ")");
            clear->triggerClick();
            pump (200);
            expect (! savesSample (*p), when + ": no <Sample> after Clear");
            expect (! p->getUnreadableSample().has_value(), when + ": the processor let go of it");
            expect (! info->shownMissing().has_value() && ! view->shownMissing().has_value(), when + ": the panel no longer shows it");
            expect (! clear->isEnabled(), when + ": Clear greyed out again (nothing to clear)");
            expect (clear->getTooltip() != words->how, when + ": Clear's tooltip back to normal");
            juce::MemoryBlock again = saveOf (*p);
            p->setStateInformation (again.getData(), (int) again.getSize());
            pump();
            expect (! savesSample (*p) && ! info->shownMissing().has_value(), when + ": and it doesn't come back on reopen");
        }

        beginTest ("a set without a sample restored next empties the panel (no change message: the panel's poll finds it)");
        {
            auto p = std::make_unique<VibeForgeProcessor>();
            std::unique_ptr<juce::AudioProcessorEditor> editor (p->createEditor());
            editor->setSize (1180, 802);
            p->setStateInformation (unreadableSet.getData(), (int) unreadableSet.getSize());
            pump();
            auto* info = find<ui::SampleInfo> (*editor);
            auto* view = find<ui::SampleView> (*editor);
            expect (info != nullptr && view != nullptr);
            if (info == nullptr || view == nullptr)
                return;
            expect (info->shownMissing().has_value() && view->shownMissing().has_value());
            p->setStateInformation (setWithoutSample.getData(), (int) setWithoutSample.getSize());
            pump (1000);                                 // the panels poll a few times a second
            expect (! p->getUnreadableSample().has_value());
            expect (! info->shownMissing().has_value(), "the info panel is empty");
            expect (! view->shownMissing().has_value(), "the drop area is empty");
            auto* clear = clearButton (*info);
            expect (clear != nullptr && ! clear->isEnabled(), "Clear greyed out");
            expect (! savesSample (*p));
        }

        beginTest ("loading a readable sample replaces the missing one in the panel");
        {
            auto p = std::make_unique<VibeForgeProcessor>();
            std::unique_ptr<juce::AudioProcessorEditor> editor (p->createEditor());
            editor->setSize (1180, 802);
            p->setStateInformation (unreadableSet.getData(), (int) unreadableSet.getSize());
            pump (200);
            auto* info = find<ui::SampleInfo> (*editor);
            auto* view = find<ui::SampleView> (*editor);
            expect (info != nullptr && view != nullptr);
            if (info == nullptr || view == nullptr)
                return;
            expect (info->shownMissing().has_value() && view->shownMissing().has_value());
            p->getSamples().adopt (tone (220.0, 0.5, "loaded"));
            pump (200);
            expect (! info->shownMissing().has_value() && ! view->shownMissing().has_value(), "the panel shows the loaded sample");
            auto* clear = clearButton (*info);
            expect (clear != nullptr && clear->isEnabled() && clear->getTooltip() != words->how, "Clear is the normal Clear");
            const auto xml = xmlOf (saveOf (*p));
            const auto* smp = xml != nullptr ? xml->getChildByName ("Sample") : nullptr;
            expect (smp != nullptr && smp->getStringAttribute ("name") == "loaded", "the loaded sample is saved");
        }

        beginTest ("a readable sample shows as before: no missing-sample text, Clear enabled");
        {
            auto p = std::make_unique<VibeForgeProcessor>();
            p->getSamples().adopt (tone (220.0, 0.5, "loaded"));
            std::unique_ptr<juce::AudioProcessorEditor> editor (p->createEditor());
            editor->setSize (1180, 802);
            pump();
            auto* info = find<ui::SampleInfo> (*editor);
            expect (info != nullptr);
            if (info == nullptr)
                return;
            expect (! info->shownMissing().has_value());
            auto* clear = clearButton (*info);
            expect (clear != nullptr && clear->isEnabled());
            expect (clear != nullptr && clear->getTooltip() != words->how);
        }
    }
};

static UnreadableSampleUiTests unreadableSampleUiTests;
