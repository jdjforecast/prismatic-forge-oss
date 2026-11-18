// SEQ-2: a sound per lane (lane parts, routing, keys, solo, the LaneSounds state).
//
// The old-set golden pins a set saved before SEQ-2 (Tests/fixtures/seq/old_set.state) to its exact render: every lane on
// (Bass also to MIDI out), the drum lane, the chord track playing, the reverb on and two live key presses. Record it
// on code that has not changed the audio path with
//   VF_UPDATE_SEQ2_GOLDEN=1 ./VibeForgeTests LaneSounds
#include "../Source/PluginProcessor.h"
#include "../Source/presets/PresetManager.h"
#include "TestHelpers.h"
#include <juce_audio_processors/juce_audio_processors.h>
#include <set>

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

juce::File seqFixtures() { return juce::File (VIBEFORGE_FIXTURES_DIR).getChildFile ("seq"); }
juce::File oldSetFile() { return seqFixtures().getChildFile ("old_set.state"); }
juce::File oldSetGolden() { return juce::File (VIBEFORGE_FIXTURES_DIR).getParentDirectory().getChildFile ("golden").getChildFile ("seq2_old_set.json"); }

constexpr double kRate = 48000.0;
constexpr int kBlock = 256;

void prepare (VibeForgeProcessor& proc)
{
    proc.setPlayConfigDetails (0, 2, kRate, kBlock);
    proc.prepareToPlay (kRate, kBlock);
}

// The set as it was saved before lane sounds existed.
juce::MemoryBlock makeOldSet()
{
    auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
    prepare (proc);
    set (proc, P::VibeOn, 1.0f);
    set (proc, P::PatOn, 1.0f);
    set (proc, P::PatSource, 1.0f);                         // Chord Track: plays with the transport
    set (proc, P::MidiOut, 1.0f);
    set (proc, P::RevOn, 1.0f);
    auto s = proc.getSequencer();
    for (auto& ls : s.settings) ls.enabled = true;
    s.settings[1].output = vibe::LaneOutput::Both;
    s.drums.enabled = true;
    proc.setSequencer (s, true);
    juce::MemoryBlock state;
    proc.getStateInformation (state);
    return state;
}

struct Render
{
    uint64_t hash = 1469598103934665603ull;               // FNV-1a over every output sample's bits and every MIDI byte
    float peak = 0.0f;
    int midiEvents = 0;

    void add (const void* data, size_t bytes) noexcept
    {
        const auto* b = static_cast<const uint8_t*> (data);
        for (size_t i = 0; i < bytes; ++i)
            hash = (hash ^ b[i]) * 1099511628211ull;
    }
};

// ~2 s (two bars) of the restored set, with two live key presses.
Render renderSet (const juce::MemoryBlock& state, const std::function<void (VibeForgeProcessor&)>& before = {})
{
    auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
    Head head;
    prepare (proc);
    proc.setStateInformation (state.getData(), (int) state.getSize());
    proc.tickForTests();
    if (before)
        before (proc);
    proc.setPlayHead (&head);
    juce::AudioBuffer<float> buffer (2, kBlock);
    juce::MidiBuffer midi;
    Render r;
    for (int b = 0; b < 400; ++b)
    {
        buffer.clear();
        midi.clear();
        if (b == 40)  midi.addEvent (juce::MidiMessage::noteOn (1, 64, (juce::uint8) 100), 17);
        if (b == 120) midi.addEvent (juce::MidiMessage::noteOff (1, 64), 3);
        if (b == 200) midi.addEvent (juce::MidiMessage::noteOn (1, 52, (juce::uint8) 90), 100);
        if (b == 300) midi.addEvent (juce::MidiMessage::noteOff (1, 52), 0);
        proc.processBlock (buffer, midi);
        for (int ch = 0; ch < 2; ++ch)
        {
            r.add (buffer.getReadPointer (ch), sizeof (float) * (size_t) kBlock);
            for (int i = 0; i < kBlock; ++i)
                r.peak = std::max (r.peak, std::abs (buffer.getSample (ch, i)));
        }
        for (const auto meta : midi)
        {
            r.add (&meta.samplePosition, sizeof (meta.samplePosition));
            r.add (meta.data, (size_t) meta.numBytes);
            ++r.midiEvents;
        }
        head.ppq += kBlock / (kRate * 60.0 / 120.0);
    }
    return r;
}

class LaneSoundGoldenTests final : public juce::UnitTest
{
public:
    LaneSoundGoldenTests() : juce::UnitTest ("SEQ-2 old sets render bit-identical", "LaneSounds") {}

    void runTest() override
    {
        juce::ScopedJuceInitialiser_GUI gui;
        const bool update = juce::SystemStats::getEnvironmentVariable ("VF_UPDATE_SEQ2_GOLDEN", {}) == "1";

        beginTest ("a set saved before lane sounds plays exactly as it did (audio and MIDI)");
        if (update)
        {
            seqFixtures().createDirectory();
            const auto state = makeOldSet();
            expect (oldSetFile().replaceWithData (state.getData(), state.getSize()));
            const auto r = renderSet (state);
            auto* obj = new juce::DynamicObject();
            obj->setProperty ("hash", juce::String::toHexString ((juce::int64) r.hash));
            obj->setProperty ("peak", (double) r.peak);
            obj->setProperty ("midiEvents", r.midiEvents);
            expect (oldSetGolden().replaceWithText (juce::JSON::toString (juce::var (obj)) + "\n"));
            logMessage ("recorded " + oldSetGolden().getFullPathName());
        }
        juce::MemoryBlock state;
        expect (oldSetFile().loadFileAsData (state), "missing " + oldSetFile().getFullPathName());
        const auto golden = juce::JSON::parse (oldSetGolden());
        expect (golden.isObject(), "missing " + oldSetGolden().getFullPathName());
        const auto r = renderSet (state);
        expect (r.peak > 1.0e-3f, "the set plays");
        expect (r.midiEvents > 0, "the MIDI lane plays");
        expectEquals (juce::String::toHexString ((juce::int64) r.hash), golden["hash"].toString(), "render hash");
        expectEquals (r.midiEvents, (int) golden["midiEvents"]);
    }
};

static LaneSoundGoldenTests laneSoundGoldenTests;

//==============================================================================
struct Played
{
    float peak = 0.0f;
    std::vector<int> noteOnChannels;              // MIDI out note-ons, by channel
};

// `blocks` of 256 at 48 kHz from a fresh processor: `setup` before playing, `keys` adds live MIDI per block,
// `between` runs on the "message thread" between blocks (allocations there are fine); `allocations` counts the audio
// thread's (processBlock's) allocations when given.
Played play (const std::function<void (VibeForgeProcessor&)>& setup, int blocks = 200,
             const std::function<void (int, juce::MidiBuffer&)>& keys = {},
             const std::function<void (int, VibeForgeProcessor&)>& between = {}, long* allocations = nullptr)
{
    auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
    Head head;
    prepare (proc);
    setup (proc);
    proc.setPlayHead (&head);
    juce::AudioBuffer<float> buffer (2, kBlock);
    juce::MidiBuffer midi;
    midi.ensureSize (4096);
    Played out;
    for (int b = 0; b < blocks; ++b)
    {
        if (between)
            between (b, proc);
        buffer.clear();
        midi.clear();
        if (keys)
            keys (b, midi);
        {
            ScopedAllocCount counter;
            proc.processBlock (buffer, midi);
            if (allocations != nullptr)
                *allocations += counter.count();
        }
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < kBlock; ++i)
                out.peak = std::max (out.peak, std::abs (buffer.getSample (ch, i)));
        for (const auto meta : midi)
        {
            const auto m = meta.getMessage();
            if (m.isNoteOn())
                out.noteOnChannels.push_back (m.getChannel());
        }
        head.ppq += kBlock / (kRate * 60.0 / 120.0);
    }
    return out;
}

// Only the Bass lane plays (the chord track, with the transport), through this synth.
void bassOnly (VibeForgeProcessor& proc)
{
    set (proc, P::VibeOn, 1.0f);
    set (proc, P::PatOn, 1.0f);
    set (proc, P::PatSource, 1.0f);
    auto s = proc.getSequencer();
    for (auto& ls : s.settings) ls.enabled = false;
    s.settings[1].enabled = true;
    s.drums.enabled = false;
    proc.setSequencer (s, true);
}

vibe::LaneSound ownSound (VibeForgeProcessor& proc, float level = 1.0f)
{
    auto l = proc.laneSoundFromMain();
    l.level = level;
    return l;
}

class LaneSoundTests final : public juce::UnitTest
{
public:
    LaneSoundTests() : juce::UnitTest ("SEQ-2 lane sounds", "LaneSounds") {}

    void runTest() override
    {
        juce::ScopedJuceInitialiser_GUI gui;

        beginTest ("LaneSounds XML: own lanes, level, pan, solo and keys round-trip; main lanes are not written");
        {
            vibe::LaneSounds s;
            expect (s.isDefault());
            s.lanes[1].own = true;
            s.lanes[1].patch[P::FltCutoff] = 432.0f;
            s.lanes[1].name = "Reese 03";
            s.lanes[1].role = "bass";
            s.lanes[1].level = 0.7f;
            s.lanes[1].pan = -0.25f;
            s.solo[vibe::kDrumsLane] = true;
            s.keys = 1;
            const auto xml = vibe::toXml (s);
            expectEquals (xml->getNumChildElements(), 1);
            const auto back = vibe::laneSoundsFromXml (*xml);
            expect (back == s);
            expect (! back.isDefault());
            // Unknown parameters are ignored, missing ones default.
            auto edited = std::make_unique<juce::XmlElement> (*xml);
            auto* lane = edited->getChildByName ("Lane");
            lane->createNewChildElement ("P")->setAttribute ("id", "noSuchParameter");
            lane->removeChildElement (lane->getChildByAttribute ("id", spec (P::FltCutoff).id), true);
            const auto partial = vibe::laneSoundsFromXml (*edited);
            expectWithinAbsoluteError (partial.lanes[1].patch[P::FltCutoff], Patch::defaults()[P::FltCutoff], 1.0e-6f);
        }

        beginTest ("a lane sound keeps only what a preset stores (no Vibe or session parameters)");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            set (proc, P::VibeKey, 4.0f);
            const auto l = proc.laneSoundFromMain();
            expect (l.own);
            expectWithinAbsoluteError (l.patch[P::VibeKey], Patch::defaults()[P::VibeKey], 1.0e-6f);
        }

        beginTest ("the set keeps the lanes' sounds, the solo and the keys lane; an old set has none");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.setLaneSound (2, ownSound (proc, 0.5f));
            proc.setLaneSolo (2, true);
            proc.setKeysLane (2);
            juce::MemoryBlock state;
            proc.getStateInformation (state);
            auto restoredOwner = std::make_unique<VibeForgeProcessor>(); auto& restored = *restoredOwner;
            restored.setStateInformation (state.getData(), (int) state.getSize());
            expect (restored.getLaneSounds() == proc.getLaneSounds());

            juce::MemoryBlock old;
            expect (oldSetFile().loadFileAsData (old));
            auto fromOldOwner = std::make_unique<VibeForgeProcessor>(); auto& fromOld = *fromOldOwner;
            fromOld.setLaneSound (1, ownSound (fromOld));          // a stale sound must not survive loading a set
            fromOld.setStateInformation (old.getData(), (int) old.getSize());
            expect (fromOld.getLaneSounds().isDefault());
            juce::MemoryBlock resaved;
            fromOld.getStateInformation (resaved);
            expect (! resaved.toString().contains ("LaneSounds"), "a set without lane sounds saves none");
        }

        beginTest ("a vibe file keeps the lanes' sounds; loading it keeps a locked lane's sound, the solo and the keys");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            proc.setLaneSound (1, ownSound (proc, 0.6f));
            PresetData d;
            d.patch = proc.getPatchFromParameters();
            d.vibe = presets::captureVibe (d.patch, "test");
            d.vibe->laneSounds = vibe::toXml (proc.getLaneSounds());
            const auto xml = juce::parseXML (presets::toXmlString (d));
            const auto back = presets::fromXml (*xml);
            expect (back.has_value() && back->vibe.has_value() && back->vibe->laneSounds != nullptr);
            const auto sounds = vibe::laneSoundsFromXml (*back->vibe->laneSounds);
            expect (sounds.lanes[1] == proc.getLaneSounds().lanes[1]);

            auto otherOwner = std::make_unique<VibeForgeProcessor>(); auto& other = *otherOwner;
            auto s = other.getSequencer();
            s.locked[1] = true;
            other.setSequencer (s);
            other.setLaneSolo (0, true);
            other.setKeysLane (3);
            vibe::LaneSounds incoming = sounds;
            incoming.lanes[2] = sounds.lanes[1];
            other.loadVibe (other.getPatchFromParameters(), nullptr, "test", &incoming);
            expect (! other.getLaneSounds().lanes[1].own, "the locked Bass keeps its (main) sound");
            expect (other.getLaneSounds().lanes[2].own, "the Arp takes the vibe's");
            expect (other.getLaneSounds().solo[0] && other.getLaneSounds().keys == 3);
            expect (other.undoVibe());
            expect (! other.getLaneSounds().lanes[2].own, "one undo step");
        }

        beginTest ("a lane with its own sound plays it - the main engine no longer plays that lane");
        {
            const auto onMain = play ([] (VibeForgeProcessor& p) { bassOnly (p); });
            const auto silentPart = play ([] (VibeForgeProcessor& p) { bassOnly (p); p.setLaneSound (1, ownSound (p, 0.0f)); });
            const auto ownPart = play ([] (VibeForgeProcessor& p) { bassOnly (p); p.setLaneSound (1, ownSound (p, 1.0f)); });
            expect (onMain.peak > 1.0e-3f, "the bass plays on the main sound");
            expect (silentPart.peak < 1.0e-6f, "at level 0 nothing plays: the notes went to the part, not the main engine");
            expect (ownPart.peak > 1.0e-3f, "the part plays the bass");
        }

        beginTest ("a sound change mid-play fades the part over; back to main fades it out (no allocation on the audio thread)");
        {
            long allocations = 0;
            const auto r = play ([] (VibeForgeProcessor& p) { bassOnly (p); p.setLaneSound (1, ownSound (p)); }, 300, {},
                                 [] (int b, VibeForgeProcessor& p)
                                 {
                                     if (b == 100)
                                     {
                                         auto l = ownSound (p);
                                         l.patch[P::FltCutoff] = 300.0f;
                                         p.setLaneSound (1, l);
                                     }
                                     if (b == 150) p.setLaneSolo (1, true);
                                     if (b == 200) p.setLaneSound (1, vibe::LaneSound {});
                                 },
                                 &allocations);
            expect (r.peak > 1.0e-3f && r.peak < 4.0f);
            expectEquals ((int) allocations, 0, "processBlock allocates nothing");
        }

        beginTest ("solo: only the soloed lane's notes go out (and the drum lane's only when it is soloed)");
        {
            auto midiLanes = [] (VibeForgeProcessor& p)
            {
                set (p, P::VibeOn, 1.0f);
                set (p, P::PatOn, 1.0f);
                set (p, P::PatSource, 1.0f);
                auto s = p.getSequencer();
                for (int i = 0; i < vibe::kLanes; ++i)
                {
                    s.settings[(size_t) i].enabled = true;
                    s.settings[(size_t) i].output = vibe::LaneOutput::MidiOut;
                    s.settings[(size_t) i].channel = (uint8_t) (i + 1);
                }
                s.drums = vibe::makeDrumStyle (1, s.drums);
                s.drums.enabled = true;
                s.drums.output = vibe::DrumOutput::MidiOut;
                s.drums.channel = 10;
                p.setSequencer (s, true);
            };
            const auto all = play (midiLanes);
            std::set<int> channels (all.noteOnChannels.begin(), all.noteOnChannels.end());
            expect (channels.count (2) == 1 && channels.count (10) == 1, "Bass and the drums play without a solo");
            const auto bass = play ([&] (VibeForgeProcessor& p) { midiLanes (p); p.setLaneSolo (1, true); });
            expect (! bass.noteOnChannels.empty());
            for (int ch : bass.noteOnChannels)
                expectEquals (ch, 2);
            const auto drums = play ([&] (VibeForgeProcessor& p) { midiLanes (p); p.setLaneSolo (vibe::kDrumsLane, true); });
            expect (! drums.noteOnChannels.empty());
            for (int ch : drums.noteOnChannels)
                expectEquals (ch, 10);
        }

        beginTest ("the keys play the selected lane's sound, the kit for Drums, and the main sound otherwise");
        {
            auto keysOnly = [] (VibeForgeProcessor& p)
            {
                set (p, P::VibeOn, 1.0f);                     // Vibe on, no pattern: the keys play directly
                set (p, P::VibeChords, 0.0f);
                p.setSequencer (p.getSequencer(), true);
            };
            auto press = [] (int note) { return [note] (int b, juce::MidiBuffer& m) { if (b == 10) m.addEvent (juce::MidiMessage::noteOn (1, note, (juce::uint8) 110), 0);
                                                                                     if (b == 60) m.addEvent (juce::MidiMessage::noteOff (1, note), 0); }; };
            expect (play (keysOnly, 100, press (60)).peak > 1.0e-3f, "main sound");
            expect (play ([&] (VibeForgeProcessor& p) { keysOnly (p); p.setLaneSound (1, ownSound (p, 0.0f)); p.setKeysLane (1); }, 100, press (60)).peak < 1.0e-6f,
                    "the Bass lane's sound (silent here): not the main one");
            expect (play ([&] (VibeForgeProcessor& p) { keysOnly (p); p.setKeysLane (2); }, 100, press (60)).peak > 1.0e-3f,
                    "a lane on the main sound: the keys play the main sound");
            expect (play ([&] (VibeForgeProcessor& p) { keysOnly (p); p.setKeysLane (vibe::kDrumsLane); }, 100, press (36)).peak > 1.0e-3f,
                    "Drums: C1 plays the kick");
            expect (play ([&] (VibeForgeProcessor& p) { keysOnly (p); p.setKeysLane (vibe::kDrumsLane); }, 100, press (60)).peak < 1.0e-6f,
                    "Drums: a note that is no drum plays nothing");
        }

        beginTest ("a lane sound is one undo step; the solo and the keys lane are not steps");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            const int steps = proc.vibeHistory().size();
            proc.setLaneSound (2, ownSound (proc), "Copy main to Arp");
            expectEquals (proc.vibeHistory().size(), steps + 1);
            expectEquals (proc.vibeHistory().undoName(), juce::String ("Copy main to Arp"));
            proc.setLaneSolo (2, true);
            proc.setKeysLane (2);
            expectEquals (proc.vibeHistory().size(), steps + 1);
            expect (proc.undoVibe());
            expect (! proc.getLaneSounds().lanes[2].own);
            expect (proc.getLaneSounds().solo[2] && proc.getLaneSounds().keys == 2, "undo leaves the solo and the keys");
            expect (proc.redoVibe());
            expect (proc.getLaneSounds().lanes[2].own);
        }

        beginTest ("review I1: the keys leaving a part let go of its pedal, bend and pressure; all notes off reaches every part");
        {
            VibeEngine engine;
            engine.prepare (kRate);
            std::array<EventList, vibe::kLanes + 1> lists;
            EventList in, out, midiOut;
            VibeEngine::Settings s;
            s.on = true;
            s.keysPart = 1;
            auto t = makeTransport (kRate);
            in.add ({ 0, { 0xb0, 64, 127 }, 3 });                      // pedal down while the keys play the Bass part
            engine.process (in, out, midiOut, s, t, kBlock, nullptr, lists.data());
            bool down = false;
            for (int i = 0; i < lists[1].size(); ++i)
                down = down || (lists[1][i].bytes[0] == 0xb0 && lists[1][i].bytes[1] == 64 && lists[1][i].bytes[2] == 127);
            expect (down, "the pedal reaches the part the keys play");
            in.clear();
            s.keysPart = 2;                                            // another lane selected
            engine.process (in, out, midiOut, s, t, kBlock, nullptr, lists.data());
            bool up = false, bendCentre = false;
            for (int i = 0; i < lists[1].size(); ++i)
            {
                up = up || (lists[1][i].bytes[0] == 0xb0 && lists[1][i].bytes[1] == 64 && lists[1][i].bytes[2] == 0);
                bendCentre = bendCentre || (lists[1][i].bytes[0] == 0xe0 && lists[1][i].bytes[2] == 64);
            }
            expect (up && bendCentre, "the Bass part's pedal is released and its bend centred");
            in.add ({ 0, { 0xb0, 123, 0 }, 3 });                       // all notes off
            engine.process (in, out, midiOut, s, t, kBlock, nullptr, lists.data());
            for (int p = 0; p < vibe::kLanes; ++p)
            {
                bool got = false;
                for (int i = 0; i < lists[(size_t) p].size(); ++i)
                    got = got || (lists[(size_t) p][i].bytes[0] == 0xb0 && lists[(size_t) p][i].bytes[1] == 123);
                expect (got, "all notes off reaches part " + juce::String (p));
            }
        }

        beginTest ("review I3: Master Gain reaches a lane's own sound");
        {
            const auto loud = play ([] (VibeForgeProcessor& p) { bassOnly (p); p.setLaneSound (1, ownSound (p)); });
            const auto quiet = play ([] (VibeForgeProcessor& p) { bassOnly (p); p.setLaneSound (1, ownSound (p)); set (p, P::MasterGain, -30.0f); });
            expect (loud.peak > 1.0e-3f);
            expect (quiet.peak < loud.peak * 0.2f, "-24 dB of Master Gain: " + juce::String (quiet.peak) + " vs " + juce::String (loud.peak));
        }

        beginTest ("review I4: a lane sound keeps the engine it was copied from (and saves it)");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            set (proc, P::EngineVersion, 3.0f);
            const auto l = proc.laneSoundFromMain();
            expectEquals (engineVersion (l.patch), 3);
            vibe::LaneSounds s;
            s.lanes[0] = l;
            const auto back = vibe::laneSoundsFromXml (*vibe::toXml (s));
            expectEquals (engineVersion (back.lanes[0].patch), 3);
            auto xml = vibe::toXml (s);
            xml->getChildByName ("Lane")->removeAttribute ("engine");
            expectEquals (engineVersion (vibe::laneSoundsFromXml (*xml).lanes[0].patch), engineVersion (Patch::defaults()),
                          "missing: the current engine");
            xml->getChildByName ("Lane")->setAttribute ("level", "nan");
            expect (std::isfinite (vibe::laneSoundsFromXml (*xml).lanes[0].level), "a corrupt level is not NaN");
        }

        beginTest ("a part sounds at most its lane's voices (Bass 2)");
        {
            expectEquals (vibe::partVoiceLimit (0), 8);
            expectEquals (vibe::partVoiceLimit (1), 2);
            SynthEngine engine;
            engine.prepare (kRate, kBlock);
            engine.setVoiceLimit (vibe::partVoiceLimit (1));
            const auto patch = Patch::defaults();
            auto t = makeTransport (kRate);
            std::vector<float> l (kBlock), r (kBlock);
            for (int n = 0; n < 4; ++n)
                engine.noteOn (48 + n, 0.8f, patch);
            for (int b = 0; b < 40; ++b)
                engine.render (l.data(), r.data(), kBlock, patch, t);
            expect (engine.activeVoiceCount() <= 2, juce::String (engine.activeVoiceCount()) + " voices");
        }
    }
};

static LaneSoundTests laneSoundTests;

} // namespace
