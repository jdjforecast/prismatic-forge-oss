#include "LibraryImport.h"
#include "../ai/Vocabulary.h"
#include "../analysis/SampleIO.h"
#include "../analysis/SoundMatcher.h"
#include "../ai/StyleCatalog.h"
#include "../render/OfflineRenderer.h"
#include <cstdio>
#include <set>

namespace vf::libraryimport
{

namespace
{
    struct Prefix { const char* code; const char* category; int role; bool phrase; bool suited; };

    // Category abbreviations that preset packs commonly put before a preset's name ("BS Example Bass", "PAD Example").
    // A general naming convention, not any one library's list. Arps, sequences, FX and atmospheres are phrases in
    // previews; categories the synth can't imitate convincingly are skipped.
    const Prefix prefixes[] {
        { "AR",   "Arp",        (int) Role::Arp,    true,  true },
        { "ARP",  "Arp",        (int) Role::Arp,    true,  true },
        { "SQ",   "Sequence",   (int) Role::Arp,    true,  true },
        { "SEQ",  "Sequence",   (int) Role::Arp,    true,  true },
        { "BA",   "Bass",       (int) Role::Bass,   false, true },
        { "BS",   "Bass",       (int) Role::Bass,   false, true },
        { "BASS", "Bass",       (int) Role::Bass,   false, true },
        { "SUB",  "Bass",       (int) Role::Bass,   false, true },
        { "PD",   "Pad",        (int) Role::Pad,    false, true },
        { "PAD",  "Pad",        (int) Role::Pad,    false, true },
        { "LD",   "Lead",       (int) Role::Lead,   false, true },
        { "LEAD", "Lead",       (int) Role::Lead,   false, true },
        { "SY",   "Synth",      (int) Role::Stab,   false, true },
        { "SYN",  "Synth",      (int) Role::Stab,   false, true },
        { "STB",  "Stab",       (int) Role::Stab,   false, true },
        { "PL",   "Pluck",      (int) Role::Pluck,  false, true },
        { "PLK",  "Pluck",      (int) Role::Pluck,  false, true },
        { "FX",   "FX",         (int) Role::Atmos,  true,  true },
        { "SFX",  "FX",         (int) Role::Atmos,  true,  true },
        { "AT",   "Atmosphere", (int) Role::Atmos,  true,  true },
        { "ATM",  "Atmosphere", (int) Role::Atmos,  true,  true },
        { "BL",   "Bell",       (int) Role::Bell,   false, true },
        { "BELL", "Bell",       (int) Role::Bell,   false, true },
        { "KY",   "Keys",       (int) Role::Keys,   false, true },
        { "KEY",  "Keys",       (int) Role::Keys,   false, true },
        { "KEYS", "Keys",       (int) Role::Keys,   false, true },
        { "PN",   "Piano",      (int) Role::Keys,   false, true },
        { "PNO",  "Piano",      (int) Role::Keys,   false, true },
        { "OR",   "Organ",      (int) Role::Keys,   false, true },
        { "ORG",  "Organ",      (int) Role::Keys,   false, true },
        { "DR",   "Drums",      -1, true,  false },
        { "DRM",  "Drums",      -1, true,  false },
        { "GT",   "Guitar",     -1, false, false },
        { "GTR",  "Guitar",     -1, false, false },
        { "ST",   "Strings",    -1, false, false },
        { "STR",  "Strings",    -1, false, false },
        { "BR",   "Brass",      -1, false, false },
        { "BRS",  "Brass",      -1, false, false },
        { "CH",   "Choir",      -1, false, false },
        { "CHR",  "Choir",      -1, false, false },
        { "VO",   "Vocal",      -1, true,  false },
        { "VOX",  "Vocal",      -1, true,  false },
        { "VOC",  "Vocal",      -1, true,  false },
        { "WW",   "Woodwind",   -1, false, false },
        { "ORC",  "Orchestra",  -1, true,  false },
    };

    juce::String stripExtensions (const juce::File& f)
    {
        auto name = f.getFileName();
        for (auto ext : { ".ogg", ".wav", ".aif", ".aiff", ".flac", ".mp3", ".m4a", ".nksf", ".fxp" })
            if (name.endsWithIgnoreCase (ext))
                name = name.dropLastCharacters ((int) std::strlen (ext));
        // Previews named after a preset file ("<preset>.nksf.ogg", "<preset>.fxp.wav"): strip twice.
        for (auto ext : { ".nksf", ".fxp" })
            if (name.endsWithIgnoreCase (ext))
                name = name.dropLastCharacters ((int) std::strlen (ext));
        return name.trim();
    }

    juce::String safeFileName (const juce::String& s)
    {
        return juce::File::createLegalFileName (s).replaceCharacters ("/\\:", "---").trim();
    }

    // Where an item's preset lives in an import folder: <folder>/<category>/<name>.vfpreset.
    juce::File presetFileIn (const juce::File& folder, const Item& item)
    {
        const auto categoryDir = item.category.isNotEmpty() ? folder.getChildFile (safeFileName (item.category)) : folder;
        return categoryDir.getChildFile (safeFileName (item.name) + ".vfpreset");
    }
}

bool classify (const juce::String& fileName, Item& item)
{
    item.name = fileName;
    const int space = fileName.indexOfChar (' ');
    const auto code = fileName.substring (0, juce::jmax (0, space));
    if (space >= 2 && space <= 4 && fileName.length() > space + 1 && code.containsOnly ("ABCDEFGHIJKLMNOPQRSTUVWXYZ"))
        for (const auto& p : prefixes)
            if (code == p.code)
            {
                item.name = fileName.substring (space + 1).trim();
                item.category = p.category;
                item.roleHint = p.role;
                item.phrase = p.phrase;
                return p.suited;
            }
    return true;   // unknown naming: import, let the matcher guess
}

std::vector<Item> scan (const juce::File& folder, const Options& options)
{
    std::vector<Item> items;
    for (const auto& entry : juce::RangedDirectoryIterator (folder, true, sampleio::wildcard(), juce::File::findFiles, juce::File::FollowSymlinks::no))
    {
        const auto file = entry.getFile();
        Item item;
        item.audio = file;
        const bool suited = classify (stripExtensions (file), item);
        if (options.skipUnsuited && ! suited)
            continue;
        const bool isPreview = file.getParentDirectory().getFileName() == ".previews" || file.getFileName().containsIgnoreCase (".nksf.");
        if (isPreview && options.previewsAsPhrases)
            item.phrase = true;
        items.push_back (item);
    }
    std::sort (items.begin(), items.end(), [] (const Item& a, const Item& b) { return a.audio.getFileName() < b.audio.getFileName(); });
    if (options.limit > 0 && (int) items.size() > options.limit)
    {
        // Spread a limited import across the library instead of taking the first N alphabetically.
        std::vector<Item> spread;
        const double step = (double) items.size() / options.limit;
        for (int i = 0; i < options.limit; ++i)
            spread.push_back (items[(size_t) (i * step)]);
        items = std::move (spread);
    }
    return items;
}

juce::File outputDir (const juce::File& sourceFolder, const Options& options)
{
    if (options.outputOverride != juce::File())
        return options.outputOverride;
    auto name = options.folderName;
    if (name.isEmpty())
    {
        // ".previews" folders are named after their parent library folder.
        auto f = sourceFolder;
        while (f.getFileName().startsWithChar ('.') && f.getParentDirectory() != f)
            f = f.getParentDirectory();
        name = f.getFileName();
    }
    return presets::importedDir().getChildFile (safeFileName (name));
}

Progress run (const juce::File& folder, const Options& options, std::function<void (const Progress&)> onProgress,
              const std::atomic<bool>* cancel)
{
    Progress progress;
    const auto items = scan (folder, options);
    progress.total = (int) items.size();
    const auto outDir = outputDir (folder, options);
    outDir.createDirectory();

    // What an earlier import already made, by name in any category folder: the naming rules may have changed since
    // (OSS-02: a preview whose code is no longer listed keeps its code in its name and has no category folder).
    std::set<juce::String> earlierNames;
    if (options.earlierOutput.isDirectory())
        for (const auto& f : juce::RangedDirectoryIterator (options.earlierOutput, true, "*.vfpreset", juce::File::findFiles))
            earlierNames.insert (f.getFile().getFileNameWithoutExtension().toLowerCase());
    auto importedEarlier = [&] (const Item& item)
    {
        if (earlierNames.empty())
            return false;
        const auto name = safeFileName (item.name).toLowerCase();
        if (earlierNames.count (name) > 0)
            return true;
        const int space = item.name.indexOfChar (' ');   // "TG Example" was saved as "Example" when its code was known
        const auto code = item.name.substring (0, juce::jmax (0, space));
        return space >= 2 && space <= 4 && code.containsOnly ("ABCDEFGHIJKLMNOPQRSTUVWXYZ")
            && earlierNames.count (safeFileName (item.name.substring (space + 1).trim()).toLowerCase()) > 0;
    };

    for (const auto& item : items)
    {
        if (cancel != nullptr && cancel->load())
            break;
        progress.current = item.name;
        if (onProgress) onProgress (progress);

        const auto target = presetFileIn (outDir, item);
        const auto categoryDir = target.getParentDirectory();
        if (target.existsAsFile() || (options.earlierOutput != juce::File() && presetFileIn (options.earlierOutput, item).existsAsFile())
            || importedEarlier (item))
        {
            ++progress.skipped;
            ++progress.done;
            continue;
        }

        juce::String error;
        auto sample = sampleio::load (item.audio, error);
        if (sample == nullptr)
        {
            ++progress.skipped;
            ++progress.done;
            continue;
        }

        MatchOptions mo;
        mo.timeBudgetSeconds = options.secondsPerItem;
        // Phrases of chord instruments are matched on timbre; basses, leads and plucks play single
        // notes, so their previews are matched per segment in their own register (review I7).
        const auto role = (Role) item.roleHint;
        const bool chordRole = item.roleHint < 0 || role == Role::Pad || role == Role::Keys || role == Role::Stab
                            || role == Role::Atmos || role == Role::Drone || role == Role::SupersawLead || role == Role::VocalChop;
        mo.forceTimbreMode = item.phrase && chordRole;
        mo.roleHint = item.roleHint;
        mo.seed = (uint32_t) item.name.hashCode();
        const auto result = matcher::match (sample->buffer, sample->sampleRate, mo, {}, cancel);
        if (result.cancelled || result.target.envelope.empty())
        {
            if (! result.cancelled) ++progress.skipped;
            ++progress.done;
            continue;
        }

        PresetData data;
        data.patch = result.patch;
        data.patch[P::SmpLevel] = 0.0f;       // the source audio is never part of an imported preset
        data.info.name = item.name;
        data.info.category = item.category.isNotEmpty() ? item.category : juce::String (roleInfo()[(size_t) result.role].display);
        data.info.role = roleInfo()[(size_t) result.role].display;
        data.info.author = "Prismatic Forge import";
        data.info.source = "Analysed from the audio preview of \"" + stripExtensions (item.audio) + "\" ("
                         + juce::String (juce::roundToInt (result.matchPercent)) + "% similar)";
        // A prompt Reroll can work with ("dark detuned bass"), not the analysis text (review m10).
        {
            const auto& t = result.target;
            juce::StringArray words;
            if (t.centroidMean > 3000.0f) words.add ("bright");
            else if (t.centroidMean < 700.0f) words.add ("dark");
            if (t.beating > 0.3f && ! t.polyphonic) words.add ("detuned");   // (in phrases the note changes read as beating)
            if (t.width > 0.3f) words.add ("wide");
            if (t.attack > 0.25f && ! isDrumRole (result.role)) words.add ("slow");
            words.add (juce::String (roleInfo()[(size_t) result.role].display).toLowerCase());
            data.info.prompt = words.joinIntoString (" ");
        }
        // Genre from the preset's own name / category words ("Trance Lead", "Future Bass Chords").
        if (const auto named = Vocabulary::get().parse (item.name + " " + item.category); named.hasGenreEvidence)
            data.info.genre = genreInfo()[(size_t) named.topGenre()].key;
        data.info.tags = { "imported", outDir.getFileName() };
        if (result.matchPercent < 20.0f)
            data.info.tags.add ("rough");          // kept, but marked: the synth could not get close
        data.info.seed = mo.seed;

        categoryDir.createDirectory();
        if (presets::save (data, target))
            ++progress.written;
        ++progress.done;
    }
    progress.current.clear();
    if (onProgress) onProgress (progress);
    return progress;
}

int relevel (const juce::File& presetFolder, std::function<void (int, int)> onProgress)
{
    juce::Array<juce::File> files;
    for (const auto& entry : juce::RangedDirectoryIterator (presetFolder, true, "*.vfpreset", juce::File::findFiles))
        files.add (entry.getFile());
    int done = 0, updated = 0;
    for (const auto& f : files)
    {
        if (auto d = presets::load (f))
        {
            const int roleIndex = StyleCatalog::roleIndex (d->info.role);
            const Role role = roleIndex >= 0 ? (Role) roleIndex : Role::Lead;
            const float before = d->patch[P::PatchLevel];
            offline::matchLoudness (d->patch, role);
            if (std::abs (d->patch[P::PatchLevel] - before) > 0.01f && presets::save (*d, f))
                ++updated;
        }
        if (onProgress) onProgress (++done, files.size());
    }
    return updated;
}

float evaluate (const juce::File& sourceFolder, const juce::File& importedFolder, const Options& options)
{
    double total = 0.0;
    int count = 0;
    for (const auto& item : scan (sourceFolder, options))
    {
        auto preset = presets::load (presetFileIn (importedFolder, item));
        if (! preset) continue;
        juce::String error;
        auto sample = sampleio::load (item.audio, error);
        if (sample == nullptr) continue;
        // One yardstick for every library: the preview's notes per segment, timbre distance,
        // calibrated similarity at the preview's own rate.
        const auto target = features::analyse (sample->buffer, sample->sampleRate, 2.0, true);
        if (target.envelope.empty()) continue;
        const auto spec = matcher::renderSpecFor (target, true);
        const float percent = matcher::similarityPercent (target, preset->patch, spec, true, sample->sampleRate);
        std::printf ("  %-40s %5.1f %%\n", item.name.toRawUTF8(), percent);
        total += percent;
        ++count;
        if (options.limit > 0 && count >= options.limit)
            break;
    }
    return count > 0 ? (float) (total / count) : -1.0f;
}

} // namespace vf::libraryimport
