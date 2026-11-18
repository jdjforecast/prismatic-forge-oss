#include "PresetManager.h"
#include "LocalFolders.h"
#include "../ai/PatchGenerator.h"
#include "../ai/PromptParser.h"
#include "../render/Guards.h"
#include "../render/OfflineRenderer.h"
#include <mutex>
#include <set>

namespace vf::presets
{

namespace
{
    constexpr int kFactoryVersion = 9;   // 2: review fixes + K-weighted loudness; 3-4: style names, no artists or brands (D1);
                                         // 5: the Weight dimension (GEN-10); 6: the v3 styles' anchor values (GEN-02);
                                         // 7: engine 3's filters and acid lines on the Diode (SQ-04), levels at Standard
                                         // quality (SQ-11).
                                         // GEN-04's guards change no factory sound (VibeForgeSQ guard_factory_changed)
                                         // 8: A2 analog life (engine 5) and consistent oscillator starts
                                         // 9: A3 finishing chains (Resources/finish.json)

    bool isVibeParam (P p)
    {
        const auto& s = spec (p);
        return s.group == "vibe";
    }

    juce::String sanitise (const juce::String& name)
    {
        auto s = juce::File::createLegalFileName (name.trim());
        return s.isEmpty() ? juce::String ("Preset") : s.substring (0, 60);
    }
}

bool isStoredParam (P p)
{
    const auto& s = spec (p);
    const bool macro = idx (p) >= idx (P::MacroEnergy) && idx (p) <= idx (P::MacroTexture);
    return s.scope == Scope::Sound || s.scope == Scope::Fx || macro;
}

juce::File rootDir()     { return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("VibeForge").getChildFile ("Presets"); }
juce::File factoryDir()  { return rootDir().getChildFile ("Factory"); }
juce::File userDir()     { return rootDir().getChildFile ("User"); }
juce::File importedDir() { return rootDir().getChildFile ("Imported"); }

juce::File legacyPreviewsDir()
{
    const juce::String name (localfolders::kLegacyPreviews);   // a folder on disk, never shown (EXP-31m)
    return name.isEmpty() ? juce::File() : importedDir().getChildFile (name);
}

juce::String categoryFor (const juce::File& file, const juce::File& root)
{
    auto category = file.getParentDirectory().getRelativePathFrom (root);
    const juce::String name (localfolders::kLegacyPreviews);
    const juce::String legacy = "Imported/" + name;
    if (name.isNotEmpty() && (category == legacy || category.startsWith (legacy + "/")))
        category = "Imported/" + juce::String (kPreviewsFolder) + category.substring (legacy.length());
    return category;
}

juce::String toXmlString (const PresetData& d)
{
    juce::XmlElement xml ("VibeForgePreset");
    xml.setAttribute ("version", 1);
    xml.setAttribute ("name", d.info.name);
    xml.setAttribute ("author", d.info.author);
    xml.setAttribute ("role", d.info.role);
    xml.setAttribute ("genre", d.info.genre);
    xml.setAttribute ("tags", d.info.tags.joinIntoString (","));
    xml.setAttribute ("prompt", d.info.prompt);
    xml.setAttribute ("source", d.info.source);
    xml.setAttribute ("seed", (int) d.info.seed);
    xml.setAttribute ("favourite", d.info.favourite ? 1 : 0);
    if (d.info.rating > 0)
        xml.setAttribute ("rating", d.info.rating);

    auto* params = xml.createNewChildElement ("Params");
    for (const auto& s : paramTable())
        if (isStoredParam (s.index))
        {
            auto* e = params->createNewChildElement ("P");
            e->setAttribute ("id", s.id);
            e->setAttribute ("v", (double) d.patch[s.index]);
        }

    if (d.vibe.has_value())
    {
        auto* v = xml.createNewChildElement ("Vibe");
        v->setAttribute ("description", d.vibe->description);
        for (const auto& [id, value] : d.vibe->values)
        {
            auto* e = v->createNewChildElement ("P");
            e->setAttribute ("id", id);
            e->setAttribute ("v", (double) value);
        }
        if (d.vibe->pattern != nullptr)
            v->addChildElement (new juce::XmlElement (*d.vibe->pattern));
        if (d.vibe->laneSounds != nullptr)
            v->addChildElement (new juce::XmlElement (*d.vibe->laneSounds));
    }
    return xml.toString();
}

std::optional<PresetData> fromXml (const juce::XmlElement& xml, const juce::File& file)
{
    if (! xml.hasTagName ("VibeForgePreset"))
        return std::nullopt;

    PresetData d;
    d.info.file = file;
    d.info.name = xml.getStringAttribute ("name", file.getFileNameWithoutExtension());
    d.info.author = xml.getStringAttribute ("author");
    d.info.role = xml.getStringAttribute ("role");
    d.info.genre = xml.getStringAttribute ("genre");
    d.info.tags.addTokens (xml.getStringAttribute ("tags"), ",", "");
    d.info.tags.removeEmptyStrings();
    d.info.prompt = xml.getStringAttribute ("prompt");
    d.info.source = xml.getStringAttribute ("source");
    d.info.seed = (uint32_t) xml.getIntAttribute ("seed");
    d.info.favourite = xml.getIntAttribute ("favourite") != 0;
    d.info.rating = juce::jlimit (0, 5, xml.getIntAttribute ("rating"));

    d.patch = Patch::defaults();
    if (auto* params = xml.getChildByName ("Params"))
        for (auto* e : params->getChildWithTagNameIterator ("P"))
        {
            const int i = findParamIndex (e->getStringAttribute ("id"));   // unknown ids are ignored
            if (i >= 0)
                d.patch.v[(size_t) i] = paramTable()[(size_t) i].clamp ((float) e->getDoubleAttribute ("v"));
        }

    if (auto* v = xml.getChildByName ("Vibe"))
    {
        VibeSnapshot snap;
        snap.description = v->getStringAttribute ("description");
        for (auto* e : v->getChildWithTagNameIterator ("P"))
            snap.values[e->getStringAttribute ("id")] = (float) e->getDoubleAttribute ("v");
        auto* pat = v->getChildByName ("Sequencer");
        if (pat == nullptr)
            pat = v->getChildByName ("Pattern");
        if (pat != nullptr)
            snap.pattern = std::make_unique<juce::XmlElement> (*pat);
        if (auto* ls = v->getChildByName ("LaneSounds"))
            snap.laneSounds = std::make_unique<juce::XmlElement> (*ls);
        d.vibe = snap;
    }

    if (file != juce::File())
        d.info.category = categoryFor (file);
    return d;
}

std::optional<PresetData> load (const juce::File& file)
{
    if (auto xml = juce::XmlDocument::parse (file))
        return fromXml (*xml, file);
    return std::nullopt;
}

bool save (const PresetData& data, const juce::File& file)
{
    file.getParentDirectory().createDirectory();
    return file.replaceWithText (toXmlString (data));
}

juce::File saveUser (const PresetData& data)
{
    auto dir = userDir();
    dir.createDirectory();
    auto file = dir.getNonexistentChildFile (sanitise (data.info.name), ".vfpreset", false);
    return save (data, file) ? file : juce::File();
}

std::vector<PresetInfo> scan (const juce::File& root)
{
    std::vector<PresetInfo> out;
    if (! root.isDirectory())
        return out;

    for (const auto& entry : juce::RangedDirectoryIterator (root, true, "*.vfpreset", juce::File::findFiles))
    {
        const auto file = entry.getFile();
        // Header only: the outer element's attributes hold the info; parameters are skipped.
        juce::XmlDocument doc (file);
        if (auto xml = doc.getDocumentElement (true); xml != nullptr && xml->hasTagName ("VibeForgePreset"))
            if (auto d = fromXml (*xml, file))
            {
                d->info.category = categoryFor (file, root);
                out.push_back (d->info);
            }
    }
    std::sort (out.begin(), out.end(), [] (const PresetInfo& a, const PresetInfo& b)
    {
        if (a.category != b.category) return a.category < b.category;
        return a.name.compareNatural (b.name) < 0;
    });
    return out;
}

bool setFavourite (const juce::File& file, bool favourite)
{
    auto xml = juce::XmlDocument::parse (file);
    if (xml == nullptr)
        return false;
    xml->setAttribute ("favourite", favourite ? 1 : 0);
    return file.replaceWithText (xml->toString());
}

bool setRating (const juce::File& file, int stars)
{
    auto xml = juce::XmlDocument::parse (file);
    if (xml == nullptr)
        return false;
    if (stars > 0) xml->setAttribute ("rating", juce::jlimit (1, 5, stars));
    else xml->removeAttribute ("rating");
    return file.replaceWithText (xml->toString());
}

std::vector<float> soundFingerprint (const Patch& p)
{
    // (parameter, weight): what most changes how a patch sounds.
    static const std::pair<P, float> dims[] {
        { P::ATable, 1.0f }, { P::APos, 1.0f }, { P::BOn, 0.5f }, { P::BTable, 0.6f }, { P::BPos, 0.6f },
        { P::AUnison, 0.6f }, { P::ADetune, 0.5f }, { P::FmAmount, 0.8f }, { P::SubLevel, 0.6f }, { P::NoiseLevel, 0.6f },
        { P::FltType, 0.5f }, { P::FltCutoff, 1.2f }, { P::FltRes, 0.5f }, { P::FltEnvAmt, 0.7f },
        { P::AmpA, 1.2f }, { P::AmpD, 0.8f }, { P::AmpS, 1.0f }, { P::AmpR, 0.8f },
        { P::DrvOn, 0.3f }, { P::DrvAmt, 0.4f }, { P::RevOn, 0.3f }, { P::RevMix, 0.5f }, { P::DlyOn, 0.3f }, { P::DlyMix, 0.4f },
        { P::MfxOn, 0.3f }, { P::GfxOn, 0.4f }, { P::PumpOn, 0.3f }, { P::VoiceMode, 0.4f }, { P::OutWidth, 0.3f },
    };
    std::vector<float> fp;
    fp.reserve (std::size (dims));
    for (const auto& [param, weight] : dims)
        fp.push_back (weight * spec (param).normalise (p[param]));
    return fp;
}

float fingerprintDistance (const std::vector<float>& a, const std::vector<float>& b) noexcept
{
    if (a.size() != b.size())
        return 1.0e9f;
    double sum = 0.0;
    for (size_t i = 0; i < a.size(); ++i)
        sum += (double) (a[i] - b[i]) * (a[i] - b[i]);
    return (float) std::sqrt (sum);
}

bool moveToTrash (const juce::File& file)
{
    return file.existsAsFile() && file.moveToTrash();
}

VibeSnapshot captureVibe (const Patch& p, const juce::String& description)
{
    VibeSnapshot s;
    s.description = description;
    for (const auto& spec : paramTable())
        if (isVibeParam (spec.index) && spec.index != P::MidiOut)
            s.values[spec.id] = p[spec.index];
    return s;
}

void applyVibe (const VibeSnapshot& snapshot, Patch& p)
{
    for (const auto& [id, value] : snapshot.values)
    {
        const int i = findParamIndex (id);
        if (i >= 0 && isVibeParam ((P) i))
            p.v[(size_t) i] = paramTable()[(size_t) i].clamp (value);
    }
}

const std::vector<std::pair<juce::String, juce::String>>& factoryPrompts()
{
    static const std::vector<std::pair<juce::String, juce::String>> list {
        { "dark rolling techno bass", "Techno" }, { "acid techno 303 line", "Techno" }, { "hard techno rumble", "Techno" },
        { "melodic techno lead with delay", "Techno" }, { "cinematic dark melodic pad", "Techno" }, { "techy minimal pluck", "Techno" },
        { "dark acid hard techno bass", "Techno" }, { "neo-rave trance pluck", "Techno" }, { "analog arp melodic techno minimoo bass", "Techno" },
        { "hard techno hoover", "Techno" }, { "industrial distorted stab", "Techno" },
        { "deep house minor chord stab", "House" }, { "deep house rhodes keys", "House" }, { "tech house groovy bass", "House" },
        { "afro house marimba pluck", "House" }, { "progressive house supersaw chords", "House" }, { "uk garage organ bass", "House" },
        { "pumping electro progressive bass", "House" }, { "strobing pluck", "House" }, { "french house filtered stab", "House" },
        { "amapiano log drum", "House" }, { "house piano", "House" },
        { "big room festival lead", "EDM" }, { "future bass wide chords", "EDM" }, { "dubstep growl wobble bass", "EDM" },
        { "euphoric folk progressive lead", "EDM" }, { "happy tropical marimba", "EDM" },
        { "uplifting trance supersaw pad", "Trance" }, { "trance pluck with delay", "Trance" }, { "uplifting anthem trance pad", "Trance" },
        { "psytrance rolling bass", "Trance" }, { "trance gate pad", "Trance" },
        { "neuro reese bass", "DnB" }, { "liquid dnb warm pad", "DnB" }, { "jungle hoover stab", "DnB" }, { "rolling dnb sub", "DnB" },
        { "trap 808 slide", "Hip Hop" }, { "drill dark bell", "Hip Hop" }, { "boom bap dusty keys", "Hip Hop" },
        { "lofi warm rhodes", "Hip Hop" }, { "g funk whistle lead", "Hip Hop" }, { "phonk cowbell", "Hip Hop" },
        { "dark trap pad", "Hip Hop" },
        { "reggaeton pluck", "Latin" }, { "romantic reggaeton keys", "Latin" }, { "dembow energetic stab", "Latin" },
        { "neon reggaeton atmospheric pad", "Latin" }, { "reggaeton 808", "Latin" }, { "afrobeats bright pluck", "Latin" },
        { "cosmic ambient pad", "Ambient" }, { "space dive atmosphere", "Ambient" }, { "icy cold pad", "Ambient" },
        { "ocean swell pad", "Ambient" }, { "dark cinematic drone", "Ambient" }, { "wind texture", "Ambient" },
        { "80s synthwave pad", "Retro" }, { "luna-60 pad", "Retro" }, { "yammy fm tines", "Retro" }, { "yammy brass-80", "Retro" },
        { "saline string machine", "Retro" }, { "chiptune lead", "Retro" }, { "vaporwave keys", "Retro" }, { "minimoo lead", "Retro" },
        { "909 kick", "Drums" }, { "808 kick", "Drums" }, { "techno hat", "Drums" }, { "house clap", "Drums" },
        { "trap snare", "Drums" }, { "cold perc", "Drums" },
    };
    return list;
}

namespace
{
    // Factory prompts that named an artist or a gear brand until version 3 (D1, GEN-09): a star on the old preset
    // moves to the renamed one.
    const std::map<juce::String, juce::String>& renamedFactoryPrompts()
    {
        static const std::map<juce::String, juce::String> m {
            { "charlotte de witte acid bass", "dark acid hard techno bass" }, { "funk tribu trance pluck", "neo-rave trance pluck" },
            { "stephan bodzin moog bass", "analog arp melodic techno minimoo bass" }, { "deadmau5 bass", "pumping electro progressive bass" },
            { "strobe pluck", "strobing pluck" }, { "avicii levels lead", "euphoric folk progressive lead" },
            { "armin van buuren pad", "uplifting anthem trance pad" }, { "tainy atmospheric pad", "neon reggaeton atmospheric pad" },
            { "afterlife dark cinematic pad", "cinematic dark melodic pad" }, { "juno pad", "luna-60 pad" },
            { "dx7 electric piano", "yammy fm tines" }, { "cs80 brass", "yammy brass-80" },
            { "solina strings", "saline string machine" }, { "minimoog lead", "minimoo lead" },
            // version 3's names, replaced where they matched real products
            { "yamahaha fm tines", "yammy fm tines" }, { "yamahaha brass-80", "yammy brass-80" },
            { "solinoid strings", "saline string machine" }, { "stroboscope pluck", "strobing pluck" } };
        return m;
    }
}

int ensureFactoryPresets (const std::atomic<bool>* cancel, const juce::File& folder, std::function<void (const juce::File&)> remove)
{
    // One regeneration at a time: in this process (startup and Settings > Rebuild share the worker pool) and across
    // processes (the VST3 and the AU loaded in different hosts write the same folder). If another one runs, skip:
    // the marker stays old, so the next start tries again.
    static std::mutex running;
    const std::unique_lock<std::mutex> inProcess (running, std::try_to_lock);
    if (! inProcess.owns_lock())
        return 0;
    juce::InterProcessLock acrossProcesses ("PrismaticForgeFactoryPresets");
    if (! acrossProcesses.enter (0))
        return 0;
    struct Release { juce::InterProcessLock& lock; ~Release() { lock.exit(); } } release { acrossProcesses };

    const auto dir = folder != juce::File() ? folder : factoryDir();
    const auto marker = dir.getChildFile (".factory-version");
    if (marker.existsAsFile() && marker.loadFileAsString().trim().getIntValue() >= kFactoryVersion)
        return 0;

    // The factory presets there now, and what the user gave them (heart, stars), under their current prompt.
    struct Marks { bool favourite = false; int rating = 0; };
    std::vector<juce::File> before;
    std::map<juce::String, Marks> marks;
    if (dir.isDirectory())
        for (const auto& entry : juce::RangedDirectoryIterator (dir, true, "*.vfpreset"))
        {
            if (entry.getFile().getFileName().startsWith (".")) continue;     // half-written temp files
            if (const auto old = load (entry.getFile()); old.has_value() && old->info.source == "factory")
            {
                before.push_back (entry.getFile());
                if (old->info.favourite || old->info.rating > 0)
                {
                    const auto it = renamedFactoryPrompts().find (old->info.prompt);
                    auto& m = marks[it != renamedFactoryPrompts().end() ? it->second : old->info.prompt];
                    m.favourite = m.favourite || old->info.favourite;
                    m.rating = std::max (m.rating, old->info.rating);
                }
            }
        }

    int written = 0;
    uint32_t seed = 1000;
    std::set<juce::String> usedThisRun;
    std::set<juce::File> made;
    for (const auto& [prompt, category] : factoryPrompts())
    {
        if (cancel != nullptr && cancel->load())
            return written;

        const auto parsed = prompt::parse (prompt, false);
        GenerateOptions options;
        options.seed = ++seed;
        // The spectral guards, as on every generated sound (GEN-04); the library keeps the first one only.
        options.check = [cancel] (GeneratedPatch& sound, int index)
        {
            return index > 0 || (cancel != nullptr && cancel->load()) || ! guards::run (sound, 0, cancel).reject();
        };
        auto generated = generator::generate (parsed, options);
        if (generated.empty())
            continue;

        auto& g = generated.front();
        offline::matchLoudness (g.patch, g.role);
        guards::limitPeak (g, cancel);
        if (cancel != nullptr && cancel->load())
            return written;                              // a cut-off render: not saved (the marker stays old)

        PresetData d;
        d.info.name = g.name;
        d.info.author = "Prismatic Forge";
        d.info.role = roleInfo()[(size_t) g.role].key;
        d.info.genre = genreInfo()[(size_t) g.genre].key;
        d.info.prompt = prompt;
        d.info.source = "factory";
        d.info.seed = g.seed;
        d.info.tags.add (category);
        d.info.tags.add (roleInfo()[(size_t) g.role].display);
        if (const auto it = marks.find (prompt); it != marks.end())
        {
            d.info.favourite = it->second.favourite;
            d.info.rating = it->second.rating;
        }
        d.patch = g.patch;

        const auto categoryDir = dir.getChildFile (category);
        categoryDir.createDirectory();
        // Regeneration overwrites; two prompts naming the same sound in one run get a suffix.
        auto base = sanitise (g.name);
        for (int n = 2; usedThisRun.count (category + "/" + base) > 0; ++n)
            base = sanitise (g.name) + " " + juce::String (n);
        usedThisRun.insert (category + "/" + base);
        const auto file = categoryDir.getChildFile (base + ".vfpreset");
        made.insert (file);
        if (save (d, file))
            ++written;
    }

    // Factory presets this version no longer makes (renamed for D1, or dropped): their stars moved above.
    for (const auto& file : before)
        if (made.count (file) == 0)
        {
            if (remove) remove (file);
            else moveToTrash (file);
        }

    marker.replaceWithText (juce::String (kFactoryVersion));
    return written;
}

} // namespace vf::presets
