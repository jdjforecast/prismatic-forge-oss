// F-02: packs and expansion packs - manifest, SHA-256, skipped files, kits / grooves / styles from packs, indices that
// stay put, large files checked on a worker, and a set that names a pack kit that is not installed.
#include "packs/Packs.h"
#include "theory/Pattern.h"
#include "ai/PromptParser.h"
#include <juce_events/juce_events.h>

using namespace vf;

namespace
{
    juce::String kitJson (const juce::String& id, const juce::String& name, float startHz = 180.0f)
    {
        return R"({ "schemaVersion": 1, "kitId": ")" + id + R"(", "name": ")" + name + R"(",
                    "kick": { "startHz": )" + juce::String (startHz) + R"(, "endHz": 50 }, "snare": {}, "hat": {}, "perc": {} })";
    }

    juce::String grooveJson (const juce::String& id)
    {
        return R"({ "schemaVersion": 1, "grooveId": ")" + id + R"(", "name": "Pack Groove", "swingPercent": 56,
                    "steps": [ { "index": 0, "velocity": 1.0 }, { "index": 3, "velocity": 0.5, "microTimingMs": 4 } ] })";
    }

    juce::String stylesJson (const juce::String& key, const juce::String& display)
    {
        return R"({ "moods": [ { "key": ")" + key + R"(", "display": ")" + display + R"(", "dims": { "bright": 0.8 } } ] })";
    }

    struct Fixture
    {
        juce::TemporaryFile root { "packtests" };
        juce::File base = root.getFile();
        packs::Folders folders { base.getChildFile ("Packs"), base.getChildFile ("Expansions"),
                                 base.getChildFile ("styles.user.json"), base.getChildFile (".pack-hashes.json") };

        Fixture() { base.createDirectory(); folders.packs.createDirectory(); folders.expansions.createDirectory(); }
        ~Fixture() { base.deleteRecursively(); }

        static void write (const juce::File& f, const juce::String& text)
        {
            f.getParentDirectory().createDirectory();
            f.replaceWithText (text);
        }

        // A manifest listing `files` (relative paths inside `dir`) with their real hashes, plus `extra` JSON fields.
        static void manifest (const juce::File& dir, const juce::String& id, const juce::StringArray& files,
                              const juce::String& extra = R"("licences": [ { "name": "Our own engine renders" } ])")
        {
            juce::StringArray entries;
            for (const auto& f : files)
            {
                const auto sha = packs::sha256 (dir.getChildFile (f));
                entries.add (R"({ "path": ")" + f + R"(", "sha256": ")" + sha + R"(" })");
            }
            write (dir.getChildFile ("manifest.json"),
                   R"({ "schemaVersion": 1, "id": ")" + id + R"(", "name": ")" + dir.getFileName() + R"(", "version": "1.0",
                        "files": [ )" + entries.joinIntoString (", ") + " ]" + (extra.isNotEmpty() ? ", " + extra : juce::String()) + " }");
        }
    };

    const packs::Skipped* skippedFor (const packs::Snapshot& s, const juce::String& pack, const juce::String& file = {})
    {
        for (const auto& k : s.skipped)
            if (k.pack == pack && (file.isEmpty() || k.file == file))
                return &k;
        return nullptr;
    }

    int indexOfKit (const packs::Snapshot& s, const juce::String& id)
    {
        for (size_t i = 0; i < s.kits.size(); ++i)
            if (s.kits[i].id == id) return (int) i;
        return -1;
    }
}

class PackTests final : public juce::UnitTest
{
public:
    PackTests() : juce::UnitTest ("Packs (F-02)", "Prismatic") {}

    void runTest() override
    {
        const auto before = packs::current().generation;   // TestMain's empty folders: built-ins only

        beginTest ("SHA-256 and version order");
        {
            expectEquals (packs::sha256 ("abc", 3), juce::String ("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
            expectEquals (packs::sha256 ("", 0), juce::String ("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));

            // Known digests (Python's hashlib) around the 56 / 64-byte padding steps, from memory and from a file.
            juce::TemporaryFile temp { "sha256" };
            const auto file = temp.getFile();
            const auto check = [&] (const juce::MemoryBlock& data, const char* digest)
            {
                expect (file.deleteFile() && file.create().wasOk());   // (replaceWithData leaves no file for empty data)
                expect (data.isEmpty() || file.appendData (data.getData(), data.getSize()));
                expectEquals (packs::sha256 (data.getData(), data.getSize()), juce::String (digest));
                expectEquals (packs::sha256 (file), juce::String (digest));
            };
            const auto letters = [] (size_t n) { juce::MemoryBlock m (n); m.fillWith ('a'); return m; };
            check ({}, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
            check (letters (55), "9f4390f8d30c2dd92ec9f095b65e2b9ae9b0a925a5258e241c9f1e910f734318");
            check (letters (56), "b35439a4ac6f0948b6d6f9e3c6af0f5f590ce20f1bde7090ef7970686ec6738a");
            check (letters (63), "7d3e74a05d7db15bce4ad9ec0658ea98e3f06eeecf16b4c6fff2da457ddc2f34");
            check (letters (64), "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb");
            check (letters (65), "635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0");
            check (letters (1000000), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
            juce::MemoryBlock big ((size_t) (2 << 20) + 13);   // files are read in 1 MB pieces
            for (size_t i = 0; i < big.getSize(); ++i)
                big[i] = (char) (unsigned char) (i % 251);
            check (big, "d4b84f165a592acd5d38c4d143104d24f5e5928dd81b13b38c64a53a6c0c01f9");
            const std::atomic<bool> cancel { true };
            expect (packs::sha256 (file, &cancel).isEmpty(), "cancelled: no digest");
            expect (file.deleteFile() && packs::sha256 (file).isEmpty(), "no file: no digest");

            expect (packs::compareVersions ("1.2", "1.10") < 0, "1.2 < 1.10");
            expect (packs::compareVersions ("0.2.0", "0.2") == 0);
            expect (packs::compareVersions ("1.0.1", "1.0") > 0);
        }

        beginTest ("no folders: the built-in kits, grooves and styles, nothing skipped");
        {
            const auto& s = packs::current();
            expectEquals ((int) s.kits.size(), (int) drums::builtInKits().size());
            expectEquals ((int) s.grooves.size(), (int) vibe::builtInGrooves().size());
            expect (s.packs.empty() && s.skipped.empty());
            expectEquals (packs::summary (s), juce::String ("No packs installed"));
            expect (! packs::ready ("ai"), "AI pack not installed");
            expect (packs::fileFor ("ai", "models/x.bin") == juce::File());
        }

        {
            Fixture fx;
            // An expansion without a file list: a kit, a groove and a style, each validated.
            const auto mine = fx.folders.expansions.getChildFile ("My Styles");
            Fixture::write (mine.getChildFile ("manifest.json"), R"({ "schemaVersion": 1, "id": "my_styles", "name": "My Styles", "version": "1.2" })");
            Fixture::write (mine.getChildFile ("drumkits/deep.json"), kitJson ("deep_kit", "Deep Kit"));
            Fixture::write (mine.getChildFile ("drumkits/bad.json"), kitJson ("bad_kit", "Bad", 99999.0f));
            Fixture::write (mine.getChildFile ("drumkits/clash.json"), kitJson ("trap_808", "Not Trap"));
            Fixture::write (mine.getChildFile ("grooves/push.json"), grooveJson ("pack_push"));
            Fixture::write (mine.getChildFile ("styles/moods.json"), stylesJson ("pack_glow", "Pack Glow"));
            Fixture::write (mine.getChildFile ("styles/broken.json"), R"({ "moods": [ { "display": "no key" } ] })");

            // A pack: every file listed with its hash, licences; one tampered, one unlisted, one outside the pack.
            const auto ai = fx.folders.packs.getChildFile ("AI");
            Fixture::write (ai.getChildFile ("models/tiny.bin"), "model bytes");
            Fixture::write (ai.getChildFile ("models/swapped.bin"), "original");
            Fixture::write (ai.getChildFile ("models/stray.bin"), "not listed");
            Fixture::write (ai.getChildFile ("README.md"), "notes are fine unlisted");
            Fixture::manifest (ai, "ai", { "models/tiny.bin", "models/swapped.bin", "../escape.bin" });
            Fixture::write (ai.getChildFile ("models/swapped.bin"), "tampered");

            // Whole packs skipped: no manifest, bad JSON, too new, no licences, the same id twice.
            Fixture::write (fx.folders.packs.getChildFile ("Empty/models/x.bin"), "x");
            Fixture::write (fx.folders.packs.getChildFile ("Broken/manifest.json"), "{ not json");
            const auto future = fx.folders.packs.getChildFile ("Future");
            Fixture::write (future.getChildFile ("a.bin"), "a");
            Fixture::manifest (future, "future", { "a.bin" }, R"("minPluginVersion": "99.0", "licences": [ { "name": "x" } ])");
            const auto nolic = fx.folders.packs.getChildFile ("NoLicence");
            Fixture::write (nolic.getChildFile ("a.bin"), "a");
            Fixture::manifest (nolic, "nolicence", { "a.bin" }, {});
            const auto twin = fx.folders.packs.getChildFile ("Twin");
            Fixture::write (twin.getChildFile ("a.bin"), "a");
            Fixture::manifest (twin, "ai", { "a.bin" });

            packs::setFolders (fx.folders);
            const auto& s = packs::scanNowForTests (false);

            beginTest ("an expansion's kit, groove and style join the built-in ones");
            {
                const auto* p = s.find ("my_styles");
                expect (p != nullptr && p->kits == 1 && p->grooves == 1 && p->styles == 1, "counts");
                const int k = drums::findKit ("deep_kit");
                expectEquals (k, (int) drums::builtInKits().size(), "appended after the built-in kits");
                expect (k >= 0 && s.kitSource[(size_t) k] == "My Styles");
                expectEquals (drums::findKit ("trap_808"), drums::findBuiltInKit ("trap_808"), "a built-in id stays built-in");
                expect (vibe::findGroove ("pack_push") >= (int) vibe::builtInGrooves().size());
                expect (StyleCatalog::get().findMood ("pack_glow") >= 0, "the pack's mood is in the catalog");
                expect (packs::summary (s).contains ("My Styles 1.2 (1 style, 1 kit, 1 groove, 3 files skipped)"), packs::summary (s));
            }

            beginTest ("invalid content is skipped with its reason; the rest of the pack works");
            {
                const auto* bad = skippedFor (s, "My Styles", "drumkits/bad.json");
                expect (bad != nullptr && bad->reason.contains ("startHz"), bad != nullptr ? bad->reason : "not skipped");
                const auto* clash = skippedFor (s, "My Styles", "drumkits/clash.json");
                expect (clash != nullptr && clash->reason.contains ("built-in"));
                const auto* broken = skippedFor (s, "My Styles", "styles/broken.json");
                expect (broken != nullptr && broken->reason.contains ("no key"));
            }

            beginTest ("a pack's files: hash checked, tampered / unlisted / outside skipped");
            {
                const auto* p = s.find ("ai");
                expect (p != nullptr && p->dir == ai, "the first folder with id ai wins");
                expect (packs::fileFor ("ai", "models/tiny.bin") == ai.getChildFile ("models/tiny.bin"));
                expect (packs::fileFor ("ai", "models/swapped.bin") == juce::File(), "a tampered file is not handed out");
                const auto* swapped = skippedFor (s, "AI", "models/swapped.bin");
                expect (swapped != nullptr && swapped->reason.contains ("SHA-256"));
                expect (skippedFor (s, "AI", "models/stray.bin") != nullptr, "unlisted file listed");
                expect (skippedFor (s, "AI", "README.md") == nullptr, "documents need no listing");
                const auto* escape = skippedFor (s, "AI", "../escape.bin");
                expect (escape != nullptr && escape->reason.contains ("inside"));
                expect (! packs::ready ("ai"), "not ready: a file it lists is tampered");
                expect (s.find ("ai")->unusable == 2, "tampered + outside the pack");
            }

            beginTest ("whole packs skipped: no manifest, bad JSON, too new, no licences, duplicate id");
            {
                expect (skippedFor (s, "Empty") != nullptr && skippedFor (s, "Empty")->reason == "no manifest.json");
                expect (skippedFor (s, "Broken") != nullptr && skippedFor (s, "Broken")->reason.contains ("JSON"));
                expect (skippedFor (s, "Future") != nullptr && skippedFor (s, "Future")->reason.contains ("99.0"));
                expect (skippedFor (s, "NoLicence") != nullptr && skippedFor (s, "NoLicence")->reason.contains ("licences"));
                expect (skippedFor (s, "Twin") != nullptr && skippedFor (s, "Twin")->reason.contains ("already installed"));
                expect (s.find ("future") == nullptr && s.find ("nolicence") == nullptr);
            }

            beginTest ("a rescan with nothing changed publishes nothing new");
            {
                const int gen = packs::current().generation;
                expectEquals (packs::scanNowForTests (true).generation, gen);
            }

            beginTest ("indices stay put: a removed pack's kit keeps its place, a new kit is appended");
            {
                const int deep = drums::findKit ("deep_kit");
                Fixture::write (mine.getChildFile ("drumkits/deep.json"), kitJson ("deep_kit", "Deep Kit", 120.0f));   // edited
                Fixture::write (mine.getChildFile ("drumkits/more.json"), kitJson ("more_kit", "More Kit"));
                const auto& s2 = packs::scanNowForTests (false);
                expect (s2.generation > s.generation, "changed content: a new snapshot");
                expectEquals (drums::findKit ("deep_kit"), deep, "same index");
                expect (std::abs (s2.kits[(size_t) deep].params.kick.startHz - 120.0f) < 1.0e-3f, "updated in place");
                expectEquals (drums::findKit ("more_kit"), deep + 1, "appended");
                mine.getChildFile ("drumkits/deep.json").deleteFile();
                const auto& s3 = packs::scanNowForTests (false);
                expectEquals (indexOfKit (s3, "deep_kit"), deep, "still listed for the session");
                expect (s3.kitSource[(size_t) deep].endsWith ("(removed)"), s3.kitSource[(size_t) deep]);
                expectEquals (indexOfKit (s3, "more_kit"), deep + 1);
                expect (s.kits.size() + 1 == s3.kits.size(), "older snapshots stay valid and unchanged");
            }

            beginTest ("styles.user.json wins over a pack's style with the same key");
            {
                Fixture::write (fx.folders.userStyles, stylesJson ("pack_glow", "Mine"));
                packs::scanNowForTests (false);
                const auto& cat = StyleCatalog::get();
                const int i = cat.findMood ("pack_glow");
                expect (i >= 0 && cat.moods()[(size_t) i].display == "Mine");
            }
        }

        beginTest ("style indices stay put across scans, and the prompt vocabulary learns the new ones");
        {
            Fixture fx;
            const auto zed = fx.folders.expansions.getChildFile ("Zed");
            Fixture::write (zed.getChildFile ("manifest.json"), R"({ "schemaVersion": 1, "id": "zed", "name": "Zed", "version": "1" })");
            Fixture::write (zed.getChildFile ("styles/zed.json"), stylesJson ("zed_glow", "Zed Glow"));
            packs::setFolders (fx.folders);
            packs::scanNowForTests (false);
            const int zedIndex = StyleCatalog::get().findMood ("zed_glow");
            expect (zedIndex >= 0);
            // A pack that sorts earlier adds two moods: zed_glow keeps its index.
            const auto acid = fx.folders.expansions.getChildFile ("Acid");
            Fixture::write (acid.getChildFile ("manifest.json"), R"({ "schemaVersion": 1, "id": "acid", "name": "Acid", "version": "1" })");
            Fixture::write (acid.getChildFile ("styles/acid.json"),
                            R"({ "moods": [ { "key": "acid_one", "display": "Acid One", "aliases": ["acidone"], "dims": { "bright": 0.9 } },
                                            { "key": "acid_two", "display": "Acid Two", "dims": { "bright": 0.1 } } ] })");
            packs::scanNowForTests (false);
            expectEquals (StyleCatalog::get().findMood ("zed_glow"), zedIndex, "same index after the scan");
            expect (StyleCatalog::get().findMood ("acid_one") > zedIndex, "new moods appended");
            // The vocabulary of the new snapshot knows the new mood's alias.
            const auto parsed = prompt::parse ("acidone pad", false);
            bool found = false;
            for (const auto& sound : parsed.sounds)
                for (const auto& [m, weight] : sound.moods)
                    found = found || (m >= 0 && StyleCatalog::get().moods()[(size_t) m].key == "acid_one");
            expect (found, "a mood a scan added is understood in a prompt");
        }

        beginTest ("a set naming a pack kit and groove that are not installed: plays Classic, keeps the ids, picks them up later");
        {
            Fixture fx;
            packs::setFolders (fx.folders);
            vibe::Sequencer seq;
            seq.drums.enabled = true;
            auto xml = vibe::toXml (seq);
            xml->getChildByName ("Drums")->setAttribute ("kit", "deep_kit");
            xml->setAttribute ("groove", "pack_push");
            juce::StringArray missing;
            const auto loaded = vibe::sequencerFromXml (*xml, &missing);
            expectEquals ((int) loaded.drums.kit, drums::findKit ("classic"), "Classic plays");
            expectEquals (loaded.drums.missingKit, juce::String ("deep_kit"));
            expectEquals ((int) loaded.grooveIndex, -1);
            expectEquals (missing.size(), 2, missing.joinIntoString (" | "));
            const auto saved = vibe::toXml (loaded);
            expectEquals (saved->getChildByName ("Drums")->getStringAttribute ("kit"), juce::String ("deep_kit"), "saved back by id");
            expectEquals (saved->getStringAttribute ("groove"), juce::String ("pack_push"));

            // Installed later: the next load finds them.
            const auto dir = fx.folders.expansions.getChildFile ("Deep");
            Fixture::write (dir.getChildFile ("manifest.json"), R"({ "schemaVersion": 1, "id": "deep", "name": "Deep", "version": "1" })");
            Fixture::write (dir.getChildFile ("drumkits/deep.json"), kitJson ("deep_kit", "Deep Kit"));
            Fixture::write (dir.getChildFile ("grooves/push.json"), grooveJson ("pack_push"));
            packs::scanNowForTests (false);
            const auto again = vibe::sequencerFromXml (*saved);
            expectEquals ((int) again.drums.kit, drums::findKit ("deep_kit"));
            expect (again.drums.missingKit.isEmpty() && again.missingGroove.isEmpty());
            expectEquals ((int) again.grooveIndex, vibe::findGroove ("pack_push"));
        }

        beginTest ("large files: the first use leaves them to a worker, which checks them and fills the hash cache");
        {
            Fixture fx;
            const auto sounds = fx.folders.packs.getChildFile ("Sounds");
            juce::MemoryBlock big (3 << 20);
            for (size_t i = 0; i < big.getSize(); ++i)
                static_cast<char*> (big.getData())[i] = (char) (i * 31u);
            sounds.getChildFile ("samples").createDirectory();
            sounds.getChildFile ("samples/piano.wav").replaceWithData (big.getData(), big.getSize());
            Fixture::manifest (sounds, "sounds", { "samples/piano.wav" }, R"("licences": [ { "name": "VCSL", "licence": "CC0-1.0" } ])");

            packs::setFolders (fx.folders);
            const auto& first = packs::current();                      // Quick: not hashed on this thread
            const auto* p = first.find ("sounds");
            expect (p != nullptr && p->checking, "checking on a worker");
            expect (! packs::ready ("sounds") || packs::current().generation != first.generation);
            for (int i = 0; i < 500 && packs::scanning(); ++i)
                juce::Thread::sleep (10);
            expect (! packs::scanning(), "worker finished");
            expect (packs::ready ("sounds"), "checked");
            expect (packs::fileFor ("sounds", "samples/piano.wav").existsAsFile());
            expect (fx.folders.hashCache.existsAsFile(), "hash cache written");

            // A new process (setFolders again): the cache knows the file, so the first use needs no worker.
            packs::setFolders (fx.folders);
            const auto& cached = packs::current();
            expect (cached.find ("sounds") != nullptr && ! cached.find ("sounds")->checking, "from the cache");
            expect (! packs::scanning());

            // The file changes (size or date): the cache no longer vouches for it.
            sounds.getChildFile ("samples/piano.wav").replaceWithText ("swapped");
            const auto& rescanned = packs::scanNowForTests (false);
            expect (skippedFor (rescanned, "Sounds", "samples/piano.wav") != nullptr, "changed file skipped");
            expect (! packs::ready ("sounds"));
        }

        // Back to TestMain's empty folders for the tests after this one.
        const auto none = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("vf-tests-no-packs");
        packs::setFolders ({ none.getChildFile ("Packs"), none.getChildFile ("Expansions"),
                             none.getChildFile ("styles.user.json"), none.getChildFile (".pack-hashes.json") });
        expect (packs::current().generation > before);
        expectEquals ((int) drums::kits().size(), (int) drums::builtInKits().size());
    }
};

static PackTests packTests;
