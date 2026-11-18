#pragma once

#include "../ai/StyleCatalog.h"
#include "../dsp/drums/Kits.h"
#include "../theory/Grooves.h"
#include <juce_core/juce_core.h>
#include <functional>
#include <vector>

// Packs and expansion packs (F-02, PROGRAM 3.1; PF-051, SPEC 11.4).
//
// Two folders, one scanner:
//   ~/Music/VibeForge/Packs/<Name>/manifest.json        Sounds and AI packs (samples, models, presets); every file listed
//                                                        with its SHA-256, and the licences of what is inside
//   ~/Music/VibeForge/Expansions/<Name>/manifest.json   expansion packs: styles/, drumkits/, grooves/ (the built-in schemas)
//
// The pack content this release reads: styles/*.json (Resources/styles.json's schema), drumkits/*.json (SPEC 11.2),
// grooves/*.json (SPEC 11.3), in either folder. Other listed files (samples, models) are checked and registered for the
// features that load them later (A5, F-03): `fileFor` hands out a file only once its hash matched.
//
// A scan never throws a pack away for one bad file: invalid or tampered files are skipped and listed (Settings shows them).
// Scans run at the first use (small JSON files only, so a saved set finds its pack kits while it loads) and on a worker
// (large files; the Scan button). Readers get an immutable snapshot that stays valid for the session.
namespace vf::packs
{

enum class Folder { Packs, Expansions };

struct Folders
{
    juce::File packs, expansions;
    juce::File userStyles;        // ~/Music/VibeForge/styles.user.json (REPO_MAP #13: it stays where it is)
    juce::File hashCache;         // remembers large files' hashes by size and date, so startup does not re-read them
};

// ~/Music/VibeForge/{Packs, Expansions, styles.user.json, .pack-hashes.json}.
Folders defaultFolders();

// Points the scanner somewhere else (tests, tools) and forgets the current snapshot; the next `current()` scans again.
// Snapshots handed out before stay valid.
void setFolders (const Folders& folders);

struct Licence
{
    juce::String name, licence, ledger;           // ledger: its entry in docs/THIRD_PARTY.md
};

struct PackFile
{
    juce::String path;                            // relative to the pack folder, '/' separators
    juce::String sha256;                          // from the manifest (an expansion without a file list: what was read)
    juce::int64 bytes = 0;
    bool verified = false;                        // its hash matched (or an expansion's file without a list was read)
};

struct Pack
{
    Folder folder = Folder::Packs;
    juce::File dir;
    juce::String id, name, version, minPluginVersion;
    std::vector<Licence> licences;
    std::vector<PackFile> files;                  // listed files that are present (verified or still being checked)
    int styles = 0, kits = 0, grooves = 0;        // content read from it
    int unusable = 0;                             // listed files skipped (missing, changed, invalid): not ready
    bool checking = false;                        // large files not checked yet (a worker is on it)

    const PackFile* file (const juce::String& path) const;
};

struct Skipped
{
    juce::String pack;                            // the pack's folder name
    juce::String file;                            // relative path; "manifest.json" or "" when the whole pack was skipped
    juce::String reason;
};

struct Snapshot
{
    int generation = 0;
    std::vector<Pack> packs;                      // folder order: Packs first, then Expansions, each by folder name
    std::vector<Skipped> skipped;

    // Built-in first, in their own order, then the packs': indices never move within a session (a later scan only
    // updates or appends), so a sequencer's kit or groove index stays right. A kit whose pack went away stays listed
    // and keeps playing until the plug-in is reloaded.
    std::vector<drums::Kit> kits;
    std::vector<juce::String> kitSource;          // the pack's name; empty for built-in kits
    std::vector<vibe::GrooveFile> grooves;
    std::vector<juce::String> grooveSource;
    StyleCatalog styles;                          // built-in, then packs, then styles.user.json (same key replaces)

    juce::String fingerprint;                     // what was found; an unchanged rescan publishes nothing new

    const Pack* find (const juce::String& id) const;
    bool checking() const;
};

// The current snapshot. The first call in a process scans (small files only; large files go to a worker).
const Snapshot& current();

// Whether a pack is installed and every file it lists checked out (features say "Needs the AI pack" otherwise).
bool ready (const juce::String& packId);

// A pack file a feature may load: present and its SHA-256 matched. Otherwise an invalid File.
juce::File fileFor (const juce::String& packId, const juce::String& path);

// Rescans on the worker pool, re-hashing every file (the Scan button). onDone runs on the message thread. False if a
// scan is already running (the caller's button says so).
bool rescanAsync (std::function<void()> onDone = {});
bool scanning();
juce::Time lastScanTime();

// Large files still unchecked and no scan running (a worker was dropped when the host closed a project): start one.
// Cheap when there is nothing to do; called by the processor's constructor and the Settings card.
void ensureChecked();

// The plug-in's own version (CMake project version) and the comparison minPluginVersion uses ("1.2" < "1.10").
juce::String pluginVersion();
int compareVersions (const juce::String& a, const juce::String& b);

// SHA-256 of a file, lower-case hex; empty if it cannot be read or `cancel` turns true. Exposed for tests and tools.
juce::String sha256 (const juce::File& file, const std::atomic<bool>* cancel = nullptr);
juce::String sha256 (const void* data, size_t size);

// One line for Settings: "AI 1.0, My Styles 1.2 (3 styles, 2 kits)" or "No packs installed".
juce::String summary (const Snapshot& s);

#if VIBEFORGE_TESTS
// Scans now on this thread (large files too) and publishes; returns the new current snapshot.
const Snapshot& scanNowForTests (bool force);
#endif

} // namespace vf::packs
