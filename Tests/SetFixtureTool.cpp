// EXP-02: the tool modes of VibeForgeTests (see SetFixtures.h): make the frozen sets on main, render one, or compare a
// render of this build with another build's.
#include "SetFixtures.h"
#include "../Source/PluginProcessor.h"
#include "../Source/ai/PatchGenerator.h"
#include "../Source/ai/PromptParser.h"
#include "../Source/presets/PresetManager.h"
#include "../Source/render/Guards.h"
#include "../Source/render/OfflineRenderer.h"
#include <CoreFoundation/CoreFoundation.h>
#include <cstring>
#include <map>

using namespace vf;

namespace vftest::sets
{
namespace
{

void set (VibeForgeProcessor& p, P id, float real) { p.getParam (id)->setValueNotifyingHost (spec (id).normalise (real)); }

// ---- the sounds ---------------------------------------------------------------------------------------------------

// A factory sound exactly as ensureFactoryPresets makes it: the prompt's place in the list sets the seed.
GeneratedPatch factorySound (const juce::String& text)
{
    const auto& list = presets::factoryPrompts();
    uint32_t seed = 1000;
    for (const auto& [prompt, category] : list)
    {
        ++seed;
        if (prompt != text)
            continue;
        GenerateOptions options;
        options.seed = seed;
        options.check = [] (GeneratedPatch& sound, int index) { return index > 0 || ! guards::run (sound, 0, nullptr).reject(); };
        auto generated = generator::generate (prompt::parse (prompt, false), options);
        jassert (! generated.empty());
        auto g = generated.front();
        offline::matchLoudness (g.patch, g.role);
        guards::limitPeak (g, nullptr);
        return g;
    }
    jassertfalse;
    return {};
}

// The sound as a loaded preset leaves it: the stored parameters, the name in the header, what it is for Jam.
void loadSound (VibeForgeProcessor& proc, const GeneratedPatch& g, const juce::String& prompt)
{
    for (int i = 0; i < kNumParams; ++i)
        if (presets::isStoredParam ((P) i))
            set (proc, (P) i, g.patch.v[(size_t) i]);
    proc.currentPresetName = g.name;
    proc.getAi().noteSoundLoaded (g.name, g.name, g.role, prompt, g.genre);
}

vibe::LaneSound laneSound (const GeneratedPatch& g, float level, float pan)
{
    vibe::LaneSound l;
    l.own = true;
    l.patch = g.patch;
    l.name = g.name;
    l.role = roleInfo()[(size_t) g.role].key;
    l.level = level;
    l.pan = pan;
    return l;
}

// A short decaying tone with a click (synthesised: no third-party audio in the repo), 0.5 s at 44.1 kHz.
std::shared_ptr<SampleData> testSample()
{
    auto s = std::make_shared<SampleData>();
    s->sampleRate = 44100.0;
    s->name = "EXP-02 test tone";
    const int n = 22050;
    s->buffer.setSize (1, n);
    uint32_t lcg = 20261020u;
    for (int i = 0; i < n; ++i)
    {
        const double t = i / s->sampleRate, tau = juce::MathConstants<double>::twoPi * t;
        double x = (0.5 * std::sin (220.0 * tau) + 0.25 * std::sin (443.0 * tau) + 0.12 * std::sin (661.0 * tau)) * std::exp (-6.0 * t);
        if (t < 0.005)
        {
            lcg = lcg * 1664525u + 1013904223u;
            x += 0.3 * (1.0 - t / 0.005) * ((lcg >> 8) / 8388608.0 - 1.0);
        }
        s->buffer.setSample (0, i, (float) x);
    }
    return s;
}

// "Hot input" (EXP-10): the voices into Drive at least kHotGainDb louder than the default sound's (voiceLevelDb; the
// maker and the test check it).
void hotVoices (VibeForgeProcessor& proc)
{
    set (proc, P::ALevel, 1.0f);
    set (proc, P::AUnison, 7.0f);
    set (proc, P::BOn, 1.0f);
    set (proc, P::BLevel, 1.0f);
    set (proc, P::BUnison, 7.0f);
    set (proc, P::SubLevel, 1.0f);
    set (proc, P::AmpS, 1.0f);
    set (proc, P::AmpVel, 0.0f);
}

// ---- Live sets ----------------------------------------------------------------------------------------------------

// The plug-in's state in a Live set: the VST3 ProcessorState (hex), without the private trailer JUCE's VST3 wrapper adds
// (stripped exactly as its setStateInformation does), so it is what getStateInformation wrote.
bool liveState (const juce::File& als, juce::MemoryBlock& out, juce::String& error)
{
    juce::FileInputStream file (als);
    if (! file.openedOk())
    {
        error = "cannot read " + als.getFullPathName();
        return false;
    }
    juce::GZIPDecompressorInputStream gz (&file, false, juce::GZIPDecompressorInputStream::gzipFormat);
    const auto xml = juce::XmlDocument::parse (gz.readEntireStreamAsString());
    if (xml == nullptr)
    {
        error = als.getFileName() + " is not a Live set";
        return false;
    }
    std::vector<juce::MemoryBlock> found;
    std::function<void (const juce::XmlElement&)> walk = [&] (const juce::XmlElement& e)
    {
        if (e.hasTagName ("ProcessorState"))
        {
            juce::MemoryBlock b;
            b.loadFromHexString (e.getAllSubText());
            if (b.getSize() > 8 && std::memcmp (b.getData(), "VC2!", 4) == 0)
                found.push_back (b);
        }
        for (auto* c : e.getChildIterator())
            walk (*c);
    };
    walk (*xml);
    if (found.size() != 1)
    {
        error = als.getFileName() + ": " + juce::String ((int) found.size()) + " JUCE plug-in states (want 1)";
        return false;
    }
    const auto& b = found.front();
    const char* id = "JUCEPrivateData";
    const size_t idLen = std::strlen (id);
    size_t size = b.getSize();
    const auto* bytes = static_cast<const char*> (b.getData());
    if (size >= idLen + 2 * sizeof (uint64_t) && std::memcmp (bytes + size - idLen, id, idLen) == 0)
    {
        uint64_t priv = 0;
        std::memcpy (&priv, bytes + size - idLen - sizeof (uint64_t), sizeof (uint64_t));
        if (priv + idLen + 2 * sizeof (uint64_t) > size)
        {
            error = als.getFileName() + ": bad JUCE private data size";
            return false;
        }
        size -= priv + idLen + 2 * sizeof (uint64_t);
    }
    out.replaceAll (bytes, size);
    return true;
}

// ---- AU ClassInfo -------------------------------------------------------------------------------------------------

// What JUCE's AU wrapper saves for Logic (AUBase::SaveState's keys plus jucePluginState), as an XML property list.
bool writeAuPreset (const juce::MemoryBlock& state, const juce::File& file)
{
    auto* dict = CFDictionaryCreateMutable (kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    auto addNumber = [dict] (const char* key, SInt32 v)
    {
        auto* k = CFStringCreateWithCString (kCFAllocatorDefault, key, kCFStringEncodingUTF8);
        auto* n = CFNumberCreate (kCFAllocatorDefault, kCFNumberSInt32Type, &v);
        CFDictionarySetValue (dict, k, n);
        CFRelease (n);
        CFRelease (k);
    };
    auto addValue = [dict] (const char* key, CFTypeRef v)
    {
        auto* k = CFStringCreateWithCString (kCFAllocatorDefault, key, kCFStringEncodingUTF8);
        CFDictionarySetValue (dict, k, v);
        CFRelease (v);
        CFRelease (k);
    };
    const auto fourCC = [] (const char* s) { return (SInt32) (((uint32_t) s[0] << 24) | ((uint32_t) s[1] << 16) | ((uint32_t) s[2] << 8) | (uint32_t) s[3]); };
    addNumber ("version", 0);
    addNumber ("type", fourCC ("aumu"));
    addNumber ("subtype", fourCC ("Vfg1"));
    addNumber ("manufacturer", fourCC ("Vbfg"));
    addValue ("data", CFDataCreate (kCFAllocatorDefault, nullptr, 0));
    addValue ("name", CFStringCreateWithCString (kCFAllocatorDefault, "Untitled", kCFStringEncodingUTF8));
    addValue ("jucePluginState", CFDataCreate (kCFAllocatorDefault, (const UInt8*) state.getData(), (CFIndex) state.getSize()));
    auto* data = CFPropertyListCreateData (kCFAllocatorDefault, dict, kCFPropertyListXMLFormat_v1_0, 0, nullptr);
    CFRelease (dict);
    if (data == nullptr)
        return false;
    const bool ok = file.replaceWithData (CFDataGetBytePtr (data), (size_t) CFDataGetLength (data));
    CFRelease (data);
    return ok;
}

// ---- --make-sets ----------------------------------------------------------------------------------------------------

struct Made
{
    juce::String name;                          // the state's file name without extension
    juce::MemoryBlock state;
    Clip clip = Clip::Chord;
    std::vector<RenderSpec> extra;              // renders besides 48 kHz / 512 / realtime
    juce::String note;                          // printed with the table
};

juce::MemoryBlock saveState (VibeForgeProcessor& proc)
{
    proc.tickForTests();                        // the strings getStateInformation saves (the timer snapshots them)
    juce::MemoryBlock mb;
    proc.getStateInformation (mb);
    return mb;
}

std::vector<RenderSpec> otherRates() { return { { 44100.0, 512, Clip::Chord }, { 96000.0, 512, Clip::Chord } }; }
// Offline at 96 kHz: below 88.2 kHz Standard already runs the analog-prototype filters at 4x, as HQ Offline does, so a
// 48 kHz bounce renders like playback; at 96 kHz HQ Offline doubles the oversampling of sets saved with it on.
RenderSpec offline() { return { 96000.0, 512, Clip::Chord, true, false }; }
RenderSpec restoredWhilePlaying() { return { 48000.0, 512, Clip::Chord, false, true }; }

// --references-only: the states stay as frozen (read from the folder); only references.json is written again.
int makeSets (bool force, bool referencesOnly, const juce::String& madeBy)
{
    const auto dir = folder();
    dir.createDirectory();
    std::vector<Made> made;
    auto fresh = [] { return std::make_unique<VibeForgeProcessor>(); };

    {
        auto p = fresh();
        auto extra = otherRates();
        extra.push_back ({ 48000.0, 333, Clip::Chord });          // a host block that is not a multiple of 64
        extra.push_back (offline());
        made.push_back ({ "00_defaults", saveState (*p), Clip::Chord, extra, {} });
    }

    // Factory sounds on every engine version (SQ-06 mono bass / bass-free FX, SQ-04 ladder, A2 analog life).
    struct FactoryPick { const char* key; const char* prompt; };
    const FactoryPick picks[] { { "bass", "dark rolling techno bass" }, { "acid", "acid techno 303 line" },
                                { "pad", "uplifting trance supersaw pad" } };
    std::map<juce::String, GeneratedPatch> sounds;
    for (const auto& pick : picks)
        sounds[pick.key] = factorySound (pick.prompt);
    sounds["pluck"] = factorySound ("trance pluck with delay");
    for (int k = 0; k < 3; ++k)
        for (int engine = 1; engine <= 5; ++engine)
        {
            auto p = fresh();
            loadSound (*p, sounds[picks[k].key], picks[k].prompt);
            set (*p, P::EngineVersion, (float) engine);
            std::vector<RenderSpec> extra;
            if (k == 2 && engine == 5)
            {
                extra = otherRates();
                extra.push_back (offline());
                extra.push_back (restoredWhilePlaying());
            }
            made.push_back ({ juce::String::formatted ("1%d_factory_%s_e%d", k, picks[k].key, engine), saveState (*p), Clip::Chord,
                              extra, sounds[picks[k].key].name });
        }

    // Vibe (SEQ-1 / SEQ-2): every lane and the drums on the chord track, Bass and Arp on their own sounds, Bass and the
    // drum lane locked, Bass also to MIDI out. Then the same with a solo and the keys on the Bass lane.
    auto vibeSet = [&] (bool soloKeys)
    {
        auto p = fresh();
        set (*p, P::VibeOn, 1.0f);
        set (*p, P::PatOn, 1.0f);
        set (*p, P::PatSource, 1.0f);
        set (*p, P::MidiOut, 1.0f);
        set (*p, P::RevOn, 1.0f);
        auto s = p->getSequencer();
        for (auto& ls : s.settings) ls.enabled = true;
        s.settings[1].output = vibe::LaneOutput::Both;
        s.drums = vibe::makeDrumStyle (2, s.drums);
        s.drums.enabled = true;
        s.locked[1] = true;
        s.locked[(size_t) vibe::kLanes] = true;
        p->setSequencer (s, true);
        p->setLaneSound (1, laneSound (sounds["bass"], 0.8f, -0.3f));
        p->setLaneSound (2, laneSound (sounds["pluck"], 0.7f, 0.4f));
        if (soloKeys)
        {
            p->setLaneSolo (2, true);
            p->setLaneSolo (vibe::kDrumsLane, true);
            p->setKeysLane (1);
        }
        return saveState (*p);
    };
    {
        auto extra = otherRates();
        extra.push_back (offline());
        extra.push_back (restoredWhilePlaying());
        made.push_back ({ "20_vibe_lanes", vibeSet (false), Clip::Chord, extra, {} });
    }
    made.push_back ({ "21_vibe_solo_keys", vibeSet (true), Clip::Chord, { restoredWhilePlaying() }, {} });

    {
        auto p = fresh();
        p->getSamples().adopt (testSample());
        set (*p, P::SmpLevel, 0.8f);
        made.push_back ({ "30_sample_layer", saveState (*p), Clip::Chord, { restoredWhilePlaying() }, {} });
    }
    {
        auto p = fresh();
        set (*p, P::MpeOn, 1.0f);
        made.push_back ({ "40_mpe", saveState (*p), Clip::Mpe, {}, {} });
    }

    // Drive: each type at 0.3 and 0.8, and hot (drive 1.0 with louder voices, EXP-10).
    const char* types[] { "tube", "fold", "crush", "hard", "tape", "transformer" };
    for (int t = 0; t < 6; ++t)
        for (int level = 0; level < 3; ++level)
        {
            auto p = fresh();
            set (*p, P::DrvOn, 1.0f);
            set (*p, P::DrvType, (float) t);
            set (*p, P::DrvAmt, level == 0 ? 0.3f : level == 1 ? 0.8f : 1.0f);
            if (level == 2)
                hotVoices (*p);
            const auto amount = level == 0 ? juce::String ("0.3") : level == 1 ? juce::String ("0.8") : juce::String ("hot");
            auto extra = t == 5 && level == 1 ? otherRates() : std::vector<RenderSpec> {};
            made.push_back ({ juce::String::formatted ("5%d_drive_%s_", t, types[t]) + amount, saveState (*p), Clip::Chord, extra, {} });
        }

    // The maintainer's Live E2E sets (the audit's 90_live_e2e / 90_live_lanes), read only.
    const auto project = juce::File::getSpecialLocation (juce::File::userMusicDirectory)
                             .getChildFile ("VibeForge").getChildFile ("VibeForge E2E Test Project");
    for (const auto& [name, file] : { std::pair<const char*, const char*> { "90_live_e2e", "VibeForge E2E Test.als" },
                                      std::pair<const char*, const char*> { "91_live_lanes", "VibeForge Lanes Test.als" } })
    {
        juce::MemoryBlock state;
        juce::String error;
        if (! liveState (project.getChildFile (file), state, error))
        {
            std::printf ("Live set skipped: %s\n", error.toRawUTF8());
            continue;
        }
        made.push_back ({ name, state, Clip::Chord,
                          juce::String (name) == "91_live_lanes" ? std::vector<RenderSpec> { restoredWhilePlaying(), offline() } : std::vector<RenderSpec> {},
                          file });
    }

    if (referencesOnly)
    {
        // The frozen states, as they are in the folder (how many the maker still makes byte for byte: reproducibility).
        int same = 0;
        for (auto& m : made)
        {
            juce::MemoryBlock frozen;
            if (! dir.getChildFile (m.name + ".state").loadFileAsData (frozen))
            {
                std::printf ("%s.state is missing: --references-only needs every frozen state\n", m.name.toRawUTF8());
                return 1;
            }
            same += frozen == m.state ? 1 : 0;
            m.state = frozen;
        }
        std::printf ("%d of %d frozen states are what the maker makes today, byte for byte\n", same, (int) made.size());
    }

    // Jam replans on a wall-clock timer after a restore: a set with it on would not render the same twice.
    for (const auto& m : made)
        if (const auto xml = juce::AudioProcessor::getXmlFromBinary (m.state.getData(), (int) m.state.getSize()))
            for (const auto* e : xml->getChildWithTagNameIterator ("PARAM"))
                if (e->getStringAttribute ("id") == spec (P::VibeJam).id && e->getDoubleAttribute ("value") >= 0.5)
                {
                    std::printf ("%s has Jam on: not a fixture\n", m.name.toRawUTF8());
                    return 1;
                }

    // Render, keep only states that play (peak above kSilenceDb, every sample finite).
    References refs;
    refs.madeBy = madeBy;
    std::vector<const Made*> kept;
    auto print = [] (const Reference& r, size_t bytes, const juce::String& note)
    {
        std::printf ("%-46s peak %7.2f dBFS  rms %7.2f dBFS  midi %4d  latency %d  %s  %6d bytes  %s\n", r.name.toRawUTF8(), r.peakDb,
                     r.rmsDb, r.midiEvents, r.latency, r.hash.toRawUTF8(), (int) bytes, note.toRawUTF8());
    };
    for (const auto& m : made)
    {
        std::vector<RenderSpec> specs { { 48000.0, 512, m.clip } };
        specs.insert (specs.end(), m.extra.begin(), m.extra.end());
        bool keep = true;
        std::vector<Reference> mine;
        for (const auto& s : specs)
        {
            const auto r = render (m.state, s);
            const auto name = renderName (m.name, s);
            if (r.peakDb() <= kSilenceDb || r.nonFinite > 0)
            {
                std::printf ("DROPPED %-34s peak %.1f dBFS, %d non-finite samples\n", name.toRawUTF8(), r.peakDb(), r.nonFinite);
                keep = false;
                break;
            }
            mine.push_back (referenceFor (name, m.name + ".state", s, r));
        }
        if (! keep)
            continue;
        kept.push_back (&m);
        for (auto& r : mine)
        {
            print (r, m.state.getSize(), m.note);
            refs.renders.push_back (r);
        }
    }

    // Bit for bit again, in reverse order (no state may depend on what rendered before it).
    for (auto it = refs.renders.rbegin(); it != refs.renders.rend(); ++it)
    {
        const auto stateName = it->state.upToLastOccurrenceOf (".", false, false);
        const auto m = std::find_if (made.begin(), made.end(), [&] (const Made& x) { return x.name == stateName; });
        if (m == made.end() || hashString (render (m->state, it->spec).hash) != it->hash)
        {
            std::printf ("NOT DETERMINISTIC: %s\n", it->name.toRawUTF8());
            return 1;
        }
    }

    // The voices of the hot states into Drive, against the defaults'.
    {
        const auto plain = std::find_if (made.begin(), made.end(), [] (const Made& x) { return x.name == "00_defaults"; });
        const auto hot = std::find_if (made.begin(), made.end(), [] (const Made& x) { return x.name == "50_drive_tube_hot"; });
        const double gain = voiceLevelDb (hot->state) - voiceLevelDb (plain->state);
        std::printf ("hot input: the voices %.1f dB RMS louder into Drive than the defaults'\n", gain);
        if (gain < kHotGainDb)
            return 1;
    }

    // Write: the states (never over existing ones unless --force: they are frozen) and the AU ClassInfo of the Vibe set.
    const auto auFile = dir.getChildFile ("92_au_vibe_lanes.aupreset");
    if (! referencesOnly)
        for (const auto* m : kept)
        {
            const auto file = dir.getChildFile (m->name + ".state");
            if (file.existsAsFile() && ! force)
            {
                std::printf ("%s exists (frozen): --force to replace it\n", file.getFileName().toRawUTF8());
                return 1;
            }
            file.replaceWithData (m->state.getData(), m->state.getSize());
            if (m->name == "20_vibe_lanes" && ! writeAuPreset (m->state, auFile))
                return 1;
        }
    {
        // The AU ClassInfo (Logic), restored from the file as the AU wrapper would.
        juce::MemoryBlock state;
        juce::String error;
        if (! loadState (auFile, state, error))
        {
            std::printf ("%s\n", error.toRawUTF8());
            return 1;
        }
        const RenderSpec s;
        const auto au = referenceFor (renderName ("92_au_vibe_lanes", s), auFile.getFileName(), s, render (state, s));
        print (au, (size_t) auFile.getSize(), "AU ClassInfo");
        refs.renders.push_back (au);
    }

    // The round trip: what each state saves again after a restore (twice: it must repeat), and how that plays.
    std::vector<juce::String> stateFiles;
    for (const auto* m : kept)
        stateFiles.push_back (m->name + ".state");
    stateFiles.push_back (auFile.getFileName());
    for (const auto& f : stateFiles)
    {
        juce::MemoryBlock state;
        juce::String error;
        if (! loadState (dir.getChildFile (f), state, error))
        {
            std::printf ("%s\n", error.toRawUTF8());
            return 1;
        }
        const auto a = resave (state), b = resave (state);
        const auto first = std::find_if (refs.renders.begin(), refs.renders.end(), [&] (const Reference& r) { return r.state == f; });
        if (a.digest != b.digest || first == refs.renders.end())
        {
            std::printf ("NOT DETERMINISTIC: the re-save of %s\n", f.toRawUTF8());
            return 1;
        }
        const auto again = hashString (render (a.state, first->spec).hash);
        if (again != first->hash)
            std::printf ("%s saved again renders %s differently from the set (main's behaviour, frozen as it is)\n",
                         f.toRawUTF8(), first->name.toRawUTF8());
        refs.states.push_back ({ f, a.digest, again });
    }

    juce::String error;
    if (! writeReferences (refs, error))
    {
        std::printf ("%s\n", error.toRawUTF8());
        return 1;
    }
    if (! knownDifferencesFile().existsAsFile())
        knownDifferencesFile().replaceWithText ("{\n  \"differences\": []\n}\n", false, false, "\n");
    std::printf ("%d states, %d renders -> %s\nfixtures digest %s (kFrozenDigest in SetFixtureTests.cpp)\n", (int) stateFiles.size(),
                 (int) refs.renders.size(), dir.getFullPathName().toRawUTF8(), fixturesDigest (refs).toRawUTF8());
    return 0;
}

// ---- --render-set / --diff-set ----------------------------------------------------------------------------------------

struct Target
{
    juce::String name;
    juce::File state;
    RenderSpec spec;
};

// A render name from references.json, or a state file (relative to the fixtures folder or the working directory).
bool resolve (const juce::String& what, Target& t, juce::String& error)
{
    References refs;
    juce::String ignored;
    readReferences (refs, ignored);
    for (const auto& r : refs.renders)
        if (r.name == what)
        {
            t = { r.name, folder().getChildFile (r.state), r.spec };
            return true;
        }
    juce::File f = folder().getChildFile (what);
    if (! f.existsAsFile())
        f = juce::File::getCurrentWorkingDirectory().getChildFile (what);
    if (! f.existsAsFile())
    {
        error = "no render or state called " + what;
        return false;
    }
    t = { f.getFileNameWithoutExtension(), f, {} };
    return true;
}

bool parseFlags (const juce::StringArray& args, int from, RenderSpec& spec, juce::String& error)
{
    for (int i = from; i < args.size(); i += 2)
    {
        const auto flag = args[i], value = args[i + 1];
        if (flag == "--offline" || flag == "--restore-playing")
        {
            (flag == "--offline" ? spec.offline : spec.restoreWhilePlaying) = true;
            --i;                                        // no value
            continue;
        }
        if (value.isEmpty()) { error = flag + " needs a value"; return false; }
        if (flag == "--rate") spec.rate = value.getDoubleValue();
        else if (flag == "--block") spec.block = value.getIntValue();
        else if (flag == "--clip") { if (! clipFromName (value, spec.clip)) { error = "unknown clip " + value; return false; } }
        else { error = "unknown flag " + flag; return false; }
    }
    if (spec.rate < 8000.0 || spec.block < 1) { error = "bad rate or block"; return false; }
    return true;
}

juce::StringArray specArgs (const RenderSpec& s)
{
    juce::StringArray a { "--rate", juce::String (s.rate, 1), "--block", juce::String (s.block), "--clip", clipName (s.clip) };
    if (s.offline) a.add ("--offline");
    if (s.restoreWhilePlaying) a.add ("--restore-playing");
    return a;
}

bool renderTarget (const Target& t, Rendered& r, juce::String& error)
{
    juce::MemoryBlock state;
    if (! loadState (t.state, state, error))
        return false;
    r = render (state, t.spec);
    return true;
}

// Raw float32, interleaved stereo; MIDI out as text lines ("sample b0 b1 ...") next to it.
bool writeRender (const Rendered& r, const juce::File& out)
{
    juce::MemoryBlock data (sizeof (float) * 2 * (size_t) r.audio.getNumSamples());
    auto* f = static_cast<float*> (data.getData());
    for (int i = 0; i < r.audio.getNumSamples(); ++i)
        for (int ch = 0; ch < 2; ++ch)
            *f++ = r.audio.getSample (ch, i);
    juce::String midi;
    for (const auto& m : r.midi)
    {
        midi << m.sample;
        for (auto b : m.bytes) midi << " " << (int) b;
        midi << "\n";
    }
    return out.replaceWithData (data.getData(), data.getSize())
        && out.withFileExtension ("midi.txt").replaceWithText (midi, false, false, "\n");     // as written (JUCE's default is CRLF)
}

int renderSet (const juce::StringArray& args)
{
    Target t;
    juce::String error;
    if (args.size() < 3 || ! resolve (args[1], t, error) || ! parseFlags (args, 3, t.spec, error))
    {
        std::printf ("usage: --render-set <state | render name> <out.f32> [--rate R] [--block B] [--clip chord|mpe] [--offline]"
                     " [--restore-playing]  %s\n", error.toRawUTF8());
        return 2;
    }
    Rendered r;
    if (! renderTarget (t, r, error) || ! writeRender (r, juce::File::getCurrentWorkingDirectory().getChildFile (args[2])))
    {
        std::printf ("%s\n", error.isEmpty() ? "cannot write the render" : error.toRawUTF8());
        return 1;
    }
    std::printf ("%s  hash %s  peak %.2f dBFS  rms %.2f dBFS  midi %d  latency %d  non-finite %d\n", t.name.toRawUTF8(),
                 hashString (r.hash).toRawUTF8(), r.peakDb(), r.rmsDb(), (int) r.midi.size(), r.latency, r.nonFinite);
    return 0;
}

// Restores a state, saves it again and writes that blob (to see what a round trip changed).
int resaveSet (const juce::StringArray& args)
{
    Target t;
    juce::String error;
    juce::MemoryBlock state;
    if (args.size() != 3 || ! resolve (args[1], t, error) || ! loadState (t.state, state, error))
    {
        std::printf ("usage: --resave-set <state | render name> <out.state>  %s\n", error.toRawUTF8());
        return 2;
    }
    const auto again = resave (state);
    if (! juce::File::getCurrentWorkingDirectory().getChildFile (args[2]).replaceWithData (again.state.getData(), again.state.getSize()))
        return 1;
    std::printf ("%s  re-save digest %s  %d bytes\n", t.state.getFileName().toRawUTF8(), again.digest.toRawUTF8(), (int) again.state.getSize());
    return 0;
}

// Renders `t` here and with the other build, then compares. Returns 0 identical, 1 different, 2 failed.
int diffOne (const Target& t, const juce::File& other)
{
    Rendered here;
    juce::String error;
    if (! renderTarget (t, here, error))
    {
        std::printf ("%-46s %s\n", t.name.toRawUTF8(), error.toRawUTF8());
        return 2;
    }
    const auto tmp = juce::File::createTempFile ("f32");
    juce::ChildProcess child;
    auto cmd = juce::StringArray { other.getFullPathName(), "--render-set", t.state.getFullPathName(), tmp.getFullPathName() };
    cmd.addArray (specArgs (t.spec));
    if (! child.start (cmd))
    {
        std::printf ("cannot start %s\n", other.getFullPathName().toRawUTF8());
        return 2;
    }
    const auto log = child.readAllProcessOutput();
    child.waitForProcessToFinish (600000);
    juce::MemoryBlock data;
    const int n = here.audio.getNumSamples();
    if (child.getExitCode() != 0 || ! tmp.loadFileAsData (data) || data.getSize() != sizeof (float) * 2 * (size_t) n)
    {
        std::printf ("%-46s the other build failed: %s\n", t.name.toRawUTF8(), log.trim().toRawUTF8());
        tmp.deleteFile();
        tmp.withFileExtension ("midi.txt").deleteFile();
        return 2;
    }
    const auto otherMidi = tmp.withFileExtension ("midi.txt").loadFileAsString();
    tmp.deleteFile();
    tmp.withFileExtension ("midi.txt").deleteFile();

    const auto* there = static_cast<const float*> (data.getData());
    float maxDiff = 0.0f;
    int first = -1, firstCh = 0, differing = 0;
    for (int i = 0; i < n; ++i)
        for (int ch = 0; ch < 2; ++ch)
        {
            const float a = here.audio.getSample (ch, i), b = there[2 * i + ch];
            if (std::memcmp (&a, &b, sizeof (float)) != 0)
            {
                ++differing;
                if (first < 0) { first = i; firstCh = ch; }
                // A NaN or Inf on either side is the largest difference there is.
                maxDiff = std::isfinite (a) && std::isfinite (b) ? std::max (maxDiff, std::abs (a - b)) : std::numeric_limits<float>::infinity();
            }
        }
    juce::String hereMidi;
    for (const auto& m : here.midi)
    {
        hereMidi << m.sample;
        for (auto b : m.bytes) hereMidi << " " << (int) b;
        hereMidi << "\n";
    }
    const bool midiSame = hereMidi == otherMidi;
    if (first < 0 && midiSame)
    {
        std::printf ("%-46s %7d frames  peak %.3f  max|diff|  -inf dBFS  BIT-IDENTICAL\n", t.name.toRawUTF8(), n, here.peak);
        return 0;
    }
    const auto diffDb = ! std::isfinite (maxDiff) ? juce::String ("+inf") : maxDiff > 0.0f ? juce::String (20.0 * std::log10 ((double) maxDiff), 1)
                                                                                           : juce::String ("-inf");
    std::printf ("%-46s %7d frames  peak %.3f  max|diff| %6s dBFS  DIFFERS", t.name.toRawUTF8(), n, here.peak, diffDb.toRawUTF8());
    if (first >= 0)
        std::printf (" from sample %d (%.4f s, %s), %d of %d samples", first, first / t.spec.rate, firstCh == 0 ? "L" : "R",
                     differing, 2 * n);
    if (! midiSame)
        std::printf ("; MIDI out differs");
    std::printf ("\n");
    return 1;
}

int diffSet (const juce::StringArray& args)
{
    juce::String error;
    const juce::File other = args.size() >= 3 ? juce::File::getCurrentWorkingDirectory().getChildFile (args[2]) : juce::File();
    if (args.size() < 3 || ! other.existsAsFile())
    {
        std::printf ("usage: --diff-set <state | render name | all> <other VibeForgeTests> [--rate R] [--block B] [--clip C]"
                     " [--offline] [--restore-playing]\n");
        return 2;
    }
    std::vector<Target> targets;
    if (args[1] == "all")
    {
        References refs;
        if (args.size() > 3 || ! readReferences (refs, error))
        {
            std::printf ("%s\n", args.size() > 3 ? "--diff-set all takes no flags (each reference has its own)" : error.toRawUTF8());
            return 2;
        }
        for (const auto& r : refs.renders)
            targets.push_back ({ r.name, folder().getChildFile (r.state), r.spec });
    }
    else
    {
        Target t;
        if (! resolve (args[1], t, error) || ! parseFlags (args, 3, t.spec, error))
        {
            std::printf ("%s\n", error.toRawUTF8());
            return 2;
        }
        targets.push_back (t);
    }
    int worst = 0, differ = 0;
    for (const auto& t : targets)
    {
        const int r = diffOne (t, other);
        differ += r == 1 ? 1 : 0;
        worst = std::max (worst, r);
    }
    std::printf ("%d of %d renders differ\n", differ, (int) targets.size());
    return worst;
}

} // namespace

int runTool (int argc, char** argv)
{
    juce::StringArray args;
    for (int i = 1; i < argc; ++i)
        args.add (juce::String::fromUTF8 (argv[i]));
    if (args.isEmpty())
        return -1;
    if (args[0] == "--make-sets")
        return makeSets (args.contains ("--force"), args.contains ("--references-only"),
                         args.indexOf ("--made-by") >= 0 ? args[args.indexOf ("--made-by") + 1] : juce::String ("main"));
    if (args[0] == "--render-set")
        return renderSet (args);
    if (args[0] == "--diff-set")
        return diffSet (args);
    if (args[0] == "--resave-set")
        return resaveSet (args);
    return -1;
}

} // namespace vftest::sets
