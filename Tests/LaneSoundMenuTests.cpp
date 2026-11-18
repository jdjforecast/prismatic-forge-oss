// SEQ-3: the lane Sound menu, quick controls, Edit in SOUND and Sounds for this vibe (spec 2026-10-14 §4.3); engine 6's
// ceiling on the main sound plus the lane parts (SEQ-2 review M5) and its resting parts (M4); notes kept across a sound
// change (M1).
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include "../Source/ai/PromptParser.h"
#include "../Source/presets/PresetManager.h"
#include "../Source/ui/HelpView.h"
#include "SetFixtures.h"
#include "TestHelpers.h"
#include <juce_audio_processors/juce_audio_processors.h>

using namespace vf;
using namespace vftest;

namespace
{

void set (VibeForgeProcessor& p, P id, float real) { p.getParam (id)->setValueNotifyingHost (spec (id).normalise (real)); }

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

constexpr double kRate = 48000.0;
constexpr int kBlock = 256;

std::unique_ptr<VibeForgeProcessor> makeProcessor()
{
    auto p = std::make_unique<VibeForgeProcessor>();
    p->setPlayConfigDetails (0, 2, kRate, kBlock);
    p->prepareToPlay (kRate, kBlock);
    return p;
}

// Every lane-sound parameter to a value drawn from `seed` (floats off their defaults, so a normalised round trip that moves
// a value by a step would show).
void randomSound (VibeForgeProcessor& p, uint32_t seed)
{
    juce::Random rng ((juce::int64) seed);
    for (const auto& s : paramTable())
        if (presets::isStoredParam (s.index) && s.kind == Kind::Float)
            p.getParam (s.index)->setValueNotifyingHost (0.15f + 0.7f * rng.nextFloat());
}

// The chord track playing every melodic lane; the Free lane (3) is off and has its own sound, so whatever is edited in it
// makes no sound: the output is the main sound's alone.
std::unique_ptr<VibeForgeProcessor> mainOnlySet()
{
    auto p = makeProcessor();
    randomSound (*p, 7);
    set (*p, P::VibeOn, 1.0f);
    set (*p, P::PatOn, 1.0f);
    set (*p, P::PatSource, 1.0f);
    auto s = p->getSequencer();
    for (auto& ls : s.settings) ls.enabled = true;
    s.settings[3].enabled = false;
    p->setSequencer (s, true);
    auto l = p->laneSoundFromMain();
    l.name = "Free test";
    l.patch[P::FltCutoff] = 700.0f;
    l.patch[P::RevOn] = 0.0f;
    p->setLaneSound (3, l);
    p->tickForTests();
    return p;
}

// The lane-sound parameters a save and a reopen give (a value passes through its normalised form on the way).
Patch reopened (const juce::MemoryBlock& state)
{
    auto p = std::make_unique<VibeForgeProcessor>();
    p->setStateInformation (state.getData(), (int) state.getSize());
    p->tickForTests();
    return p->getPatchFromParameters();
}

struct Played
{
    std::vector<float> samples;                          // left then right, block after block
    float peak = 0.0f;
};

// `blocks` blocks of the playing transport; perBlock runs before each (the message thread's work between two blocks).
Played play (VibeForgeProcessor& p, int blocks, const std::function<void (int, VibeForgeProcessor&)>& perBlock = {},
             long* allocations = nullptr, const std::function<void (int, juce::MidiBuffer&)>& notes = {})
{
    Head head;
    p.setPlayHead (&head);
    juce::AudioBuffer<float> buffer (2, kBlock);
    juce::MidiBuffer midi;
    Played out;
    for (int b = 0; b < blocks; ++b)
    {
        if (perBlock)
            perBlock (b, p);
        buffer.clear();
        midi.clear();
        if (notes)
            notes (b, midi);
        {
            ScopedAllocCount count;
            p.processBlock (buffer, midi);
            if (allocations != nullptr)
                *allocations += count.count();
        }
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < kBlock; ++i)
            {
                out.samples.push_back (buffer.getSample (ch, i));
                out.peak = std::max (out.peak, std::abs (buffer.getSample (ch, i)));
            }
        head.ppq += kBlock / (kRate * 60.0 / 120.0);
    }
    p.setPlayHead (nullptr);
    return out;
}

bool sameBits (const std::vector<float>& a, const std::vector<float>& b)
{
    return a.size() == b.size() && std::memcmp (a.data(), b.data(), a.size() * sizeof (float)) == 0;
}

bool sameBits (const Patch& a, const Patch& b) { return std::memcmp (a.v.data(), b.v.data(), sizeof (a.v)) == 0; }

// RMS of one 64-sample window of the left channel in a Played (window index from the start).
float windowRms (const Played& p, int window)
{
    double s = 0.0;
    const int block = (window * 64) / kBlock, offset = (window * 64) % kBlock;
    for (int i = 0; i < 64; ++i)
    {
        const float x = p.samples[(size_t) (block * 2 * kBlock + offset + i)];
        s += (double) x * x;
    }
    return (float) std::sqrt (s / 64.0);
}

// The keys play the Bass lane's own sound (Vibe on, single notes, no pattern): a held key is one sustained part note.
std::unique_ptr<VibeForgeProcessor> keysOnBass()
{
    auto p = makeProcessor();
    set (*p, P::VibeOn, 1.0f);
    set (*p, P::PatOn, 0.0f);
    set (*p, P::VibeChords, 0.0f);
    set (*p, P::AmpS, 1.0f);
    auto l = p->laneSoundFromMain();
    l.name = "Bass test";
    for (auto fx : { P::RevOn, P::DlyOn })
        l.patch[fx] = 0.0f;                              // no tail: silent soon after the key goes up
    p->setLaneSound (1, l);
    p->setKeysLane (1);
    p->tickForTests();
    return p;
}

} // namespace

class LaneSoundMenuTests final : public juce::UnitTest
{
public:
    LaneSoundMenuTests() : juce::UnitTest ("SEQ-3 lane Sound menu and Edit in SOUND", "LaneSounds") {}

    void runTest() override
    {
        juce::ScopedJuceInitialiser_GUI gui;

        beginTest ("Edit in SOUND, then Cancel or Done: the main sound plays bit-identically throughout and its parameters "
                   "come back bit-equal");
        for (const bool keep : { false, true })
        {
            auto refOwner = mainOnlySet();
            const auto reference = play (*refOwner, 260);
            auto procOwner = mainOnlySet();
            auto& proc = *procOwner;
            const auto mainBefore = proc.getPatchFromParameters();
            long allocations = 0;
            juce::String why;
            const auto edited = play (proc, 260, [&] (int b, VibeForgeProcessor& p)
            {
                if (b == 40) expect (p.beginLaneEdit (3, &why), why);
                if (b == 41) p.tickForTests();               // the parameters take the Free lane's sound
                if (b == 60)
                {
                    expect (! sameBits (p.getPatchFromParameters(), mainBefore), "SOUND shows the lane's sound");
                    expectWithinAbsoluteError (p.getPatchFromParameters()[P::FltCutoff], 700.0f, 0.01f);
                    set (p, P::FltCutoff, 2400.0f);         // edits reach the lane, not the main sound
                    set (p, P::RevOn, 1.0f);
                }
                if (b == 120) expect (p.endLaneEdit (keep, &why), why);
                if (b == 121) p.tickForTests();             // the main sound's parameters back
                if (b == 125) p.tickForTests();
            }, &allocations);
            expect (sameBits (reference.samples, edited.samples), juce::String (keep ? "Done" : "Cancel") + ": the main sound did not move");
            expect (sameBits (proc.getPatchFromParameters(), mainBefore), "every parameter back to its exact value");
            expectEquals (proc.editingLane(), -1);
            expectEquals ((int) allocations, 0, "processBlock allocates nothing while editing");
            const auto& lane = proc.getLaneSounds().lanes[3];
            expectWithinAbsoluteError (lane.patch[P::FltCutoff], keep ? 2400.0f : 700.0f, 0.01f);
            expect (lane.patch.on (P::RevOn) == keep, keep ? "Done keeps the edit" : "Cancel keeps the old sound");
            expect (lane.name == "Free test");
        }

        beginTest ("Done is one undo step; Cancel is none; VIBE undo waits while a lane is open in SOUND");
        {
            auto procOwner = mainOnlySet();
            auto& proc = *procOwner;
            const auto steps = proc.vibeHistory().undoName();
            expect (proc.beginLaneEdit (3));
            play (proc, 2);
            proc.tickForTests();
            expect (! proc.undoVibe(), "undo is refused while editing");
            set (proc, P::FltCutoff, 3100.0f);
            expect (proc.endLaneEdit (false));
            play (proc, 2);
            proc.tickForTests();
            expect (proc.vibeHistory().undoName() == steps, "Cancel records no step");
            expect (proc.beginLaneEdit (3));
            play (proc, 2);
            proc.tickForTests();
            set (proc, P::FltCutoff, 3100.0f);
            expect (proc.endLaneEdit (true));
            play (proc, 2);
            proc.tickForTests();
            expect (proc.vibeHistory().undoName() == "Edit Free sound", proc.vibeHistory().undoName());
            expectWithinAbsoluteError (proc.getLaneSounds().lanes[3].patch[P::FltCutoff], 3100.0f, 0.01f);
            expect (proc.undoVibe());
            expectEquals (proc.getLaneSounds().lanes[3].patch[P::FltCutoff], 700.0f, "undo gives the lane its sound from before");
        }

        beginTest ("Edit in SOUND is refused for a lane on the main sound, a second lane, and while Morph is on");
        {
            auto procOwner = mainOnlySet();
            auto& proc = *procOwner;
            juce::String why;
            expect (! proc.beginLaneEdit (0, &why) && why.contains ("main sound"), why);
            expect (! proc.beginLaneEdit (vibe::kDrumsLane, &why));
            set (proc, P::MorphOn, 1.0f);
            expect (! proc.beginLaneEdit (3, &why) && why.contains ("Morph"), why);
            set (proc, P::MorphOn, 0.0f);
            auto l = proc.laneSoundFromMain();
            proc.setLaneSound (1, l);
            expect (proc.beginLaneEdit (3, &why), why);
            expect (! proc.beginLaneEdit (1, &why) && why.contains ("Free"), why);
            expect (proc.endLaneEdit (false));
            expectEquals (proc.editingLane(), -1, "ending before the parameters were written puts nothing back");
        }

        beginTest ("saving while editing keeps the main sound as main and the edited sound in its lane; it reopens out of edit mode");
        {
            auto procOwner = mainOnlySet();
            auto& proc = *procOwner;
            juce::MemoryBlock plain;
            proc.getStateInformation (plain);                // the set saved without an edit: what a reopen gives
            expect (proc.beginLaneEdit (3));
            play (proc, 2);
            proc.tickForTests();
            set (proc, P::FltCutoff, 4321.0f);
            set (proc, P::FltType, 2.0f);
            juce::MemoryBlock state;
            proc.getStateInformation (state);
            auto backOwner = makeProcessor();
            auto& back = *backOwner;
            back.setStateInformation (state.getData(), (int) state.getSize());
            back.tickForTests();
            expectEquals (back.editingLane(), -1);
            expect (sameBits (back.getPatchFromParameters(), reopened (plain)), "the main sound as the set saved without the edit");
            const auto& lane = back.getLaneSounds().lanes[3];
            expect (lane.own && lane.name == "Free test");
            expectWithinAbsoluteError (lane.patch[P::FltCutoff], 4321.0f, 0.01f);
            expectEquals (lane.patch.choice (P::FltType), 2);
            expect (proc.endLaneEdit (false));
        }

        beginTest ("Generate and Browse give the lane its kind of sound");
        {
            expect (vibe::lanePrompt (1, "dark rolling", false) == "dark rolling bass");
            expect (vibe::lanePrompt (1, "deep reese", false) == "deep reese", "a prompt that names a sound type keeps it");
            expect (vibe::lanePrompt (2, "", false) == "pluck");
            expect (vibe::lanePrompt (1, "darker", true) == "darker", "a tweak changes the lane's own sound");
            for (int lane = 0; lane < vibe::kLanes; ++lane)
            {
                const auto parsed = prompt::parse (vibe::lanePrompt (lane, "warm dreamy", false), false);
                expect (! parsed.sounds.empty());
                if (! parsed.sounds.empty())
                {
                    const auto role = roleInfo()[(size_t) parsed.sounds.front().topRole()].key;
                    expect (vibe::laneRoleKeys (lane).contains (role), vibe::laneName (lane) + juce::String (" -> ") + role);
                }
            }

            auto procOwner = makeProcessor();
            auto& proc = *procOwner;
            auto s = proc.getSequencer();
            s.locked[1] = true;                              // a lock does not stop your own Generate
            proc.setSequencer (s, true);
            proc.generateLaneSound (1, "dark rolling");
            proc.runLaneJobForTests();
            const auto& bass = proc.getLaneSounds().lanes[1];
            expect (bass.own, "the Bass lane has its own sound");
            expect (vibe::laneRoleKeys (1).contains (bass.role), "a bass: " + bass.role);
            expect (proc.vibeHistory().undoName() == "Bass sound", proc.vibeHistory().undoName());
            expectEquals (engineVersion (bass.patch), engineVersion (proc.getPatchFromParameters()), "on the set's engine");
            expect (proc.laneReport().text.startsWith ("Bass sound: Bass ("), proc.laneReport().text);

            // Browse: a preset becomes the lane's sound (its name, role and file; the set's engine).
            const auto dir = juce::File::createTempFile ("seq3-presets");
            dir.createDirectory();
            PresetData d;
            d.info.name = "Test Reese";
            d.info.role = "reese";
            d.patch = Patch::defaults();
            d.patch[P::FltCutoff] = 333.0f;
            const auto file = dir.getChildFile ("Test Reese.vfpreset");
            expect (presets::save (d, file));
            set (proc, P::EngineVersion, 4.0f);
            const auto fromPreset = proc.laneSoundFromPreset (file);
            expect (fromPreset.own && fromPreset.name == "Test Reese" && fromPreset.role == "reese");
            expect (fromPreset.presetFile == file.getFullPathName());
            expectEquals (fromPreset.patch[P::FltCutoff], 333.0f);
            expectEquals (engineVersion (fromPreset.patch), 4);
            expect (vibe::laneRoleKeys (1).contains (fromPreset.role), "Browse on the Bass lane lists it");
            expect (! proc.laneSoundFromPreset (dir.getChildFile ("missing.vfpreset")).own);
            dir.deleteRecursively();
        }

        beginTest ("Sounds for this vibe: Bass, Arp and Free when on, unlocked and playing sound, as one undo step");
        {
            auto procOwner = makeProcessor();
            auto& proc = *procOwner;
            auto s = proc.getSequencer();
            for (auto& ls : s.settings) ls.enabled = true;
            s.locked[2] = true;                              // Arp locked: it keeps the main sound
            s.settings[3].output = vibe::LaneOutput::MidiOut; // Free plays through MIDI out only: no sound to make
            proc.setSequencer (s, true);
            auto bass = vibe::LaneSound {};
            bass.level = 0.5f;                               // the lane keeps its level when it gets the new sound
            proc.setLaneSound (1, bass);
            const auto before = proc.getLaneSounds();
            proc.makeSoundsForVibe ("dark techno");
            expect (proc.laneJobRunning() && proc.laneJobStatus() == "Making bass...", proc.laneJobStatus());
            proc.runLaneJobForTests();
            const auto& after = proc.getLaneSounds();
            expect (after.lanes[1].own && vibe::laneRoleKeys (1).contains (after.lanes[1].role), after.lanes[1].role);
            expectEquals (after.lanes[1].level, 0.5f);
            expect (! after.lanes[0].own, "the Chords lane keeps the main sound");
            expect (! after.lanes[2].own, "a locked lane keeps its sound");
            expect (! after.lanes[3].own, "a MIDI-out lane gets no sound");
            expect (proc.vibeHistory().undoName() == "Sounds for this vibe");
            expect (! proc.laneJobRunning() && proc.laneJobStatus().isEmpty());
            expect (proc.undoVibe());
            expect (proc.getLaneSounds() == before, "one undo takes all of it back");
        }

        beginTest ("review fixes: a restore cancels a lane job; level and pan move while the lane is open in SOUND; a tweak keeps "
                   "the lane's role and macros");
        {
            auto procOwner = makeProcessor();
            auto& proc = *procOwner;
            juce::MemoryBlock plain;
            proc.getStateInformation (plain);
            auto s = proc.getSequencer();
            for (auto& ls : s.settings) ls.enabled = true;
            proc.setSequencer (s, true);
            proc.makeSoundsForVibe ("dark techno");
            expect (proc.laneJobRunning());
            proc.setStateInformation (plain.getData(), (int) plain.getSize());   // Live undo, a preset load into the device
            expect (! proc.laneJobRunning(), "the restore cancels it");
            proc.runLaneJobForTests();
            for (int lane = 0; lane < vibe::kLanes; ++lane)
                expect (! proc.getLaneSounds().lanes[(size_t) lane].own, "nothing lands on the restored set");

            auto editOwner = mainOnlySet();
            auto& edit = *editOwner;
            expect (edit.beginLaneEdit (3));
            play (edit, 2);
            edit.tickForTests();
            auto l = edit.getLaneSounds().lanes[3];
            l.level = 0.5f;
            l.pan = 0.25f;
            l.patch[P::FltCutoff] = 9999.0f;                // the sound itself stays the parameters' while editing
            edit.setLaneSound (3, l, "Free level");
            expectEquals (edit.getLaneSounds().lanes[3].level, 0.5f);
            expectEquals (edit.getLaneSounds().lanes[3].pan, 0.25f);
            expectEquals (edit.getLaneSounds().lanes[3].patch[P::FltCutoff], 700.0f);
            expect (edit.endLaneEdit (true));
            play (edit, 2);
            edit.tickForTests();
            expectEquals (edit.getLaneSounds().lanes[3].level, 0.5f, "Done keeps the level set meanwhile");

            auto tweakOwner = makeProcessor();
            auto& tweak = *tweakOwner;
            auto bass = tweak.laneSoundFromMain();
            bass.name = "Low One";
            bass.role = "bass";
            bass.patch[P::MacroGrit] = 0.8f;
            tweak.setLaneSound (1, bass);
            tweak.generateLaneSound (1, "darker");
            tweak.runLaneJobForTests();
            const auto& after = tweak.getLaneSounds().lanes[1];
            expect (vibe::laneRoleKeys (1).contains (after.role), "still a bass: " + after.role);
            expectEquals (after.patch[P::MacroGrit], 0.8f, "the lane's macros stay");
        }

        beginTest ("a quick control (a macro) glides: the lane's notes play on without the fade a new sound makes");
        {
            auto procOwner = keysOnBass();
            auto& proc = *procOwner;
            const auto r = play (proc, 120, [] (int b, VibeForgeProcessor& p)
            {
                if (b == 60)
                {
                    auto l = p.getLaneSounds().lanes[1];
                    l.patch[P::MacroTone] = 0.9f;
                    p.setLaneSound (1, l, "Bass tone");
                }
            }, nullptr, [] (int b, juce::MidiBuffer& m) { if (b == 10) m.addEvent (juce::MidiMessage::noteOn (1, 45, (juce::uint8) 100), 0); });
            float least = 1.0f;
            for (int w = 60 * 4; w < 70 * 4; ++w)
                least = std::min (least, windowRms (r, w));
            expect (least > 1.0e-3f, "no dip to silence across the change: " + juce::String (least));
            auto moved = proc.getLaneSounds().lanes[1].patch;
            expect (! vibe::differsInMacrosOnly (moved, moved), "the same sound is no change");
            moved[P::MacroGrit] = 0.1f;
            expect (vibe::differsInMacrosOnly (moved, proc.getLaneSounds().lanes[1].patch));
            moved[P::FltCutoff] = 123.0f;
            expect (! vibe::differsInMacrosOnly (moved, proc.getLaneSounds().lanes[1].patch), "a sound parameter: a new sound");
        }

        beginTest ("SEQ-2 M1: a held note on a lane plays on with the lane's new sound");
        {
            auto procOwner = keysOnBass();
            auto& proc = *procOwner;
            const auto r = play (proc, 160, [] (int b, VibeForgeProcessor& p)
            {
                if (b == 60)
                {
                    auto l = p.getLaneSounds().lanes[1];
                    l.patch[P::FltCutoff] = 900.0f;           // a new sound: the part fades over
                    p.setLaneSound (1, l, "Bass sound");
                }
            }, nullptr, [] (int b, juce::MidiBuffer& m) { if (b == 10) m.addEvent (juce::MidiMessage::noteOn (1, 45, (juce::uint8) 100), 0); });
            float after = 0.0f;
            for (int w = 80 * 4; w < 150 * 4; ++w)
                after = std::max (after, windowRms (r, w));
            expect (after > 1.0e-3f, "the held note sounds after the change: " + juce::String (after));
        }

        beginTest ("SEQ-2 M4 (engine 6): a part silent for a second rests, and plays again on its next note; engine 5 never rests");
        for (const int engineNow : { 6, 5 })
        {
            auto procOwner = keysOnBass();
            auto& proc = *procOwner;
            set (proc, P::EngineVersion, (float) engineNow);
            set (proc, P::AmpR, 0.05f);
            bool rested = false;
            const auto r = play (proc, 700, [&] (int b, VibeForgeProcessor& p)
            {
                if (b == 560) rested = p.partRestingForTests (1);
            }, nullptr, [] (int b, juce::MidiBuffer& m)
            {
                if (b == 10) m.addEvent (juce::MidiMessage::noteOn (1, 45, (juce::uint8) 100), 0);
                if (b == 30) m.addEvent (juce::MidiMessage::noteOff (1, 45), 0);
                if (b == 600) m.addEvent (juce::MidiMessage::noteOn (1, 52, (juce::uint8) 100), 0);
            });
            expect (rested == (engineNow >= vibe::kLaneMixEngine), "engine " + juce::String (engineNow));
            float again = 0.0f;
            for (int w = 610 * 4; w < 650 * 4; ++w)
                again = std::max (again, windowRms (r, w));
            expect (again > 1.0e-3f, "it plays its next note");
            expect (! proc.partRestingForTests (1));
        }

        beginTest ("engine 6: the main sound and the lane parts stay under 0 dBFS; the saved Vibe sets (engine 5) sum as before");
        {
            for (auto* name : { "20_vibe_lanes.state", "21_vibe_solo_keys.state", "92_au_vibe_lanes.aupreset" })
            {
                juce::MemoryBlock saved, newer;
                juce::String error;
                expect (sets::loadState (sets::folder().getChildFile (name), saved, error), error);
                {
                    auto pOwner = makeProcessor();
                    pOwner->setStateInformation (saved.getData(), (int) saved.getSize());
                    pOwner->tickForTests();
                    expectEquals (engineVersion (pOwner->getPatchFromParameters()), 5, "saved on engine 5");
                    set (*pOwner, P::EngineVersion, 6.0f);
                    pOwner->getStateInformation (newer);
                }
                const auto e5 = sets::render (saved, {});
                const auto e6 = sets::render (newer, {});
                logMessage (juce::String (name) + ": peak " + juce::String (e5.peakDb(), 2) + " dBFS on engine 5 (as saved), "
                            + juce::String (e6.peakDb(), 2) + " dBFS on engine 6; RMS " + juce::String (e5.rmsDb(), 2) + " -> "
                            + juce::String (e6.rmsDb(), 2) + " dBFS");
                expect (e6.peak <= 1.0f, juce::String (name) + " on engine 6: " + juce::String (e6.peakDb(), 2) + " dBFS");
                expect (e6.nonFinite == 0);
            }

            // Four lanes at +6 dB on a new instance.
            auto procOwner = makeProcessor();
            auto& proc = *procOwner;
            set (proc, P::VibeOn, 1.0f);
            set (proc, P::PatOn, 1.0f);
            set (proc, P::PatSource, 1.0f);
            set (proc, P::RevOn, 1.0f);
            auto s = proc.getSequencer();
            for (auto& ls : s.settings) ls.enabled = true;
            proc.setSequencer (s, true);
            for (int lane = 1; lane < vibe::kLanes; ++lane)
            {
                auto l = proc.laneSoundFromMain();
                l.level = 2.0f;
                proc.setLaneSound (lane, l);
            }
            proc.tickForTests();
            expectEquals (engineVersion (proc.getPatchFromParameters()), vibe::kLaneMixEngine, "a new instance is on engine 6");
            const auto loud = play (proc, 400);
            logMessage ("four lanes at +6 dB on engine 6: peak " + juce::String (juce::Decibels::gainToDecibels (loud.peak), 2) + " dBFS");
            expect (loud.peak <= 1.0f && loud.peak > 0.5f, juce::String (loud.peak));
        }

        beginTest ("every new control has help: the sound row, the Sound menu and the Edit in SOUND banner");
        {
            auto procOwner = mainOnlySet();
            auto& proc = *procOwner;
            std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditor());
            editor->setSize (1180, 802);
            juce::StringArray missing;
            int checked = 0;
            std::function<void (juce::Component&)> check = [&] (juce::Component& c)
            {
                for (auto* child : c.getChildren())
                {
                    const bool control = dynamic_cast<juce::Button*> (child) != nullptr || dynamic_cast<juce::Slider*> (child) != nullptr;
                    if (control && (dynamic_cast<ui::LaneEditBanner*> (&c) != nullptr || dynamic_cast<ui::LaneSoundMenu*> (&c) != nullptr
                                    || dynamic_cast<ui::LaneEditor*> (&c) != nullptr))
                    {
                        ++checked;
                        const auto h = ui::helpFor (child, editor.get());
                        if (! h.has_value() || h->what.isEmpty())
                            missing.add (child->getName() + (dynamic_cast<juce::Button*> (child) != nullptr
                                                                 ? " " + dynamic_cast<juce::Button*> (child)->getButtonText() : juce::String()));
                    }
                    check (*child);
                }
            };
            check (*editor);
            logMessage ("SEQ-3 controls checked: " + juce::String (checked));
            expect (checked >= 2 + 2 + 2 + kNumMacros + 4, juce::String (checked));
            expect (missing.isEmpty(), "no help: " + missing.joinIntoString (", "));
        }
    }
};

static LaneSoundMenuTests laneSoundMenuTests;
