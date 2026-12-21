#include "Packs.h"
#include "../ai/AiService.h"
#include <VibeForgeData.h>
#ifndef VF_JUCE_SHA256
 #define VF_JUCE_SHA256 (! JUCE_MAC)   // macOS: CommonCrypto; elsewhere juce_cryptography (the same digest)
#endif
#if VF_JUCE_SHA256
 #include <juce_cryptography/juce_cryptography.h>
#else
 #include <CommonCrypto/CommonDigest.h>
#endif
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <set>

#ifndef VIBEFORGE_VERSION
 #define VIBEFORGE_VERSION "0.0.0"
#endif

namespace vf::packs
{

namespace
{
    constexpr juce::int64 kMaxManifestBytes = 4 << 20;    // a manifest listing thousands of samples stays far below this
    constexpr juce::int64 kMaxHashCacheBytes = 64 << 20;  // ~350 k files
    constexpr juce::int64 kMaxContentBytes = 4 << 20;     // a style, kit or groove file
    constexpr size_t kHashChunk = 1 << 20;

    // Quick: large files only from the hash cache (the first use in a process, possibly while a set loads).
    // Full: large files hashed unless the cache knows them. Force: every file hashed (the Scan button).
    enum class Mode { Quick, Full, Force };

    struct State
    {
        std::mutex scanLock;                               // one scan at a time
        std::mutex publishLock;                            // `all`, `folders`, `epoch`
        Folders folders;
        bool foldersSet = false;
        int epoch = 0;                                     // setFolders() bumps it: a scan of the old folders is dropped
        int generation = 0;
        std::vector<std::unique_ptr<Snapshot>> all;        // every published snapshot lives for the session
        std::atomic<const Snapshot*> current { nullptr };
        std::atomic<bool> scanning { false };
        std::atomic<juce::int64> lastScanMs { 0 };
    };

    State& state()
    {
        static State s;
        return s;
    }

    Folders foldersNow (int* epoch = nullptr)
    {
        auto& s = state();
        std::lock_guard<std::mutex> lock (s.publishLock);
        if (! s.foldersSet)
        {
            s.folders = defaultFolders();
            s.foldersSet = true;
        }
        if (epoch != nullptr) *epoch = s.epoch;
        return s.folders;
    }

    bool shouldExit()
    {
        if (auto* job = juce::ThreadPoolJob::getCurrentThreadPoolJob())
            return job->shouldExit();
        return false;
    }

   #if VF_JUCE_SHA256
    // What juce::SHA256 reads. It takes any read shorter than its 64-byte block as the end and can't handle a read error,
    // so this always fills the block, reads the file in kHashChunk pieces, and reports an error or a cancel in `stopped`.
    class HashInput final : public juce::InputStream
    {
    public:
        HashInput (juce::InputStream& s, const std::function<bool()>& c) : source (s), cancelled (c), buffer (kHashChunk) {}

        bool stopped = false;

        int read (void* dest, int maxBytes) override
        {
            int done = 0;
            while (done < maxBytes)
            {
                if (at == filled && ! refill())
                    break;
                const int n = std::min (maxBytes - done, filled - at);
                std::memcpy (static_cast<char*> (dest) + done, buffer.data() + at, (size_t) n);
                at += n;
                done += n;
            }
            return done;
        }

        juce::int64 getTotalLength() override      { return -1; }
        juce::int64 getPosition() override         { return -1; }
        bool setPosition (juce::int64) override    { return false; }
        bool isExhausted() override                { return ended && at == filled; }

    private:
        bool refill()
        {
            if (ended)
                return false;
            at = filled = 0;
            const int n = cancelled && cancelled() ? -1 : source.read (buffer.data(), (int) buffer.size());
            stopped = n < 0;
            ended = n <= 0;
            filled = std::max (0, n);
            return ! ended;
        }

        juce::InputStream& source;
        const std::function<bool()>& cancelled;
        std::vector<char> buffer;
        int at = 0, filled = 0;
        bool ended = false;
    };

    juce::String hashFile (const juce::File& file, const std::function<bool()>& cancelled)
    {
        juce::FileInputStream in (file);
        if (! in.openedOk())
            return {};
        HashInput input (in, cancelled);
        const juce::SHA256 hash (input);
        return input.stopped ? juce::String() : hash.toHexString();
    }
   #else
    juce::String hex (const unsigned char* digest)
    {
        return juce::String::toHexString (digest, CC_SHA256_DIGEST_LENGTH, 0).toLowerCase();
    }

    juce::String hashFile (const juce::File& file, const std::function<bool()>& cancelled)
    {
        juce::FileInputStream in (file);
        if (! in.openedOk())
            return {};
        CC_SHA256_CTX ctx;
        CC_SHA256_Init (&ctx);
        std::vector<unsigned char> buffer (kHashChunk);
        for (;;)
        {
            if (cancelled && cancelled())
                return {};
            const auto n = in.read (buffer.data(), (int) buffer.size());
            if (n < 0)
                return {};
            if (n == 0)
                break;
            CC_SHA256_Update (&ctx, buffer.data(), (CC_LONG) n);
        }
        unsigned char digest[CC_SHA256_DIGEST_LENGTH];
        CC_SHA256_Final (digest, &ctx);
        return hex (digest);
    }
   #endif

    bool isSha256 (const juce::String& s)
    {
        return s.length() == 64 && s.containsOnly ("0123456789abcdef");
    }

    bool validId (const juce::String& id)
    {
        return id.length() >= 2 && id.length() <= 40 && id.containsOnly ("abcdefghijklmnopqrstuvwxyz0123456789_");
    }

    // A manifest path: relative, '/' separators, no "..", no hidden parts.
    bool validPath (const juce::String& path)
    {
        if (path.isEmpty() || path.startsWithChar ('/') || path.startsWithChar ('~') || path.containsChar ('\\') || path.containsChar (':'))
            return false;
        for (const auto& part : juce::StringArray::fromTokens (path, "/", ""))
            if (part.isEmpty() || part == "." || part == ".." || part.startsWithChar ('.'))
                return false;
        return true;
    }

    enum class Content { None, Styles, Kit, Groove };

    Content contentOf (const juce::String& path)
    {
        if (! path.endsWithIgnoreCase (".json") || path.fromFirstOccurrenceOf ("/", false, false).containsChar ('/'))
            return Content::None;
        if (path.startsWith ("styles/")) return Content::Styles;
        if (path.startsWith ("drumkits/")) return Content::Kit;
        if (path.startsWith ("grooves/")) return Content::Groove;
        return Content::None;
    }

    // Files a pack may carry without listing them: notes and licence texts at its top level.
    bool isDocument (const juce::String& path)
    {
        if (path.containsChar ('/'))
            return false;
        const auto lower = path.toLowerCase();
        return lower.startsWith ("readme") || lower.startsWith ("license") || lower.startsWith ("licence")
               || lower.endsWith (".md") || lower.endsWith (".txt") || lower.endsWith (".pdf");
    }

    juce::String relativePath (const juce::File& file, const juce::File& dir)
    {
        return file.getRelativePathFrom (dir).replaceCharacter ('\\', '/');
    }

    bool hiddenInside (const juce::File& file, const juce::File& dir)
    {
        for (const auto& part : juce::StringArray::fromTokens (relativePath (file, dir), "/", ""))
            if (part.startsWithChar ('.'))
                return true;
        return false;
    }

    // Styles: the built-in catalog's schema. A file without moods / references, or an entry without a key, is skipped.
    juce::String validateStyles (const juce::String& text)
    {
        juce::var root;
        const auto parsed = juce::JSON::parse (text, root);
        if (parsed.failed())
            return "not valid JSON: " + parsed.getErrorMessage();
        if (! root.isObject())
            return "not a JSON object";
        const auto* moods = root["moods"].getArray();
        const auto* refs = root["references"].getArray();
        if (moods == nullptr && refs == nullptr)
            return "has no \"moods\" or \"references\" list";
        for (const auto* list : { moods, refs })
            if (list != nullptr)
                for (int i = 0; i < list->size(); ++i)
                    if (! (*list)[i].isObject() || (*list)[i]["key"].toString().trim().isEmpty())
                        return juce::String (list == moods ? "mood " : "reference ") + juce::String (i + 1) + " has no key";
        return {};
    }

    const StyleCatalog& builtInStyles()
    {
        static const StyleCatalog c = StyleCatalog::fromJson (juce::String::fromUTF8 (VibeForgeData::styles_json,
                                                                                      VibeForgeData::styles_jsonSize));
        return c;
    }

    struct HashCache
    {
        struct Entry { juce::int64 bytes = 0, modified = 0; juce::String sha256; };
        std::map<juce::String, Entry> entries;
        bool changed = false;

        void load (const juce::File& f)
        {
            if (! f.existsAsFile() || f.getSize() > kMaxHashCacheBytes)
                return;
            const auto root = juce::JSON::parse (f.loadFileAsString());
            if (auto* obj = root.getDynamicObject())
                for (const auto& p : obj->getProperties())
                {
                    Entry e;
                    e.bytes = (juce::int64) p.value["bytes"];
                    e.modified = (juce::int64) p.value["modified"];
                    e.sha256 = p.value["sha256"].toString();
                    if (isSha256 (e.sha256))
                        entries[p.name.toString()] = e;
                }
        }

        juce::String find (const juce::File& f) const
        {
            const auto it = entries.find (f.getFullPathName());
            if (it == entries.end() || it->second.bytes != f.getSize() || it->second.modified != f.getLastModificationTime().toMilliseconds())
                return {};
            return it->second.sha256;
        }

        void put (const juce::File& f, const juce::String& sha)
        {
            entries[f.getFullPathName()] = { f.getSize(), f.getLastModificationTime().toMilliseconds(), sha };
            changed = true;
        }

        void save (const juce::File& f) const
        {
            if (! changed || f == juce::File())
                return;
            auto* obj = new juce::DynamicObject();
            for (const auto& [path, e] : entries)
            {
                if (! juce::File (path).existsAsFile())
                    continue;                                   // a removed pack's files drop out
                auto* entry = new juce::DynamicObject();
                entry->setProperty ("bytes", e.bytes);
                entry->setProperty ("modified", e.modified);
                entry->setProperty ("sha256", e.sha256);
                obj->setProperty (path, juce::var (entry));
            }
            f.getParentDirectory().createDirectory();
            juce::TemporaryFile tmp (f);                        // two hosts scanning at once never leave half a file
            if (tmp.getFile().replaceWithText (juce::JSON::toString (juce::var (obj))))
                tmp.overwriteTargetFileWithTemporary();
        }
    };

    // What one scan found, before it is merged with the previous snapshot.
    struct Found
    {
        std::vector<Pack> packs;
        std::vector<Skipped> skipped;
        std::vector<std::pair<drums::Kit, juce::String>> kits;          // kit, pack name
        std::vector<std::pair<vibe::GrooveFile, juce::String>> grooves;
        std::vector<StyleCatalog> styles;                              // per pack, in pack order
        bool cancelled = false;
    };

    class Scanner
    {
    public:
        Scanner (Mode m, HashCache& c) : mode (m), cache (c) {}

        Found run (const Folders& folders)
        {
            scanFolder (folders.packs, Folder::Packs);
            scanFolder (folders.expansions, Folder::Expansions);
            return std::move (found);
        }

    private:
        Mode mode;
        HashCache& cache;
        Found found;
        std::set<juce::String> packIds;
        std::map<juce::String, juce::String> kitOwner, grooveOwner;   // id -> pack name, within this scan

        void skip (const juce::String& pack, const juce::String& file, const juce::String& reason)
        {
            found.skipped.push_back ({ pack, file, reason });
        }

        // A file the pack lists (or an expansion's content file) that cannot be used: the pack is not ready.
        void skipFile (Pack& pack, const juce::String& file, const juce::String& reason)
        {
            ++pack.unusable;
            skip (pack.dir.getFileName(), file, reason);
        }

        void scanFolder (const juce::File& root, Folder folder)
        {
            if (! root.isDirectory())
                return;
            auto dirs = root.findChildFiles (juce::File::findDirectories, false);
            std::sort (dirs.begin(), dirs.end(), [] (const juce::File& a, const juce::File& b)
                       { return a.getFileName().compareNatural (b.getFileName()) < 0; });
            for (const auto& dir : dirs)
            {
                if (found.cancelled)
                    return;
                if (! dir.getFileName().startsWithChar ('.'))
                    scanPack (dir, folder);
            }
        }

        // The manifest's own fields; an error skips the whole pack.
        juce::String readManifest (const juce::var& m, Folder folder, Pack& pack)
        {
            if (! m.isObject())
                return "manifest.json is not a JSON object";
            if ((int) m["schemaVersion"] != 1)
                return "manifest.json: schemaVersion must be 1";
            pack.id = m["id"].toString();
            pack.name = m["name"].toString().trim();
            pack.version = m["version"].toString().trim();
            pack.minPluginVersion = m["minPluginVersion"].toString().trim();
            if (! validId (pack.id))
                return "manifest.json: id must be 2-40 characters a-z, 0-9 or _";
            if (pack.name.isEmpty())
                return "manifest.json: no name";
            if (pack.version.isEmpty())
                return "manifest.json: no version";
            if (pack.minPluginVersion.isNotEmpty() && compareVersions (pluginVersion(), pack.minPluginVersion) < 0)
                return "needs Prismatic Forge " + pack.minPluginVersion + " or newer (this is " + pluginVersion() + ")";
            if (auto* list = m["licences"].getArray())
                for (const auto& l : *list)
                    if (l["name"].toString().trim().isNotEmpty())
                        pack.licences.push_back ({ l["name"].toString().trim(), l["licence"].toString(), l["ledger"].toString() });
            if (folder == Folder::Packs && pack.licences.empty())
                return "manifest.json lists no licences (a pack needs one entry per model, dataset or sample source)";
            if (folder == Folder::Packs && m["files"].getArray() == nullptr)
                return "manifest.json has no file list (a pack lists every file with its SHA-256)";
            if (packIds.count (pack.id) != 0)
                return "pack id \"" + pack.id + "\" is already installed";
            return {};
        }

        void scanPack (const juce::File& dir, Folder folder)
        {
            const auto folderName = dir.getFileName();
            const auto manifestFile = dir.getChildFile ("manifest.json");
            if (! manifestFile.existsAsFile())
            {
                skip (folderName, {}, "no manifest.json");
                return;
            }
            if (manifestFile.getSize() > kMaxManifestBytes)
            {
                skip (folderName, "manifest.json", "too large");
                return;
            }
            juce::var m;
            if (const auto parsed = juce::JSON::parse (manifestFile.loadFileAsString(), m); parsed.failed())
            {
                skip (folderName, "manifest.json", "not valid JSON: " + parsed.getErrorMessage());
                return;
            }
            Pack pack;
            pack.folder = folder;
            pack.dir = dir;
            if (const auto error = readManifest (m, folder, pack); error.isNotEmpty())
            {
                skip (folderName, "manifest.json", error);
                return;
            }
            packIds.insert (pack.id);

            StyleCatalog styles;
            if (const auto* list = m["files"].getArray())
            {
                std::set<juce::String> listed;
                for (const auto& entry : *list)
                {
                    if (found.cancelled)
                        return;
                    const auto path = entry["path"].toString();
                    const auto sha = entry["sha256"].toString().toLowerCase();
                    if (! validPath (path))
                    {
                        skipFile (pack, path, "not a path inside the pack");
                        continue;
                    }
                    if (! listed.insert (path).second)
                    {
                        skipFile (pack, path, "listed twice in manifest.json");
                        continue;
                    }
                    if (! isSha256 (sha))
                    {
                        skipFile (pack, path, "manifest.json has no valid sha256 for it");
                        continue;
                    }
                    const auto file = dir.getChildFile (path);
                    if (! file.existsAsFile() || ! file.isAChildOf (dir))
                    {
                        skipFile (pack, path, "missing");
                        continue;
                    }
                    if (file.isSymbolicLink() && ! file.getLinkedTarget().isAChildOf (dir))
                    {
                        skipFile (pack, path, "a link to a file outside the pack");
                        continue;
                    }
                    readListed (pack, styles, file, path, sha);
                }
                // Anything else in the pack is not part of it: listed so a stray or swapped file is visible.
                for (const auto& f : juce::RangedDirectoryIterator (dir, true, "*", juce::File::findFiles, juce::File::FollowSymlinks::no))
                {
                    const auto path = relativePath (f.getFile(), dir);
                    if (path != "manifest.json" && listed.count (path) == 0 && ! hiddenInside (f.getFile(), dir) && ! isDocument (path))
                        skip (folderName, path, "not listed in manifest.json");
                }
            }
            else
            {
                // An expansion without a file list: its styles, kits and grooves, each validated.
                for (const auto* sub : { "styles", "drumkits", "grooves" })
                {
                    auto files = dir.getChildFile (sub).findChildFiles (juce::File::findFiles, false, "*.json");
                    std::sort (files.begin(), files.end(), [] (const juce::File& a, const juce::File& b)
                               { return a.getFileName().compareNatural (b.getFileName()) < 0; });
                    for (const auto& f : files)
                        if (! f.getFileName().startsWithChar ('.'))
                            readListed (pack, styles, f, relativePath (f, dir), {});
                }
            }
            if (found.cancelled)
                return;
            found.styles.push_back (std::move (styles));
            found.packs.push_back (std::move (pack));
        }

        void readListed (Pack& pack, StyleCatalog& styles, const juce::File& file, const juce::String& path, const juce::String& sha)
        {
            PackFile pf { path, sha, file.getSize(), false };
            const auto content = contentOf (path);
            if (content == Content::None)
            {
                // A large file (sample, model): checked against the cache first; Quick leaves the rest to the worker.
                juce::String actual = mode == Mode::Force ? juce::String() : cache.find (file);
                if (actual.isEmpty() && mode != Mode::Quick)
                {
                    actual = hashFile (file, [] { return shouldExit(); });
                    if (actual.isEmpty())
                    {
                        if (shouldExit()) { found.cancelled = true; return; }
                        skipFile (pack, path, "cannot be read");
                        return;
                    }
                    cache.put (file, actual);
                }
                if (actual.isEmpty())
                    pack.checking = true;                       // still being checked
                else if (actual != sha)
                {
                    skipFile (pack, path, "changed or damaged (its SHA-256 does not match manifest.json)");
                    return;
                }
                else
                    pf.verified = true;
                pack.files.push_back (pf);
                return;
            }

            if (file.getSize() > kMaxContentBytes)
            {
                skipFile (pack, path, "too large");
                return;
            }
            juce::MemoryBlock bytes;
            if (! file.loadFileAsData (bytes))
            {
                skipFile (pack, path, "cannot be read");
                return;
            }
            // Hash and parse the same bytes.
            pf.sha256 = sha256 (bytes.getData(), bytes.getSize());
            if (sha.isNotEmpty() && pf.sha256 != sha)
            {
                skipFile (pack, path, "changed or damaged (its SHA-256 does not match manifest.json)");
                return;
            }
            const auto text = bytes.toString();
            juce::String error;
            if (content == Content::Styles)
            {
                error = validateStyles (text);
                if (error.isEmpty())
                {
                    const auto c = StyleCatalog::fromJson (text);
                    pack.styles += (int) (c.moods().size() + c.references().size());
                    styles.merge (c);
                }
            }
            else if (content == Content::Kit)
            {
                if (auto kit = drums::parseKit (text, &error))
                {
                    if (kit->id == "auto")
                        error = "kit id \"auto\" is reserved";
                    else if (drums::findBuiltInKit (kit->id) >= 0)
                        error = "kit id \"" + kit->id + "\" is a built-in kit";
                    else if (const auto it = kitOwner.find (kit->id); it != kitOwner.end())
                        error = "kit id \"" + kit->id + "\" is already in " + it->second;
                    else
                    {
                        kitOwner[kit->id] = pack.name;
                        found.kits.push_back ({ std::move (*kit), pack.name });
                        ++pack.kits;
                    }
                }
            }
            else if (content == Content::Groove)
            {
                if (auto groove = vibe::parseGroove (text, &error))
                {
                    if (groove->id == "loop")
                        error = "groove id \"loop\" is reserved";
                    else if (vibe::findBuiltInGroove (groove->id) >= 0)
                        error = "groove id \"" + groove->id + "\" is a built-in groove";
                    else if (const auto it = grooveOwner.find (groove->id); it != grooveOwner.end())
                        error = "groove id \"" + groove->id + "\" is already in " + it->second;
                    else
                    {
                        grooveOwner[groove->id] = pack.name;
                        found.grooves.push_back ({ std::move (*groove), pack.name });
                        ++pack.grooves;
                    }
                }
            }
            if (error.isNotEmpty())
            {
                skipFile (pack, path, error);
                return;
            }
            pf.verified = true;
            pack.files.push_back (pf);
        }
    };

    // Indices stay put: earlier entries keep their place (updated, or marked removed), new ones are appended.
    template <typename Item, typename IdOf>
    void mergeIndexed (std::vector<Item>& items, std::vector<juce::String>& sources, size_t builtIns,
                       const std::vector<std::pair<Item, juce::String>>& fresh, IdOf idOf)
    {
        std::vector<bool> seen (items.size(), false);
        for (const auto& [item, source] : fresh)
        {
            size_t i = builtIns;
            while (i < items.size() && idOf (items[i]) != idOf (item))
                ++i;
            if (i < items.size())
            {
                items[i] = item;
                sources[i] = source;
                seen[i] = true;
            }
            else
            {
                items.push_back (item);
                sources.push_back (source);
                seen.push_back (true);
            }
        }
        for (size_t i = builtIns; i < seen.size(); ++i)
            if (! seen[i] && ! sources[i].endsWith (" (removed)"))
                sources[i] << " (removed)";
    }

    juce::String fingerprintOf (const Snapshot& s, const Folders& folders)
    {
        juce::String f;
        for (const auto& p : s.packs)
        {
            f << p.dir.getFullPathName() << '|' << p.id << '|' << p.version << '|' << p.styles << '|' << p.kits << '|' << p.grooves << '\n';
            for (const auto& file : p.files)
                f << file.path << '|' << file.sha256 << '|' << (file.verified ? 1 : 0) << '\n';
        }
        for (const auto& k : s.skipped)
            f << "skip|" << k.pack << '|' << k.file << '|' << k.reason << '\n';
        for (size_t i = 0; i < s.kits.size(); ++i)
            f << "kit|" << s.kits[i].id << '|' << s.kitSource[i] << '\n';
        for (size_t i = 0; i < s.grooves.size(); ++i)
            f << "groove|" << s.grooves[i].id << '|' << s.grooveSource[i] << '\n';
        if (folders.userStyles.existsAsFile())
            f << "user|" << folders.userStyles.getSize() << '|' << folders.userStyles.getLastModificationTime().toMilliseconds();
        return f;
    }

    // Builds a snapshot from what was found, keeping the previous one's kit and groove indices.
    Snapshot assemble (Found&& found, const Snapshot* previous, const Folders& folders)
    {
        Snapshot s;
        s.packs = std::move (found.packs);
        s.skipped = std::move (found.skipped);

        if (previous != nullptr)
        {
            s.kits = previous->kits;
            s.kitSource = previous->kitSource;
            s.grooves = previous->grooves;
            s.grooveSource = previous->grooveSource;
        }
        else
        {
            s.kits = drums::builtInKits();
            s.kitSource.assign (s.kits.size(), {});
            s.grooves = vibe::builtInGrooves();
            s.grooveSource.assign (s.grooves.size(), {});
        }
        mergeIndexed (s.kits, s.kitSource, drums::builtInKits().size(), found.kits, [] (const drums::Kit& k) { return k.id; });
        mergeIndexed (s.grooves, s.grooveSource, vibe::builtInGrooves().size(), found.grooves,
                      [] (const vibe::GrooveFile& g) { return g.id; });

        StyleCatalog fresh = builtInStyles();
        for (const auto& c : found.styles)
            fresh.merge (c);
        if (folders.userStyles.existsAsFile())
        {
            // styles.user.json (the user's own) is merged last, so it wins over a pack.
            const auto text = folders.userStyles.loadFileAsString();
            if (const auto error = validateStyles (text); error.isEmpty())
                fresh.merge (StyleCatalog::fromJson (text));
            else
                s.skipped.push_back ({ "styles.user.json", {}, error });
        }
        // Style indices stay put like kits and grooves (a parsed prompt carries them): the previous order, each key
        // updated in place, new keys appended; a style whose pack went away stays until the plug-in reloads.
        if (previous != nullptr)
        {
            s.styles = previous->styles;
            s.styles.merge (fresh);
        }
        else
            s.styles = std::move (fresh);
        s.fingerprint = fingerprintOf (s, folders);
        return s;
    }

    // The snapshot readers now have; nullptr if the folders changed under this scan (its result is dropped).
    const Snapshot* publish (Snapshot&& snap, int epoch)
    {
        auto& st = state();
        std::lock_guard<std::mutex> lock (st.publishLock);
        if (epoch != st.epoch)
            return nullptr;
        st.lastScanMs = juce::Time::currentTimeMillis();
        const auto* now = st.current.load (std::memory_order_acquire);
        if (now != nullptr && now->fingerprint == snap.fingerprint)
            return now;                                      // nothing changed: keep the snapshot readers already have
        snap.generation = ++st.generation;
        st.all.push_back (std::make_unique<Snapshot> (std::move (snap)));
        st.current.store (st.all.back().get(), std::memory_order_release);
        return st.all.back().get();
    }

    // Runs one scan; the caller holds scanLock. Returns false if cancelled. needsWorker: large files are still unchecked.
    bool scanLocked (Mode mode, bool* needsWorker)
    {
        int epoch = 0;
        const auto folders = foldersNow (&epoch);
        HashCache cache;
        cache.load (folders.hashCache);
        auto found = Scanner (mode, cache).run (folders);
        if (found.cancelled)
            return false;
        cache.save (folders.hashCache);
        const auto* snap = publish (assemble (std::move (found), state().current.load (std::memory_order_acquire), folders), epoch);
        if (needsWorker != nullptr)
            *needsWorker = snap != nullptr && snap->checking();
        return snap != nullptr;
    }

    // Clears `scanning` if the job is dropped without running (the pool going away deletes queued jobs): otherwise the
    // Scan button would stay disabled for the session (review 2026-10-14 I3).
    struct ScanGuard
    {
        std::atomic<bool> ran { false };
        ~ScanGuard() { if (! ran.load()) state().scanning = false; }
    };

    void startWorker (Mode mode, std::function<void()> onDone)
    {
        auto guard = std::make_shared<ScanGuard>();
        AiService::pool().addJob ([mode, guard, done = std::move (onDone)]
        {
            auto& st = state();
            {
                std::lock_guard<std::mutex> lock (st.scanLock);
                scanLocked (mode, nullptr);
            }
            guard->ran = true;
            st.scanning = false;
            if (done)
                juce::MessageManager::callAsync (done);
        });
    }
}

//==============================================================================
Folders defaultFolders()
{
    const auto base = juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("VibeForge");
    return { base.getChildFile ("Packs"), base.getChildFile ("Expansions"), StyleCatalog::userFile(),
             base.getChildFile (".pack-hashes.json") };
}

void setFolders (const Folders& folders)
{
    auto& st = state();
    std::lock_guard<std::mutex> lock (st.publishLock);
    st.folders = folders;
    st.foldersSet = true;
    ++st.epoch;
    st.current.store (nullptr, std::memory_order_release);   // old snapshots stay alive in `all`
}

const PackFile* Pack::file (const juce::String& path) const
{
    for (const auto& f : files)
        if (f.path == path)
            return &f;
    return nullptr;
}

const Pack* Snapshot::find (const juce::String& id) const
{
    for (const auto& p : packs)
        if (p.id == id)
            return &p;
    return nullptr;
}

bool Snapshot::checking() const
{
    for (const auto& p : packs)
        if (p.checking)
            return true;
    return false;
}

const Snapshot& current()
{
    auto& st = state();
    if (const auto* p = st.current.load (std::memory_order_acquire))
        return *p;
    bool needsWorker = false;
    {
        std::lock_guard<std::mutex> lock (st.scanLock);
        if (const auto* p = st.current.load (std::memory_order_acquire))
            return *p;
        scanLocked (Mode::Quick, &needsWorker);
    }
    bool expected = false;
    if (needsWorker && st.scanning.compare_exchange_strong (expected, true))
        startWorker (Mode::Full, {});
    if (const auto* p = st.current.load (std::memory_order_acquire))
        return *p;
    // setFolders() ran while this scanned: scan again for the new folders.
    return current();
}

bool ready (const juce::String& packId)
{
    const auto* p = current().find (packId);
    if (p == nullptr || p->checking || p->unusable > 0)
        return false;
    for (const auto& f : p->files)
        if (! f.verified)
            return false;
    return true;
}

juce::File fileFor (const juce::String& packId, const juce::String& path)
{
    if (const auto* p = current().find (packId))
        if (const auto* f = p->file (path); f != nullptr && f->verified)
            return p->dir.getChildFile (path);
    return {};
}

bool rescanAsync (std::function<void()> onDone)
{
    current();
    auto& st = state();
    bool expected = false;
    if (! st.scanning.compare_exchange_strong (expected, true))
        return false;
    startWorker (Mode::Force, std::move (onDone));
    return true;
}

bool scanning()
{
    return state().scanning.load();
}

void ensureChecked()
{
    auto& st = state();
    bool expected = false;
    if (current().checking() && st.scanning.compare_exchange_strong (expected, true))
        startWorker (Mode::Full, {});
}

juce::Time lastScanTime()
{
    return juce::Time (state().lastScanMs.load());
}

juce::String pluginVersion()
{
    return VIBEFORGE_VERSION;
}

int compareVersions (const juce::String& a, const juce::String& b)
{
    const auto pa = juce::StringArray::fromTokens (a.trim(), ".", "");
    const auto pb = juce::StringArray::fromTokens (b.trim(), ".", "");
    for (int i = 0; i < juce::jmax (pa.size(), pb.size()); ++i)
    {
        const int x = i < pa.size() ? pa[i].getIntValue() : 0;
        const int y = i < pb.size() ? pb[i].getIntValue() : 0;
        if (x != y)
            return x < y ? -1 : 1;
    }
    return 0;
}

juce::String sha256 (const juce::File& file, const std::atomic<bool>* cancel)
{
    return hashFile (file, [cancel] { return cancel != nullptr && cancel->load(); });
}

juce::String sha256 (const void* data, size_t size)
{
   #if VF_JUCE_SHA256
    return juce::SHA256 (data, size).toHexString();
   #else
    CC_SHA256_CTX ctx;
    CC_SHA256_Init (&ctx);
    const auto* bytes = static_cast<const unsigned char*> (data);
    for (size_t done = 0; done < size;)
    {
        const auto n = std::min (kHashChunk, size - done);
        CC_SHA256_Update (&ctx, bytes + done, (CC_LONG) n);
        done += n;
    }
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256_Final (digest, &ctx);
    return hex (digest);
   #endif
}

juce::String summary (const Snapshot& s)
{
    juce::StringArray items;
    for (const auto& p : s.packs)
    {
        juce::StringArray parts;
        if (p.styles > 0) parts.add (juce::String (p.styles) + (p.styles == 1 ? " style" : " styles"));
        if (p.kits > 0) parts.add (juce::String (p.kits) + (p.kits == 1 ? " kit" : " kits"));
        if (p.grooves > 0) parts.add (juce::String (p.grooves) + (p.grooves == 1 ? " groove" : " grooves"));
        if (p.checking) parts.add ("checking files");
        if (p.unusable > 0) parts.add (juce::String (p.unusable) + (p.unusable == 1 ? " file skipped" : " files skipped"));
        items.add (p.name + " " + p.version + (parts.isEmpty() ? juce::String() : " (" + parts.joinIntoString (", ") + ")"));
    }
    return items.isEmpty() ? juce::String ("No packs installed") : items.joinIntoString (", ");
}

#if VIBEFORGE_TESTS
const Snapshot& scanNowForTests (bool force)
{
    current();
    auto& st = state();
    {
        std::lock_guard<std::mutex> lock (st.scanLock);
        scanLocked (force ? Mode::Force : Mode::Full, nullptr);
    }
    return current();
}
#endif

} // namespace vf::packs
