// PF-044: the keyboard profile (SPEC 13.1). Names, the played span and the Settings override pick a size; the size sets
// where one-finger chords and the chord track sit.
#include "TestHelpers.h"
#include "midi/ControllerProfile.h"
#include "midi/HardwareDetector.h"
#include "theory/VibeEngine.h"
#include "PluginProcessor.h"
#include <set>

using namespace vf;
using controller::Profile;

namespace
{
    std::vector<int> oneFingerChord (int note, theory::SplitRange range, theory::Voicing voicing)
    {
        VibeEngine e;
        e.prepare (48000.0);
        VibeEngine::Settings s;
        s.on = true; s.key = 0; s.scale = theory::Scale::Major; s.chordMode = 1; s.voicing = voicing; s.voiceLead = false;
        s.voiceRange = range;
        Transport t;
        t.sampleRate = 48000.0;
        EventList in, out, mo;
        in.add (MidiEvent::noteOn (0, note, 100));
        e.process (in, out, mo, s, t, 512, nullptr);
        std::vector<int> notes;
        for (int i = 0; i < out.size(); ++i)
            if (out[i].isNoteOn()) notes.push_back (out[i].note());
        std::sort (notes.begin(), notes.end());
        return notes;
    }
}

class ControllerTests final : public juce::UnitTest
{
public:
    ControllerTests() : juce::UnitTest ("Keyboard profile (PF-044)", "Prismatic") {}

    void runTest() override
    {
        beginTest ("device names: a key count in the name wins, then the family (compact 25, larger 49); other names unknown");
        {
            expect (controller::fromDeviceName ("MPK mini 3") == Profile::Keys25);
            expect (controller::fromDeviceName ("Launchkey Mini MK3 MIDI Port") == Profile::Keys25);
            expect (controller::fromDeviceName ("microKEY-25") == Profile::Keys25);
            expect (controller::fromDeviceName ("Arturia KeyStep 37") == Profile::Keys37);
            expect (controller::fromDeviceName ("Launchkey 25 MK3") == Profile::Keys25, "a key count in the name wins");
            expect (controller::fromDeviceName ("KOMPLETE KONTROL A25") == Profile::Keys25);
            expect (controller::fromDeviceName ("Komplete Kontrol M32") == Profile::Keys37);
            expect (controller::fromDeviceName ("MPK mini Plus") == Profile::Keys37);
            expect (controller::fromDeviceName ("MPK261") == Profile::Keys61);
            expect (controller::fromDeviceName ("Yamaha P-125 88") == Profile::Unknown, "only known families");
            expect (controller::fromDeviceName ("Arturia MiniLab 3") == Profile::Keys25);
            expect (controller::fromDeviceName ("Launchkey 49 MK3 MIDI") == Profile::Keys49);
            expect (controller::fromDeviceName ("KOMPLETE KONTROL S61") == Profile::Keys61);
            expect (controller::fromDeviceName ("Komplete Kontrol") == Profile::Keys49, "a larger line with no count");
            expect (controller::fromDeviceName ("IAC Driver Bus 1") == Profile::Unknown);
            const auto [p, name] = HardwareDetector::classify ({ "IAC Driver Bus 1", "MPK mini 3", "Launchkey 49 MK3 MIDI" });
            expect (p == Profile::Keys49 && name == "Launchkey 49 MK3 MIDI", "the largest keyboard recognised wins");
            expect (HardwareDetector::classify ({}).first == Profile::Unknown);
        }

        beginTest ("the played span: the smallest keyboard that covers it");
        {
            expect (controller::fromSpan (-1, -1) == Profile::Unknown);
            expect (controller::fromSpan (60, 60) == Profile::Keys25, "one note: the smallest keyboard");
            expect (controller::fromSpan (48, 72) == Profile::Keys25);
            expect (controller::fromSpan (48, 73) == Profile::Keys37);
            expect (controller::fromSpan (36, 84) == Profile::Keys49);
            expect (controller::fromSpan (36, 96) == Profile::Keys61);
            expect (controller::fromSpan (21, 108) == Profile::Keys88);
        }

        beginTest ("the override always wins; Auto widens a detected keyboard by the span played");
        {
            for (int choice = 1; choice <= 5; ++choice)
                for (auto detected : { Profile::Unknown, Profile::Keys25, Profile::Keys49 })
                    for (auto played : { Profile::Unknown, Profile::Keys25, Profile::Keys88 })
                        expectEquals (controller::keysOf (controller::effective (choice, detected, played)),
                                      std::array<int, 6> { 0, 25, 37, 49, 61, 88 }[(size_t) choice]);
            expect (controller::effective (0, Profile::Keys25, Profile::Unknown) == Profile::Keys25);
            expect (controller::effective (0, Profile::Keys25, Profile::Keys37) == Profile::Keys37, "playing wider widens it");
            expect (controller::effective (0, Profile::Keys49, Profile::Keys25) == Profile::Keys49, "never narrows");
            expect (controller::effective (0, Profile::Unknown, Profile::Keys25) == Profile::Unknown, "a few octaves played say nothing");
            expect (controller::effective (0, Profile::Unknown, Profile::Keys61) == Profile::Keys61);
        }

        beginTest ("clamp ranges: 25 keys C3-C5, 37 keys C3-E5, 49 and more C1-C6, unknown none");
        {
            auto eq = [this] (theory::SplitRange r, int lo, int hi) { expect (r.lo == lo && r.hi == hi, juce::String (r.lo) + "-" + juce::String (r.hi)); };
            eq (controller::voicingRange (Profile::Keys25), 48, 72);
            eq (controller::voicingRange (Profile::Keys37), 48, 76);
            eq (controller::voicingRange (Profile::Keys49), 24, 84);
            eq (controller::voicingRange (Profile::Keys88), 24, 84);
            eq (controller::voicingRange (Profile::Unknown), 0, 127);
        }

        beginTest ("fold: every note lands in the range with its pitch class; duplicates go");
        {
            int notes[] { 36, 40, 43, 79, 84, 60 };
            const int n = controller::foldInto (notes, 6, { 48, 72 });
            std::set<int> pcs;
            for (int i = 0; i < n; ++i)
            {
                expect (notes[i] >= 48 && notes[i] <= 72, juce::String (notes[i]));
                pcs.insert (notes[i] % 12);
                if (i > 0) expect (notes[i] > notes[i - 1], "sorted, no duplicates");
            }
            expect (pcs == std::set<int> { 0, 4, 7 });
            int narrow[] { 61, 50 };
            const int m = controller::foldInto (narrow, 2, { 60, 64 });
            expect (m == 2 && narrow[0] >= 60 && narrow[0] <= 64 && narrow[1] >= 60, "a range under an octave keeps notes just above its bottom");
        }

        beginTest ("in the engine: one-finger chords sit inside the keyboard's zone, the same chord");
        {
            for (int key : { 36, 48, 59, 71, 84 })
                for (auto voicing : { theory::Voicing::Triad, theory::Voicing::Seventh, theory::Voicing::Spread })
                {
                    const auto free = oneFingerChord (key, { 0, 127 }, voicing);
                    const auto zoned = oneFingerChord (key, { 48, 72 }, voicing);
                    std::set<int> pcFree, pcZoned;
                    for (int n : free) pcFree.insert (n % 12);
                    for (int n : zoned)
                    {
                        pcZoned.insert (n % 12);
                        expect (n >= 48 && n <= 72, "key " + juce::String (key) + ": note " + juce::String (n));
                    }
                    expect (! zoned.empty() && pcFree == pcZoned, "key " + juce::String (key) + ": the same chord");
                }
            expect (oneFingerChord (60, { 0, 127 }, theory::Voicing::Triad) == std::vector<int> { 60, 64, 67 }, "no profile: unchanged");
        }

        beginTest ("the processor: the override sets the range; notes played widen Auto; unknown leaves chords alone");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.prepareToPlay (48000.0, 512);
            proc.setEditorOpen (true);                       // notes count while the editor is open
            proc.updateControllerProfile();
            expect (proc.controllerProfile() == Profile::Unknown && proc.controllerRange().lo == 0 && proc.controllerRange().hi == 127,
                    "nothing known (the detector starts with the editor)");
            auto* keys = proc.getApvts().getParameter (spec (P::ControllerKeys).id);
            keys->setValueNotifyingHost (keys->convertTo0to1 (1.0f));              // 25 keys
            proc.updateControllerProfile();
            expect (proc.controllerProfile() == Profile::Keys25 && proc.controllerRange().lo == 48 && proc.controllerRange().hi == 72);

            keys->setValueNotifyingHost (keys->convertTo0to1 (0.0f));              // Auto
            juce::AudioBuffer<float> buffer (2, 512);
            juce::MidiBuffer midi;
            midi.addEvent (juce::MidiMessage::noteOn (1, 24, (juce::uint8) 100), 0);
            midi.addEvent (juce::MidiMessage::noteOn (1, 96, (juce::uint8) 100), 10);
            midi.addEvent (juce::MidiMessage::noteOff (1, 24), 100);
            midi.addEvent (juce::MidiMessage::noteOff (1, 96), 110);
            buffer.clear();
            proc.processBlock (buffer, midi);
            expect (proc.playedSpan() == std::pair<int, int> { 24, 96 });
            proc.updateControllerProfile();
            expect (proc.controllerProfile() == Profile::Keys88, "six octaves played: the wide range");
            expect (proc.controllerRange().lo == 24 && proc.controllerRange().hi == 84);

            // Fit chords off: chords sit where the style puts them, whatever the keyboard.
            auto* fit = proc.getApvts().getParameter (spec (P::ControllerZone).id);
            fit->setValueNotifyingHost (0.0f);
            proc.updateControllerProfile();
            expect (proc.controllerProfile() == Profile::Unknown && proc.controllerRange().hi == 127);
            fit->setValueNotifyingHost (1.0f);
            proc.updateControllerProfile();
            expect (proc.controllerProfile() == Profile::Keys88);

            // An offline render keeps the profile it started with.
            keys->setValueNotifyingHost (keys->convertTo0to1 (1.0f));
            proc.setNonRealtime (true);
            proc.updateControllerProfile();
            expect (proc.controllerProfile() == Profile::Keys88, "unchanged while rendering offline");
            proc.setNonRealtime (false);
            proc.updateControllerProfile();
            expect (proc.controllerProfile() == Profile::Keys25);

            // What Auto found is saved with the set: a new instance restoring it starts there, keyboard or not.
            keys->setValueNotifyingHost (keys->convertTo0to1 (0.0f));
            proc.updateControllerProfile();
            juce::MemoryBlock state;
            proc.getStateInformation (state);
            auto reopenedOwner = std::make_unique<VibeForgeProcessor>(); auto& reopened = *reopenedOwner;
            reopened.setStateInformation (state.getData(), (int) state.getSize());
            expect (reopened.controllerProfile() == Profile::Keys88, "the set keeps the 88-key range it found");
            proc.releaseResources();
        }

        beginTest ("sets saved before Fit chords existed load with it off: their chords play as they were made (review C1)");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            juce::MemoryBlock state;
            proc.getStateInformation (state);
            auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
            expect (xml != nullptr);
            for (auto* e : xml->getChildWithTagNameIterator ("PARAM"))
                if (e->getStringAttribute ("id") == "controller_zone" || e->getStringAttribute ("id") == "controller_keys")
                    e->setAttribute ("id", "removed_for_test");                       // an older set
            juce::MemoryBlock older;
            juce::AudioProcessor::copyXmlToBinary (*xml, older);
            auto loadedOwner = std::make_unique<VibeForgeProcessor>(); auto& loaded = *loadedOwner;
            auto* keys = loaded.getApvts().getParameter (spec (P::ControllerKeys).id);
            keys->setValueNotifyingHost (keys->convertTo0to1 (1.0f));                 // even a size chosen later...
            loaded.setStateInformation (older.getData(), (int) older.getSize());
            expect (loaded.getPatchFromParameters()[P::ControllerZone] < 0.5f, "Fit chords off");
            keys->setValueNotifyingHost (keys->convertTo0to1 (1.0f));
            loaded.updateControllerProfile();
            expect (loaded.controllerProfile() == Profile::Unknown && loaded.controllerRange().hi == 127, "...changes nothing");
            expect (VibeForgeProcessor().getPatchFromParameters()[P::ControllerZone] > 0.5f, "new instances: on");
        }
    }
};

static ControllerTests controllerTests;
