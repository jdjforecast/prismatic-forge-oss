// EXP-02: restoring and rendering the frozen sets (see SetFixtures.h).
#include "SetFixtures.h"
#include "../Source/PluginProcessor.h"
#include <CoreFoundation/CoreFoundation.h>
#include <algorithm>
#include <cmath>
#include <set>

namespace vftest::sets
{
namespace
{

struct Head final : juce::AudioPlayHead
{
    double ppq = 0.0;
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setIsPlaying (true);
        info.setBpm (kBpm);
        info.setPpqPosition (ppq);
        info.setTimeSignature (TimeSignature { 4, 4 });
        return info;
    }
};

struct ClipEvent
{
    int sample = 0;
    juce::MidiMessage message;
};

// Chord: the audit's clip (a 4-note chord, a short note over it, a held bass, a high note). MPE: three fingers on member
// channels with their own bend, pressure and CC 74, a master-channel bend over them, then one more finger bending down.
std::vector<ClipEvent> clipEvents (Clip clip, double rate)
{
    std::vector<ClipEvent> out;
    auto add = [&out, rate] (double at, const juce::MidiMessage& m) { out.push_back ({ (int) std::llround (at * rate), m }); };
    const auto on = [] (int ch, int note, int vel) { return juce::MidiMessage::noteOn (ch, note, (juce::uint8) vel); };
    if (clip == Clip::Chord)
    {
        for (int n : { 36, 48, 55, 60 }) add (0.0, on (1, n, 100));
        add (0.5, on (1, 64, 100));
        add (1.0, juce::MidiMessage::noteOff (1, 64));
        add (1.2, on (1, 67, 100));
        add (1.6, juce::MidiMessage::noteOff (1, 67));
        for (int n : { 48, 55, 60 }) add (2.0, juce::MidiMessage::noteOff (1, n));
        add (2.5, on (1, 72, 100));
        add (3.5, juce::MidiMessage::noteOff (1, 72));
        add (4.0, juce::MidiMessage::noteOff (1, 36));
    }
    else
    {
        add (0.0, on (2, 48, 100));
        add (0.0, on (3, 55, 90));
        add (0.5, on (4, 60, 110));
        for (int i = 0; i <= 20; ++i)
        {
            const double t = 1.0 + 0.05 * i, u = i / 20.0;
            add (t, juce::MidiMessage::pitchWheel (3, 8192 + (int) std::lround (1195.0 * u)));     // +7 st at 48 st range
            add (t, juce::MidiMessage::channelPressureChange (2, (int) std::lround (127.0 * u)));
            add (t, juce::MidiMessage::controllerEvent (4, 74, 64 + (int) std::lround (63.0 * u)));
        }
        add (2.5, juce::MidiMessage::pitchWheel (1, 12288));                                        // master: +1 st
        add (3.0, juce::MidiMessage::pitchWheel (1, 8192));
        for (int ch : { 2, 3, 4 }) add (3.5, juce::MidiMessage::noteOff (ch, ch == 2 ? 48 : ch == 3 ? 55 : 60));
        add (4.0, on (5, 72, 100));
        for (int i = 0; i <= 16; ++i)
            add (4.0 + 0.05 * i, juce::MidiMessage::pitchWheel (5, 8192 - (int) std::lround (683.0 * i / 16.0)));   // -4 st
        add (5.0, juce::MidiMessage::noteOff (5, 72));
    }
    std::stable_sort (out.begin(), out.end(), [] (const ClipEvent& a, const ClipEvent& b) { return a.sample < b.sample; });
    return out;
}

float toDb (double x) noexcept { return (float) (20.0 * std::log10 (std::max (x, 1.0e-12))); }

struct Fnv
{
    uint64_t h = 1469598103934665603ull;
    void add (const void* data, size_t bytes) noexcept
    {
        const auto* b = static_cast<const uint8_t*> (data);
        for (size_t i = 0; i < bytes; ++i)
            h = (h ^ b[i]) * 1099511628211ull;
    }
    void add (const juce::String& s) { add (s.toRawUTF8(), s.getNumBytesAsUTF8() + 1); }
};

void restore (VibeForgeProcessor& proc, const juce::MemoryBlock& state)
{
    proc.setStateInformation (state.getData(), (int) state.getSize());
    proc.tickForTests();                         // the host's message loop: the restore's message-thread work is done
}

} // namespace

float Rendered::peakDb() const noexcept { return toDb (peak); }
float Rendered::rmsDb() const noexcept { return toDb (rms); }

juce::File folder() { return juce::File (VIBEFORGE_FIXTURES_DIR).getChildFile ("sets"); }
juce::File referencesFile() { return folder().getChildFile ("references.json"); }
juce::File knownDifferencesFile() { return folder().getChildFile ("known_differences.json"); }

juce::String clipName (Clip c) { return c == Clip::Mpe ? "mpe" : "chord"; }

bool clipFromName (const juce::String& name, Clip& c)
{
    if (name == "chord") { c = Clip::Chord; return true; }
    if (name == "mpe")   { c = Clip::Mpe;   return true; }
    return false;
}

juce::String rateName (double rate)
{
    const double k = rate / 1000.0;
    return (std::abs (k - std::round (k)) < 1.0e-9 ? juce::String ((int) std::round (k)) : juce::String (k, 1)) + "k";
}

juce::String renderName (const juce::String& stateName, const RenderSpec& s)
{
    auto n = stateName + "@" + rateName (s.rate);
    if (s.block != 512) n << "/b" << s.block;
    if (s.clip != Clip::Chord) n << "/" << clipName (s.clip);
    if (s.offline) n << "/offline";
    if (s.restoreWhilePlaying) n << "/restore-playing";
    return n;
}

juce::String hashString (uint64_t h) { return juce::String::toHexString ((juce::int64) h).paddedLeft ('0', 16); }

bool loadState (const juce::File& file, juce::MemoryBlock& out, juce::String& error)
{
    juce::MemoryBlock data;
    if (! file.loadFileAsData (data))
    {
        error = "cannot read " + file.getFullPathName();
        return false;
    }
    if (! file.hasFileExtension ("aupreset"))
    {
        out = std::move (data);
        return true;
    }

    // An AU ClassInfo, as Logic stores it: the AU must be ours (type, subtype, manufacturer, as AUBase::RestoreState checks)
    // and JUCE's AU wrapper restores the plug-in from its jucePluginState data.
    auto* cfData = CFDataCreate (kCFAllocatorDefault, (const UInt8*) data.getData(), (CFIndex) data.getSize());
    auto* plist = CFPropertyListCreateWithData (kCFAllocatorDefault, cfData, kCFPropertyListImmutable, nullptr, nullptr);
    CFRelease (cfData);
    if (plist == nullptr || CFGetTypeID (plist) != CFDictionaryGetTypeID())
    {
        if (plist != nullptr) CFRelease (plist);
        error = file.getFileName() + " is not a property list dictionary";
        return false;
    }
    const auto dict = (CFDictionaryRef) plist;
    auto number = [dict] (const char* key)
    {
        auto* k = CFStringCreateWithCString (kCFAllocatorDefault, key, kCFStringEncodingUTF8);
        SInt32 v = 0;
        if (auto* n = (CFNumberRef) CFDictionaryGetValue (dict, k); n != nullptr && CFGetTypeID (n) == CFNumberGetTypeID())
            CFNumberGetValue (n, kCFNumberSInt32Type, &v);
        CFRelease (k);
        return v;
    };
    const auto fourCC = [] (const char* s) { return (SInt32) (((uint32_t) s[0] << 24) | ((uint32_t) s[1] << 16) | ((uint32_t) s[2] << 8) | (uint32_t) s[3]); };
    bool ok = number ("type") == fourCC ("aumu") && number ("subtype") == fourCC ("Vfg1") && number ("manufacturer") == fourCC ("Vbfg");
    if (! ok)
        error = file.getFileName() + " is not a Prismatic Forge AU ClassInfo";
    else
    {
        auto* key = CFStringCreateWithCString (kCFAllocatorDefault, "jucePluginState", kCFStringEncodingUTF8);
        auto* state = (CFDataRef) CFDictionaryGetValue (dict, key);
        CFRelease (key);
        ok = state != nullptr && CFGetTypeID (state) == CFDataGetTypeID() && CFDataGetLength (state) > 0;
        if (ok)
            out.replaceAll (CFDataGetBytePtr (state), (size_t) CFDataGetLength (state));
        else
            error = file.getFileName() + " has no jucePluginState";
    }
    CFRelease (plist);
    return ok;
}

Rendered render (const juce::MemoryBlock& state, const RenderSpec& spec)
{
    // On the heap: the processor is too big for a sanitizer build's stack.
    auto proc = std::make_unique<VibeForgeProcessor>();
    proc->setNonRealtime (spec.offline);
    // As a host opening a set: the state, the message loop, then prepare and play. Restored while playing: the default
    // instance plays first and the state arrives between two blocks.
    if (! spec.restoreWhilePlaying)
        restore (*proc, state);
    proc->setPlayConfigDetails (0, 2, spec.rate, spec.block);
    proc->prepareToPlay (spec.rate, spec.block);
    Head head;
    proc->setPlayHead (&head);
    const double samplesPerBeat = spec.rate * 60.0 / kBpm;

    juce::AudioBuffer<float> buffer (2, spec.block);
    juce::MidiBuffer midi;
    midi.ensureSize (8192);
    const int preRoll = spec.restoreWhilePlaying ? (int) std::llround (kPreRollSeconds * spec.rate) : 0;
    for (int pos = 0; pos < preRoll; pos += spec.block)
    {
        const int n = std::min (spec.block, preRoll - pos);
        buffer.setSize (2, n, false, false, true);
        buffer.clear();
        midi.clear();
        head.ppq = pos / samplesPerBeat;
        proc->processBlock (buffer, midi);
    }
    if (spec.restoreWhilePlaying)
        restore (*proc, state);

    const int total = (int) std::llround (kSeconds * spec.rate);
    Rendered r;
    r.audio.setSize (2, total);
    r.audio.clear();
    const auto events = clipEvents (spec.clip, spec.rate);
    size_t next = 0;
    for (int pos = 0; pos < total; pos += spec.block)
    {
        const int n = std::min (spec.block, total - pos);
        buffer.setSize (2, n, false, false, true);
        buffer.clear();
        midi.clear();
        for (; next < events.size() && events[next].sample < pos + n; ++next)
            midi.addEvent (events[next].message, events[next].sample - pos);
        head.ppq = (preRoll + pos) / samplesPerBeat;
        proc->processBlock (buffer, midi);
        for (int ch = 0; ch < 2; ++ch)
            r.audio.copyFrom (ch, pos, buffer, ch, 0, n);
        for (const auto meta : midi)
            r.midi.push_back ({ pos + meta.samplePosition, std::vector<uint8_t> (meta.data, meta.data + meta.numBytes) });
    }
    r.latency = proc->getLatencySamples();
    proc->setPlayHead (nullptr);
    proc->releaseResources();

    Fnv h;
    double sum = 0.0;
    for (int ch = 0; ch < 2; ++ch)
    {
        const float* x = r.audio.getReadPointer (ch);
        h.add (x, sizeof (float) * (size_t) total);
        for (int i = 0; i < total; ++i)
        {
            if (! std::isfinite (x[i]))
            {
                ++r.nonFinite;
                continue;
            }
            r.peak = std::max (r.peak, std::abs (x[i]));
            sum += (double) x[i] * x[i];
        }
    }
    for (const auto& m : r.midi)
    {
        const auto at = (int32_t) m.sample;
        h.add (&at, sizeof (at));
        h.add (m.bytes.data(), m.bytes.size());
    }
    r.hash = h.h;
    r.rms = std::sqrt (sum / (2.0 * total));
    return r;
}

Resaved resave (const juce::MemoryBlock& state)
{
    auto proc = std::make_unique<VibeForgeProcessor>();
    restore (*proc, state);
    Resaved out;
    proc->getStateInformation (out.state);

    const auto original = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
    const auto saved = juce::AudioProcessor::getXmlFromBinary (out.state.getData(), (int) out.state.getSize());
    if (original == nullptr || saved == nullptr)
    {
        out.digest = "unreadable";
        return out;
    }
    // The parameters the set had (a branch may append new ones), then what it keeps beyond them.
    std::set<juce::String> ids;
    for (const auto* p : original->getChildWithTagNameIterator ("PARAM"))
        ids.insert (p->getStringAttribute ("id"));
    Fnv h;
    for (const auto* p : saved->getChildWithTagNameIterator ("PARAM"))
        if (ids.count (p->getStringAttribute ("id")) > 0)
            h.add (p->getStringAttribute ("id") + "=" + p->getStringAttribute ("value"));
    const auto format = juce::XmlElement::TextFormat().singleLine().withoutHeader();
    for (const char* name : { "MidiLearn", "Extra", "Sample", "Morph", "Sequencer", "LaneSounds" })
        if (const auto* e = saved->getChildByName (name))
            h.add (e->toString (format));
        else
            h.add (juce::String ("no ") + name);
    out.digest = hashString (h.h);
    return out;
}

double voiceLevelDb (const juce::MemoryBlock& state)
{
    auto proc = std::make_unique<VibeForgeProcessor>();
    restore (*proc, state);
    vf::Patch p;
    vf::applyMacros (proc->getPatchFromParameters(), p);
    vf::SynthEngine engine;
    const double sr = 48000.0;
    engine.prepare (sr, 512);
    for (int n : { 36, 48, 55, 60 })
        engine.handleMidi (juce::MidiMessage::noteOn (1, n, (juce::uint8) 100), p);
    vf::Transport t;
    t.sampleRate = sr;
    t.bpm = kBpm;
    std::vector<float> l (512), r (512);
    double sum = 0.0;
    for (int pos = 0; pos < 48000; pos += 512)
    {
        engine.render (l.data(), r.data(), 512, p, t);
        for (int i = 0; i < 512; ++i)
            sum += (double) l[(size_t) i] * l[(size_t) i] + (double) r[(size_t) i] * r[(size_t) i];
    }
    return 10.0 * std::log10 (std::max (1.0e-24, sum / (2.0 * 48128.0)));
}

Reference referenceFor (const juce::String& name, const juce::String& state, const RenderSpec& spec, const Rendered& r)
{
    Reference ref;
    ref.name = name;
    ref.state = state;
    ref.spec = spec;
    ref.hash = hashString (r.hash);
    ref.peakDb = std::round (r.peakDb() * 100.0) / 100.0;
    ref.rmsDb = std::round (r.rmsDb() * 100.0) / 100.0;
    ref.midiEvents = (int) r.midi.size();
    ref.latency = r.latency;
    return ref;
}

bool readReferences (References& out, juce::String& error)
{
    out = {};
    const auto json = juce::JSON::parse (referencesFile());
    const auto* renders = json["renders"].getArray();
    const auto* states = json["states"].getArray();
    if (renders == nullptr || states == nullptr)
    {
        error = "no renders / states in " + referencesFile().getFullPathName();
        return false;
    }
    out.madeBy = json["made_by"].toString();
    for (const auto& v : *renders)
    {
        Reference r;
        r.name = v["name"].toString();
        r.state = v["state"].toString();
        r.spec.rate = (double) v["rate"];
        r.spec.block = (int) v["block"];
        r.spec.offline = (bool) v["offline"];
        r.spec.restoreWhilePlaying = (bool) v["restore_while_playing"];
        r.hash = v["hash"].toString();
        r.peakDb = (double) v["peak_dbfs"];
        r.rmsDb = (double) v["rms_dbfs"];
        r.midiEvents = (int) v["midi_events"];
        r.latency = (int) v["latency"];
        if (r.name.isEmpty() || r.state.isEmpty() || r.spec.rate <= 0.0 || r.spec.block <= 0 || r.hash.length() != 16
            || ! clipFromName (v["clip"].toString(), r.spec.clip))
        {
            error = "bad render in references.json: " + juce::JSON::toString (v, true);
            return false;
        }
        out.renders.push_back (r);
    }
    for (const auto& v : *states)
    {
        StateCheck s { v["state"].toString(), v["resave"].toString(), v["resave_render"].toString() };
        if (s.state.isEmpty() || s.resave.length() != 16 || s.resaveRender.length() != 16)
        {
            error = "bad state in references.json: " + juce::JSON::toString (v, true);
            return false;
        }
        out.states.push_back (s);
    }
    return true;
}

bool writeReferences (const References& refs, juce::String& error)
{
    juce::Array<juce::var> renders, states;
    for (const auto& r : refs.renders)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("name", r.name);
        o->setProperty ("state", r.state);
        o->setProperty ("rate", r.spec.rate);
        o->setProperty ("block", r.spec.block);
        o->setProperty ("clip", clipName (r.spec.clip));
        o->setProperty ("offline", r.spec.offline);
        o->setProperty ("restore_while_playing", r.spec.restoreWhilePlaying);
        o->setProperty ("hash", r.hash);
        o->setProperty ("peak_dbfs", r.peakDb);
        o->setProperty ("rms_dbfs", r.rmsDb);
        o->setProperty ("midi_events", r.midiEvents);
        o->setProperty ("latency", r.latency);
        renders.add (juce::var (o));
    }
    for (const auto& s : refs.states)
    {
        auto* o = new juce::DynamicObject();
        o->setProperty ("state", s.state);
        o->setProperty ("resave", s.resave);
        o->setProperty ("resave_render", s.resaveRender);
        states.add (juce::var (o));
    }
    auto* root = new juce::DynamicObject();
    root->setProperty ("made_by", refs.madeBy);
    root->setProperty ("seconds", kSeconds);
    root->setProperty ("bpm", kBpm);
    root->setProperty ("renders", renders);
    root->setProperty ("states", states);
    const auto text = juce::JSON::toString (juce::var (root), juce::JSON::FormatOptions {}
                                                                 .withSpacing (juce::JSON::Spacing::multiLine)
                                                                 .withMaxDecimalPlaces (2));
    if (! referencesFile().replaceWithText (text + "\n", false, false, "\n"))
    {
        error = "cannot write " + referencesFile().getFullPathName();
        return false;
    }
    return true;
}

juce::String fixturesDigest (const References& refs)
{
    Fnv h;
    for (const auto& r : refs.renders)
        h.add (r.name + "|" + r.state + "|" + juce::String (r.spec.rate, 1) + "|" + juce::String (r.spec.block) + "|"
               + clipName (r.spec.clip) + "|" + juce::String ((int) r.spec.offline) + juce::String ((int) r.spec.restoreWhilePlaying)
               + "|" + r.hash + "|" + juce::String (r.latency));
    for (const auto& s : refs.states)
        h.add (s.state + "|" + s.resave + "|" + s.resaveRender);
    auto files = folder().findChildFiles (juce::File::findFiles, false);
    std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b) { return a.getFileName() < b.getFileName(); });
    for (const auto& f : files)
    {
        if (f == referencesFile() || f == knownDifferencesFile() || f.getFileName().startsWithChar ('.'))
            continue;
        juce::MemoryBlock data;
        f.loadFileAsData (data);
        h.add (f.getFileName());
        h.add (data.getData(), data.getSize());
    }
    return hashString (h.h);
}

bool readKnownDifferences (std::vector<KnownDifference>& out, juce::String& error)
{
    out.clear();
    const auto json = juce::JSON::parse (knownDifferencesFile());
    const auto* list = json["differences"].getArray();
    if (list == nullptr)
    {
        error = "no \"differences\" list in " + knownDifferencesFile().getFullPathName();
        return false;
    }
    for (const auto& v : *list)
    {
        KnownDifference d { v["render"].toString(), v["reason"].toString(), v["item"].toString(), v["hash"].toString() };
        if (d.render.isEmpty() || d.reason.isEmpty() || d.item.isEmpty() || d.hash.length() != 16)
        {
            error = "a known difference needs render, reason, item and the branch's 16-digit hash: " + juce::JSON::toString (v, true);
            return false;
        }
        out.push_back (d);
    }
    return true;
}

juce::String currentBranch()
{
    juce::ChildProcess git;
    const auto source = juce::File (VIBEFORGE_FIXTURES_DIR).getParentDirectory().getParentDirectory();
    if (! git.start (juce::StringArray { "/usr/bin/git", "-C", source.getFullPathName(), "rev-parse", "--abbrev-ref", "HEAD" }))
        return {};
    const auto out = git.readAllProcessOutput().trim();
    git.waitForProcessToFinish (10000);
    return git.getExitCode() == 0 ? out : juce::String();
}

} // namespace vftest::sets
