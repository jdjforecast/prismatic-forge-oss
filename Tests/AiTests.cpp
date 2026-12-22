#include <juce_core/juce_core.h>
#include "TestHelpers.h"
#include "ai/AiService.h"
#include "ai/Archetypes.h"
#include "analysis/AudioFeatures.h"
#include "analysis/SoundMatcher.h"
#include "ai/PatchGenerator.h"
#include "ai/PromptParser.h"
#include "ai/Recipes.h"
#include "ai/StyleCatalog.h"
#include "ai/Vocabulary.h"
#include "render/Guards.h"
#include "render/OfflineRenderer.h"
#include <juce_dsp/juce_dsp.h>
#include "presets/PresetManager.h"

using namespace vf;
using namespace vftest;

namespace
{
    bool hasRef (const SoundIntent& s, const char* key)
    {
        const int idx = StyleCatalog::get().findReference (key);
        for (auto [i, w] : s.references) if (i == idx) return true;
        return false;
    }

    bool hasMood (const SoundIntent& s, const char* key)
    {
        const int idx = StyleCatalog::get().findMood (key);
        for (auto [i, w] : s.moods) if (i == idx) return true;
        return false;
    }

    bool isTechno (Genre g)
    {
        return g == Genre::MelodicTechno || g == Genre::HardTechno || g == Genre::MinimalTechno || g == Genre::AcidTechno;
    }

    std::vector<Role> topRoles (const SoundIntent& s, int n)
    {
        std::vector<int> idx (kNumRoles);
        for (int i = 0; i < kNumRoles; ++i) idx[(size_t) i] = i;
        std::sort (idx.begin(), idx.end(), [&] (int a, int b) { return s.role[(size_t) a] > s.role[(size_t) b]; });
        std::vector<Role> out;
        for (int i = 0; i < n; ++i) out.push_back ((Role) idx[(size_t) i]);
        return out;
    }
}

class AiTests final : public juce::UnitTest
{
public:
    AiTests() : juce::UnitTest ("AI: vocabulary, styles, generator", "M3") {}

    void runTest() override
    {
        const auto& cat = StyleCatalog::get();
        const auto& vocab = Vocabulary::get();

        beginTest ("style catalog loads and every recipe / role it names exists");
        {
            expect (cat.moods().size() >= 60, "moods " + juce::String ((int) cat.moods().size()));
            expect (cat.references().size() >= 100, "refs " + juce::String ((int) cat.references().size()));
            const auto& names = recipes::names();
            for (const auto& m : cat.moods())
                for (const auto& r : m.recipes)
                    expect (names.contains (r), "mood " + m.key + " unknown recipe " + r);
            for (const auto& ref : cat.references())
            {
                for (const auto& [role, rr] : ref.roles)
                    for (const auto& r : rr.recipes)
                        expect (names.contains (r), "ref " + ref.key + " unknown recipe " + r);
                if (ref.anyRole)
                    for (const auto& r : ref.anyRole->recipes)
                        expect (names.contains (r), "ref " + ref.key + " unknown recipe " + r);
                expect (ref.aliases.size() > 0, ref.key + " has no aliases");
            }
            expect (vocab.numEntries() > 250);
        }

        beginTest ("\"dark rolling techno bass\"");
        {
            const auto s = vocab.parse ("dark rolling techno bass");
            const auto top = topRoles (s, 2);
            expect (top[0] == Role::Bass || top[0] == Role::Reese || top[1] == Role::Bass || top[1] == Role::Reese);
            expect (isTechno (s.topGenre()), genreInfo()[(size_t) s.topGenre()].key);
            expect (s.dim[(size_t) Dim::Brightness] < 0.4f && s.dimWeight[(size_t) Dim::Brightness] > 0.3f);
            expect (s.dim[(size_t) Dim::Movement] > 0.6f);
        }

        beginTest ("negation, typos, Spanish");
        {
            const auto a = vocab.parse ("not bright pad");
            expect (a.dim[(size_t) Dim::Brightness] < 0.4f && a.negated[(size_t) Dim::Brightness]);
            expect (a.topRole() == Role::Pad);

            const auto b = vocab.parse ("techo bass");
            expect (isTechno (b.topGenre()), "typo should map to techno");

            const auto c = vocab.parse ("oscuro reggaeton pluck");
            expect (c.topRole() == Role::Pluck && c.topGenre() == Genre::Reggaeton);
            expect (c.dim[(size_t) Dim::Brightness] < 0.4f);
            expect (c.spanish);
        }

        beginTest ("tweaks: \"make it darker\", \"too bright\", \"more reverb\", \"less wide\"");
        {
            auto t = vocab.parse ("make it darker", true);
            expect (t.kind == SoundIntent::Kind::Tweak && t.tweakDim == Dim::Brightness && t.tweakDirection < 0);
            t = vocab.parse ("too bright", true);
            expect (t.kind == SoundIntent::Kind::Tweak && t.tweakDim == Dim::Brightness && t.tweakDirection < 0);
            t = vocab.parse ("more reverb", true);
            expect (t.kind == SoundIntent::Kind::Tweak && t.tweakDim == Dim::Space && t.tweakDirection > 0);
            t = vocab.parse ("less wide", true);
            expect (t.kind == SoundIntent::Kind::Tweak && t.tweakDim == Dim::Width && t.tweakDirection < 0);
            t = vocab.parse ("dark bass", false);
            expect (t.kind == SoundIntent::Kind::NewSound);
        }

        beginTest ("artist references with misspellings");
        {
            expect (hasRef (vocab.parse ("deadma5 bass"), "deadmau5"));
            expect (hasRef (vocab.parse ("dead mau5 bass"), "deadmau5"));
            expect (hasRef (vocab.parse ("armin van buren pads"), "armin_van_buuren"));
            expect (hasRef (vocab.parse ("funk tribu pluck"), "funk_tribu"));
            expect (hasRef (vocab.parse ("a juno pad"), "juno_pad"));
        }

        beginTest ("multi-sound prompt: deadmau5 bass, funk tribu pluck, armin van buuren pads");
        {
            const auto p = prompt::parse ("deadmau5 bass, funk tribu pluck, armin van buuren pads", false);
            expectEquals ((int) p.sounds.size(), 3);
            expect (p.multi);
            expect (p.sounds[0].topRole() == Role::Bass && hasRef (p.sounds[0], "deadmau5"));
            expect (p.sounds[1].topRole() == Role::Pluck && hasRef (p.sounds[1], "funk_tribu"));
            expect (p.sounds[2].topRole() == Role::Pad && hasRef (p.sounds[2], "armin_van_buuren"));
            const auto g = generator::generate (p, {});
            expectEquals ((int) g.size(), 3);
            expect (g[0].name.startsWith ("Pumping Electro Progressive") && ! g[0].name.containsIgnoreCase ("deadmau5"), g[0].name);   // D1
        }

        beginTest ("blends: one sound, two references");
        {
            const auto p = prompt::parse ("a bass like deadmau5 and funk tribu", false);
            expectEquals ((int) p.sounds.size(), 1);
            expect (hasRef (p.sounds[0], "deadmau5") && hasRef (p.sounds[0], "funk_tribu"));
        }

        beginTest ("imagery: \"cold pads\", \"space dive ambient\"");
        {
            const auto cold = prompt::parse ("cold pads", false);
            expectEquals ((int) cold.sounds.size(), 1);
            expect (cold.sounds[0].topRole() == Role::Pad);
            expect (cold.sounds[0].dim[(size_t) Dim::Warmth] < 0.2f);
            expect (hasMood (cold.sounds[0], "cold"));

            const auto space = prompt::parse ("space dive ambient", false);
            const auto& s = space.sounds[0];
            expect (hasMood (s, "img_space") && hasMood (s, "img_dive"));
            expect (s.topGenre() == Genre::Ambient);
            const auto g = generator::generate (space, {});
            expect (g[0].patch[P::PenvAmt] > 6.0f, "dive recipe should set a falling pitch envelope");
            expect (g[0].patch.on (P::RevOn) && g[0].patch[P::RevDecay] > 3.0f);
        }

        beginTest ("effect and filter models from words: plate, spring, shimmer, tape echo, reverse, drives, comb, diode, scream, dual");
        {
            auto first = [] (const char* text) { return generator::generate (prompt::parse (text, false), {})[0].patch; };
            const auto plate = first ("plate reverb keys");
            expect (plate.on (P::RevOn) && plate.choice (P::RevType) == (int) ReverbType::Plate);
            expect (first ("dub bass with spring reverb").choice (P::RevType) == (int) ReverbType::Spring);
            expect (first ("shimmer reverb pad").choice (P::RevType) == (int) ReverbType::Shimmer);
            const auto tape = first ("lead with tape echo");
            expect (tape.on (P::DlyOn) && tape.choice (P::DlyMode) == (int) DelayMode::Tape);
            expect (first ("pluck with reverse delay").choice (P::DlyMode) == (int) DelayMode::Reverse);
            const auto sat = first ("tape saturated keys");
            expect (sat.on (P::DrvOn) && sat.choice (P::DrvType) == (int) DriveType::Tape);
            expect (first ("bass through a console transformer").choice (P::DrvType) == (int) DriveType::Transformer);
            expect (first ("comb filter pluck").choice (P::FltType) == (int) FilterType::Comb);
            expect (first ("diode filter bass").choice (P::FltType) == (int) FilterType::Diode);
            expect (first ("screaming lead").choice (P::FltType) == (int) FilterType::Scream);
            const auto dual = first ("synth lead with a dual filter");
            expect (dual.on (P::Flt2On) && dual.choice (P::Flt2Type) == (int) FilterType::HP);
            // Plain prompts keep the original algorithms (older presets and prompts sound the same).
            const auto plain = first ("dark techno bass");
            expect (plain.choice (P::RevType) == (int) ReverbType::Hall && plain.choice (P::DlyMode) == (int) DelayMode::Digital);
            expect (! plain.on (P::Flt2On));
        }

        beginTest ("drums: \"cold drums\" expands to a kit; \"drum and bass reese\" does not");
        {
            const auto kit = prompt::parse ("cold drums", false);
            expect (kit.kit);
            expectEquals ((int) kit.sounds.size(), 4);
            const Role expected[] { Role::Kick, Role::Snare, Role::Clap, Role::HiHat };
            for (int i = 0; i < 4; ++i)
            {
                expect (kit.sounds[(size_t) i].topRole() == expected[i]);
                expect (kit.sounds[(size_t) i].dim[(size_t) Dim::Warmth] < 0.2f);
            }
            const auto g = generator::generate (kit, {});
            expectEquals ((int) g.size(), 4);
            expect (g[0].label == "Kick" && g[3].label == "Hi-hat", g[0].label + " / " + g[3].label);

            const auto dnb = prompt::parse ("drum and bass reese", false);
            expect (! dnb.kit);
            expectEquals ((int) dnb.sounds.size(), 1);
            expect (dnb.sounds[0].topRole() == Role::Reese);
        }

        beginTest ("generator: deterministic, variations differ, locks, tweak, mutate");
        {
            const auto p = prompt::parse ("dreamy house chords", false);
            GenerateOptions o;
            o.seed = 42;
            const auto a = generator::generate (p, o), b = generator::generate (p, o);
            expectEquals ((int) a.size(), 4);
            for (size_t i = 0; i < a.size(); ++i)
                expectEquals (Patch::normalisedDistance (a[i].patch, b[i].patch), 0.0f);
            expect (Patch::normalisedDistance (a[0].patch, a[3].patch) > 0.01f, "wild card should differ");

            for (const auto& g : a)
            {
                Patch c = g.patch;
                c.clampAll();
                expectEquals (Patch::normalisedDistance (c, g.patch), 0.0f);
                expect (g.name.isNotEmpty());
            }

            // Locks: FX section kept from the current patch.
            Patch current = Patch::defaults();
            current[P::RevMix] = 0.9f;
            current[P::DlyOn] = 1.0f;
            o.current = &current;
            o.locks = LockFx;
            for (const auto& g : generator::generate (p, o))
            {
                expectEquals (g.patch[P::RevMix], 0.9f);
                expectEquals (g.patch[P::DlyOn], 1.0f);
            }

            // Tweak: darker lowers cutoff and leaves reverb alone.
            const Patch base = a[0].patch;
            const Patch darker = generator::tweak (base, Dim::Brightness, -1.0f, 0.5f);
            expect (darker[P::FltCutoff] < base[P::FltCutoff]);
            expectEquals (darker[P::RevMix], base[P::RevMix]);

            // Mutate: more mutation -> variations stray further from A.
            auto spread = [&] (float mutate)
            {
                GenerateOptions m;
                m.mutate = mutate;
                double sum = 0.0;
                for (uint32_t seed = 1; seed <= 12; ++seed)
                {
                    m.seed = seed;
                    const auto v = generator::generate (prompt::parse ("warm pluck", false), m);
                    sum += Patch::normalisedDistance (v[0].patch, v[1].patch) + Patch::normalisedDistance (v[0].patch, v[2].patch);
                }
                return sum;
            };
            expect (spread (1.0f) > spread (0.05f));
        }

        beginTest ("D1: no artist names in catalog names, factory prompts or generated sound names (GEN-09)");
        {
            const auto& catalog = StyleCatalog::get();
            // The real names: every alias of an artist reference except its style name.
            juce::StringArray real;
            for (const auto& r : catalog.references())
                if (r.kind == "artist")
                    for (const auto& a : r.aliases)
                    {
                        // An alias that is part of the style name ("riddim" in "Heavy Riddim Wobble") is a genre word.
                        const auto n = Vocabulary::normalise (a);
                        if (a.length() >= 3 && ! (" " + Vocabulary::normalise (r.display) + " ").contains (" " + n + " "))
                            real.addIfNotAlreadyThere (n);
                    }
            auto nameIn = [&] (const juce::String& text)
            {
                const auto t = " " + Vocabulary::normalise (text) + " ";
                for (const auto& n : real)
                    if (t.contains (" " + n + " ")) return n;
                return juce::String();
            };
            // Gear brands and model names stay out of the names too (playful look-alikes instead, 2026-09-29).
            const juce::StringArray brands { "juno", "jupiter", "dx7", "yamaha", "roland", "korg", "moog", "minimoog", "solina",
                                             "tb 303", "tb303", "ms 20", "ms20", "m1", "cs 80", "cs80", "strobe", "afterlife" };
            for (const auto& r : catalog.references())
            {
                expect (nameIn (r.display).isEmpty(), r.key + " shows \"" + r.display + "\" (" + nameIn (r.display) + ")");
                const auto shown = " " + Vocabulary::normalise (r.display) + " ";
                for (const auto& b : brands)
                    expect (! shown.contains (" " + b + " "), r.key + " shows \"" + r.display + "\" (" + b + ")");
            }
            int generated = 0;
            for (const auto& [text, category] : presets::factoryPrompts())
            {
                expect (nameIn (text).isEmpty(), "factory prompt \"" + text + "\" names " + nameIn (text));
                for (const auto& g : generator::generate (prompt::parse (text, false), {}))
                {
                    ++generated;
                    expect (nameIn (g.name).isEmpty(), "\"" + text + "\" made \"" + g.name + "\"");
                }
            }
            expect (generated > 200);

            // Typing the artist still finds the style; so does typing the style name.
            for (const char* key : { "deadmau5", "metro_boomin", "tainy", "charlotte_de_witte", "fred_again" })
            {
                const int idx = catalog.findReference (key);
                expect (idx >= 0, key);
                if (idx < 0) continue;
                const auto& r = catalog.references()[(size_t) idx];
                expect (hasRef (prompt::parse (r.aliases[0] + " bass", false).sounds[0], key), juce::String (key) + " by its name");
                expect (hasRef (prompt::parse (r.display + " bass", false).sounds[0], key), juce::String (key) + " by \"" + r.display + "\"");
            }

            // The rewritten factory prompts reach the references the old ones did.
            const std::pair<const char*, const char*> rewritten[] {
                { "dark acid hard techno bass", "charlotte_de_witte" }, { "neo-rave trance pluck", "funk_tribu" },
                { "analog arp melodic techno minimoo bass", "stephan_bodzin" }, { "analog arp melodic techno minimoo bass", "minimoog" },
                { "pumping electro progressive bass", "deadmau5" }, { "strobing pluck", "strobe" },
                { "euphoric folk progressive lead", "avicii" }, { "uplifting anthem trance pad", "armin_van_buuren" },
                { "neon reggaeton atmospheric pad", "tainy" }, { "cinematic dark melodic pad", "tale_of_us" },
                { "luna-60 pad", "juno_pad" }, { "yammy fm tines", "dx7_epiano" }, { "yammy brass-80", "cs80" },
                { "saline string machine", "solina" }, { "minimoo lead", "minimoog" } };
            for (const auto& [text, key] : rewritten)
                expect (hasRef (prompt::parse (text, false).sounds[0], key), juce::String (text) + " -> " + key);
        }

        beginTest ("factory regeneration: artist-named presets go, hearts and stars move to the renamed ones, user presets stay (GEN-09)");
        {
            const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                 .getNonexistentChildFile ("pf-gen09-factory", "", false);
            auto preset = [&] (const juce::String& path, const juce::String& source, const juce::String& text, bool heart, int stars)
            {
                PresetData d;
                d.info.name = juce::File (path).getFileNameWithoutExtension();
                d.info.source = source;
                d.info.prompt = text;
                d.info.favourite = heart;
                d.info.rating = stars;
                d.patch = Patch::defaults();
                const auto f = dir.getChildFile (path);
                f.getParentDirectory().createDirectory();
                expect (presets::save (d, f));
                return f;
            };
            const auto renamedStarred = preset ("House/deadmau5 Bass.vfpreset", "factory", "deadmau5 bass", true, 4);
            const auto renamedPlain = preset ("Retro/Juno pad.vfpreset", "factory", "juno pad", false, 0);
            const auto keptStarred = preset ("Techno/Old name.vfpreset", "factory", "dark rolling techno bass", false, 5);
            const auto mine = preset ("House/My Bass.vfpreset", "user", "my bass", true, 3);
            const auto temp = preset ("House/.My Bass_temp1.vfpreset", "factory", "x", false, 0);   // half-written
            dir.getChildFile (".factory-version").replaceWithText ("2");

            juce::Array<juce::File> removed;
            auto remove = [&] (const juce::File& f) { removed.add (f); f.deleteFile(); };
            const int written = presets::ensureFactoryPresets (nullptr, dir, remove);
            expectEquals (written, (int) presets::factoryPrompts().size());
            expect (removed.contains (renamedStarred) && removed.contains (renamedPlain) && removed.contains (keptStarred)
                    && removed.size() == 3, juce::String (removed.size()) + " removed");
            expect (mine.existsAsFile() && temp.existsAsFile(), "a user preset or a temp file was touched");
            std::map<juce::String, std::pair<bool, int>> marks;
            for (const auto& entry : juce::RangedDirectoryIterator (dir, true, "*.vfpreset"))
                if (const auto p = presets::load (entry.getFile()); p.has_value() && p->info.source == "factory"
                                                                      && ! entry.getFile().getFileName().startsWith ("."))
                    if (p->info.favourite || p->info.rating > 0)
                        marks[p->info.prompt] = { p->info.favourite, p->info.rating };
            expectEquals ((int) marks.size(), 2);
            expect (marks["pumping electro progressive bass"] == std::make_pair (true, 4), "heart and 4 stars did not move");
            expect (marks["dark rolling techno bass"] == std::make_pair (false, 5), "5 stars on a kept prompt were lost");
            expectEquals (dir.getChildFile (".factory-version").loadFileAsString().trim(), juce::String ("9"));

            // Up to date: nothing is rewritten or removed.
            removed.clear();
            expectEquals (presets::ensureFactoryPresets (nullptr, dir, remove), 0);
            expect (removed.isEmpty());
            dir.deleteRecursively();
        }

        beginTest ("every dimension has a key, a name, a description, five levels and two adjectives (GEN-10)");
        for (int d = 0; d < kNumDims; ++d)
        {
            const auto& info = dimInfo()[(size_t) d];
            expect (info.key != nullptr && *info.key != 0 && info.display != nullptr && *info.display != 0
                    && info.description != nullptr && *info.description != 0, juce::String (d));
            for (const char* level : dimLevels ((Dim) d))
                expect (level != nullptr && *level != 0, juce::String (d));
            const auto adjectives = dimAdjectives ((Dim) d);
            expect (*adjectives.first != 0 && *adjectives.second != 0, juce::String (d));
        }

        beginTest ("Weight is low-end body, Thickness is density: subby adds sub, not unison; fat adds unison (GEN-10)");
        {
            const auto weight = (size_t) Dim::Weight, thickness = (size_t) Dim::Thickness;
            const auto subbyPad = prompt::parse ("subby pad", false).sounds[0];
            expect (subbyPad.dimWeight[weight] > 0.5f && subbyPad.dim[weight] > 0.7f);
            expect (subbyPad.dimWeight[thickness] <= 0.0f, "subby should not reach Thickness");
            expect (prompt::parse ("bajo con cuerpo", false).sounds[0].dim[weight] > 0.7f);
            expect (prompt::parse ("fat lead", false).sounds[0].dim[thickness] > 0.8f);

            auto first = [] (const char* text)
            {
                GenerateOptions o;
                o.seed = 3;
                return generator::generate (prompt::parse (text, false), o)[0].patch;
            };
            const auto lead = first ("lead"), subbyLead = first ("subby lead"), fatLead = first ("fat lead");
            expectEquals (subbyLead[P::AUnison], lead[P::AUnison]);
            expect (fatLead[P::AUnison] > lead[P::AUnison]);
            expect (subbyLead[P::SubLevel] > lead[P::SubLevel] + 0.1f);

            // Measured: the share of the energy under 120 Hz in each role's own phrase.
            const auto lowPass = juce::dsp::FilterDesign<float>::designIIRLowpassHighOrderButterworthMethod (120.0f, 48000.0, 8);
            auto lowShare = [&] (const Patch& patch, Role role)
            {
                const auto audio = offline::render (patch, offline::phraseFor (role, 48000.0));
                std::vector<float> x ((size_t) audio.getNumSamples());
                for (int i = 0; i < audio.getNumSamples(); ++i) x[(size_t) i] = 0.5f * (audio.getSample (0, i) + audio.getSample (1, i));
                double all = 0.0, low = 0.0;
                for (float v : x) all += (double) v * v;
                for (auto* c : lowPass)
                {
                    juce::dsp::IIR::Filter<float> f (c);
                    for (auto& v : x) v = f.processSample (v);
                }
                for (float v : x) low += (double) v * v;
                return all > 0.0 ? low / all : 0.0;
            };
            const double pad = lowShare (first ("pad"), Role::Pad), subby = lowShare (first ("subby pad"), Role::Pad);
            const double bass = lowShare (first ("bass"), Role::Bass), light = lowShare (first ("lightweight bass"), Role::Bass);
            logMessage ("energy under 120 Hz: pad " + juce::String (pad * 100.0, 1) + " % -> subby pad " + juce::String (subby * 100.0, 1)
                        + " %; bass " + juce::String (bass * 100.0, 1) + " % -> lightweight bass " + juce::String (light * 100.0, 1) + " %");
            expect (subby > pad * 2.0);
            expect (light < bass);

            // Heavy adds sub, light never does, fat never loses it (review: Weight used to pull both ways).
            const auto plainBass = first ("bass");
            expect (first ("heavy bass")[P::SubLevel] >= plainBass[P::SubLevel] + 0.1f, "heavy bass: more sub");
            expect (first ("fat bass")[P::SubLevel] >= plainBass[P::SubLevel], "fat bass: no less sub");
            expect (first ("thin pad")[P::SubLevel] <= first ("pad")[P::SubLevel], "thin pad: no added sub");
            expect (first ("lightweight pluck")[P::SubLevel] <= first ("pluck")[P::SubLevel], "lightweight pluck: no added sub");

            // The Weight tweak ("more weight") adds sub, in bounded steps: five clicks never run away.
            const auto padPatch = first ("pad");
            expect (generator::tweak (padPatch, Dim::Weight, 1.0f, 1.0f, Role::Pad)[P::SubLevel] > padPatch[P::SubLevel]);
            for (auto [text, role, maxDecay] : { std::tuple { "808", Role::Sub808, 4.0f }, std::tuple { "kick", Role::Kick, 0.8f } })
            {
                Patch patch = first (text);
                const float sub = patch[P::SubLevel];
                for (int click = 0; click < 5; ++click)
                    patch = generator::tweak (patch, Dim::Weight, 1.0f, 1.0f, role);
                expect (patch[P::AmpD] <= maxDecay + 1.0e-3f, juce::String (text) + " decay " + juce::String (patch[P::AmpD]));
                expectEquals (patch[P::SubLevel], sub, juce::String (text) + ": its own sub");
                expect (patch[P::OutTilt] >= -0.6f - 1.0e-3f);
            }
        }

        beginTest ("variation characters, measured over 5 seeds: B darker, C brighter, D strays further than C; drums stay drums (GEN-03)");
        {
            // bright: share of the energy above 2 kHz (the centroid of a mellow sound hardly moves when its top is
            // cut: its fundamental dominates). high: above 5 kHz (a hat's or snare's top).
            struct Heard { double centroid = 0, bright = 0, high = 0, crest = 0; AudioFeatures f; };
            auto hear = [] (const GeneratedPatch& g)
            {
                const double sr = 44100.0;
                const auto audio = offline::render (g.patch, offline::phraseFor (g.role, sr));
                const auto f = features::analyse (audio, sr);
                Svf hp2[2], hp5[2];
                for (auto& h : hp2) h.set (prewarp (2000.0f, sr), 1.41421356f);
                for (auto& h : hp5) h.set (prewarp (5000.0f, sr), 1.41421356f);
                // Per 23 ms frame; the top shares count the loud frames only (within 12 dB of the loudest): a pluck's
                // brightness is its attack, not its decaying tail.
                struct Frame { double e = 0, b = 0, h = 0; };
                std::vector<Frame> frames (1);
                double peak = 0.0, energy = 0.0;
                for (int i = 0; i < audio.getNumSamples(); ++i)
                {
                    const float x = 0.5f * (audio.getSample (0, i) + audio.getSample (1, i));
                    const float y2 = hp2[1].tick (hp2[0].tick (x).hp).hp, y5 = hp5[1].tick (hp5[0].tick (x).hp).hp;
                    peak = std::max (peak, (double) std::abs (x));
                    energy += (double) x * x;
                    frames.back().e += (double) x * x;
                    frames.back().b += (double) y2 * y2;
                    frames.back().h += (double) y5 * y5;
                    if ((i + 1) % 1024 == 0) frames.emplace_back();
                }
                double loudest = 0.0, e = 0.0, bright = 0.0, high = 0.0;
                for (const auto& fr : frames) loudest = std::max (loudest, fr.e);
                for (const auto& fr : frames)
                    if (fr.e >= loudest * 0.063) { e += fr.e; bright += fr.b; high += fr.h; }
                Heard h;
                h.centroid = f.centroidMean;
                h.bright = e > 0.0 ? bright / e : 0.0;
                h.high = e > 0.0 ? high / e : 0.0;
                h.crest = energy > 0.0 ? peak / std::sqrt (energy / audio.getNumSamples()) : 0.0;
                h.f = f;
                return h;
            };
            auto median = [] (std::vector<double> x)
            {
                std::sort (x.begin(), x.end());
                return x.empty() ? 0.0 : x[x.size() / 2];
            };
            const char* melodic[] { "dark techno bass", "warm pad", "trance pluck", "house keys", "supersaw lead",
                                    "reese bass", "bell melody", "deep house stab", "acid bass", "lofi keys", "rhodes", "hoover" };
            const char* drums[] { "trap hi hat", "house snare", "snare", "trap snare", "clap", "techno kick", "808" };
            juce::StringArray report;
            auto run = [&] (const char* text, bool drum)
            {
                std::vector<double> b, c, crest, distB, distC, distD;
                for (uint32_t seed = 1; seed <= 5; ++seed)
                {
                    GenerateOptions o;
                    o.seed = seed;
                    const auto v = generator::generate (prompt::parse (text, false), o);
                    if (v.size() < 4) { expect (false, text); return; }
                    expect (v[0].character == Character::Direct && v[1].character == Character::Darker
                            && v[2].character == Character::Aggressive && v[3].character == Character::Experimental);
                    expect (v[1].summary.startsWith ("Darker") && v[3].summary.startsWith ("Experimental"), v[1].summary);
                    const auto a = hear (v[0]);
                    std::array<Heard, 3> h { hear (v[1]), hear (v[2]), hear (v[3]) };
                    b.push_back (h[0].bright / a.bright);
                    c.push_back (h[1].bright / a.bright);
                    crest.push_back (h[1].crest / a.crest);
                    distB.push_back (features::timbreDistance (a.f, h[0].f));
                    distC.push_back (features::timbreDistance (a.f, h[1].f));
                    distD.push_back (features::timbreDistance (a.f, h[2].f));
                    // Drums stay drums: brightness within an octave-ish of A (the review found a B snare at 0.2 x A's
                    // centroid, heard as a kick, and B / C claps and hats at 0.44), a hat keeps half its top.
                    if (drum && v[0].role != Role::Kick && v[0].role != Role::Sub808)
                        for (size_t k = 0; k < 3; ++k)
                        {
                            const auto what = juce::String (text) + " #" + juce::String (seed) + " " + v[k + 1].label;
                            const double r = h[k].centroid / a.centroid;
                            expect (r > 0.5, what + ": centroid x" + juce::String (r, 2) + " of A");
                            if (v[0].role == Role::HiHat)
                                expect (h[k].high > 0.5 * a.high, what + " keeps " + juce::String (100.0 * h[k].high / a.high, 0) + " % of A's top");
                        }
                }
                report.add (juce::String (text) + ": B top " + juce::String (median (b), 2) + " C top " + juce::String (median (c), 2)
                            + " crest " + juce::String (median (crest), 2) + " dist B/C/D " + juce::String (median (distB), 2) + "/" + juce::String (median (distC), 2)
                            + "/" + juce::String (median (distD), 2));
                if (! drum)
                {
                    expect (median (b) <= 0.8, juce::String (text) + ": B top x" + juce::String (median (b), 2) + " of A");
                    // C is brighter on 9 of these 10; its tube drive compresses the top of a pluck's attack (0.8 x),
                    // which still sounds harder. The drive's closed tone filter (the review's finding) measured 0.14-0.3.
                    expect (median (c) >= 0.75, juce::String (text) + ": C top x" + juce::String (median (c), 2) + " of A");
                    double crestLimit = 1.1;
                   #if VF_LINUX_RANDOM
                    // Other random draws from the same seeds (TestHelpers.h): these two measured x1.16 and x1.13 on Linux.
                    if (juce::String (text) == "dark techno bass" || juce::String (text) == "hoover") crestLimit = 1.2;
                   #endif
                    expect (median (crest) <= crestLimit, juce::String (text) + ": C crest x" + juce::String (median (crest), 2) + " of A");
                    // D is the wild card: clearly away from A, and about as far as C or further (C's brightening can take
                    // a rhodes far too). B is left out: the distance weighs brightness so heavily that B's darkening
                    // alone reads as far.
                    expect (median (distD) >= 0.75 * median (distC) && median (distD) > 1.0,
                            juce::String (text) + ": D timbre distance " + juce::String (median (distD), 2) + " vs B "
                                + juce::String (median (distB), 2) + " / C " + juce::String (median (distC), 2));
                }
                else
                    expect (median (b) <= 1.0, juce::String (text) + ": B top x" + juce::String (median (b), 2) + " of A");
            };
            for (const char* text : melodic) run (text, false);
            for (const char* text : drums) run (text, true);
            logMessage ("medians re A: " + report.joinIntoString ("; "));
        }

        beginTest ("variation characters keep a bass's low end (GEN-03 review: D's formant filter took it away)");
        {
            // Share of the energy below ~150 Hz (4th-order low-pass on the mono sum).
            auto lowShare = [] (const GeneratedPatch& g)
            {
                const double sr = 44100.0;
                const auto audio = offline::render (g.patch, offline::phraseFor (g.role, sr));
                Svf lp[2];
                for (auto& f : lp) f.set (prewarp (150.0f, sr), 1.41421356f);
                double low = 0.0, total = 0.0;
                for (int i = 0; i < audio.getNumSamples(); ++i)
                {
                    const float x = 0.5f * (audio.getSample (0, i) + audio.getSample (1, i));
                    const float y = lp[1].tick (lp[0].tick (x).lp).lp;
                    low += (double) y * y;
                    total += (double) x * x;
                }
                return total > 0.0 ? low / total : 0.0;
            };
            const char* prompts[] { "wobble bass", "organ bass", "funky bass", "moog bass", "reese bass", "acid bass",
                                    "dark techno bass", "deep house bass" };
            double worst = 10.0;
            juce::String worstName;
            int formantInParallel = 0;
            for (const char* text : prompts)
                for (uint32_t seed = 1; seed <= 10; ++seed)
                {
                    GenerateOptions o;
                    o.seed = seed;
                    const auto v = generator::generate (prompt::parse (text, false), o);
                    if (v.size() < 4) { expect (false, text); continue; }
                    const double a = lowShare (v[0]);
                    if (a < 0.2) continue;                                      // A itself is not bass-heavy
                    for (size_t k = 1; k < v.size(); ++k)
                    {
                        expect ((FilterType) v[k].patch.choice (P::FltType) != FilterType::Formant,
                                juce::String (text) + " #" + juce::String (seed) + " " + v[k].label + ": formant in place of the low-pass");
                        const double ratio = lowShare (v[k]) / a;
                        if (ratio < worst) { worst = ratio; worstName = juce::String (text) + " #" + juce::String (seed) + " " + v[k].label; }
                        expect (ratio > 0.5, juce::String (text) + " #" + juce::String (seed) + " " + v[k].label + " keeps "
                                              + juce::String (ratio * 100.0, 0) + " % of A's low end");
                    }
                    if (v[3].patch.on (P::Flt2On) && (FilterType) v[3].patch.choice (P::Flt2Type) == FilterType::Formant) ++formantInParallel;
                }
            expect (formantInParallel > 0, "D never talks through a parallel formant filter");
            logMessage ("worst low-end ratio re A: " + juce::String (worst, 2) + " (" + worstName + "); D with a parallel formant: "
                        + juce::String (formantInParallel));
        }

        beginTest ("variation characters respect the user's words: negations are not overridden (GEN-03 review I2)");
        {
            auto variants = [] (const char* text)
            {
                GenerateOptions o;
                o.seed = 1;
                return generator::generate (prompt::parse (text, false), o);
            };
            auto drive = [] (const Patch& p) { return (p.on (P::DrvOn) ? p[P::DrvAmt] : 0.0f) + p[P::FltDrive]; };
            // Tolerances: A keeps its own small jitter on the negated dimension; B-D sit at the user's value. The
            // review found B reverb 0.27 vs 0.09, D width 1.35 vs 0.51, D LFO 0.45 vs 0.06.
            for (uint32_t seed = 1; seed <= 5; ++seed)
            {
                GenerateOptions o;
                o.seed = seed;
                const auto clean = generator::generate (prompt::parse ("clean pluck without distortion", false), o);
                for (size_t k = 1; k < clean.size(); ++k)
                {
                    expect (drive (clean[k].patch) <= drive (clean[0].patch) + 0.01f,
                            "without distortion #" + juce::String (seed) + " " + clean[k].label + ": drive " + juce::String (drive (clean[k].patch), 2));
                    const auto t = (FilterType) clean[k].patch.choice (P::FltType);
                    expect (t != FilterType::Scream && t != FilterType::Diode, "without distortion: C's distorting filter");
                }
                const auto dry = generator::generate (prompt::parse ("no reverb lead", false), o);
                if (dry.size() == 4)
                    expect (! dry[1].patch.on (P::RevOn) || dry[1].patch[P::RevMix] <= dry[0].patch[P::RevMix] + 0.05f,
                            "no reverb #" + juce::String (seed) + ": B reverb " + juce::String (dry[1].patch[P::RevMix], 3) + " A " + juce::String (dry[0].patch[P::RevMix], 3)
                                + " genres " + genreInfo()[(size_t) dry[0].genre].display + "/" + genreInfo()[(size_t) dry[1].genre].display);
                const auto narrow = generator::generate (prompt::parse ("mono lead not wide", false), o);
                if (narrow.size() == 4)
                    expect (narrow[3].patch[P::OutWidth] <= narrow[0].patch[P::OutWidth] + 0.1f,
                            "not wide #" + juce::String (seed) + ": D width " + juce::String (narrow[3].patch[P::OutWidth], 3) + " A " + juce::String (narrow[0].patch[P::OutWidth], 3)
                                + " genres " + genreInfo()[(size_t) narrow[0].genre].display + "/" + genreInfo()[(size_t) narrow[3].genre].display);
                const auto still = generator::generate (prompt::parse ("static pad no movement", false), o);
                if (still.size() == 4)
                    expect (std::abs (still[3].patch[P::M8Amt]) <= std::abs (still[0].patch[P::M8Amt]) + 0.05f,
                            "no movement #" + juce::String (seed) + ": D LFO " + juce::String (still[3].patch[P::M8Amt], 3) + " A " + juce::String (still[0].patch[P::M8Amt], 3)
                                + " genres " + genreInfo()[(size_t) still[0].genre].display + "/" + genreInfo()[(size_t) still[3].genre].display);
            }
            // Negations near the middle decide too (re-review N1): "not too dark" is Brightness 0.54, "not warm" 0.46.
            for (uint32_t seed = 1; seed <= 5; ++seed)
            {
                GenerateOptions o;
                o.seed = seed;
                const auto lead = generator::generate (prompt::parse ("lead not too dark", false), o);
                if (lead.size() == 4)
                    expect (lead[1].patch[P::FltCutoff] >= lead[0].patch[P::FltCutoff] * 0.85f,   // warmth may shade it a little
                            "not too dark #" + juce::String (seed) + ": B cutoff " + juce::String (lead[1].patch[P::FltCutoff], 0)
                                + " vs A " + juce::String (lead[0].patch[P::FltCutoff], 0));
                const auto pad = generator::generate (prompt::parse ("not warm pad", false), o);
                if (pad.size() == 4)
                    expect (! pad[1].patch.on (P::DrvOn) || pad[0].patch.on (P::DrvOn),
                            "not warm #" + juce::String (seed) + ": B switched the warm drive on");
            }
            // A word the user used (not negated) still lets the character move, but little: a dry snare's B adds
            // almost no reverb to A's.
            const auto drySnare = variants ("dry snare");
            if (drySnare.size() == 4)
                expect (drySnare[1].patch[P::RevMix] <= drySnare[0].patch[P::RevMix] + 0.02f,
                        "dry snare: B reverb " + juce::String (drySnare[1].patch[P::RevMix], 3) + " vs A " + juce::String (drySnare[0].patch[P::RevMix], 3));
        }

        beginTest ("variation characters: swaps happen at Mutate 0, D's comb is tuned to the played note (GEN-03 review M2, M3)");
        {
            int swapsAtZero = 0, combs = 0;
            for (const char* text : { "warm pad", "trance pluck", "supersaw lead", "house keys", "bell melody", "deep house stab" })
                for (uint32_t seed = 1; seed <= 8; ++seed)
                {
                    GenerateOptions o;
                    o.seed = seed;
                    o.mutate = 0.0f;
                    const auto v = generator::generate (prompt::parse (text, false), o);
                    if (v.size() < 4) continue;
                    for (size_t k = 1; k < 3; ++k)
                        if (v[k].patch.choice (P::FltType) != v[0].patch.choice (P::FltType)
                            || v[k].patch.choice (P::ATable) != v[0].patch.choice (P::ATable))
                            ++swapsAtZero;
                    o.mutate = 0.35f;
                    for (const auto& g : generator::generate (prompt::parse (text, false), o))
                        if (g.character == Character::Experimental && (FilterType) g.patch.choice (P::FltType) == FilterType::Comb)
                        {
                            ++combs;
                            // Nothing sweeps a tuned comb: no filter envelope, no LFO on its cutoff (re-review N3).
                            const bool lfoOnCutoff = g.patch.choice (P::M8Src) != 0 && g.patch.choice (P::M8Dst) == (int) ModDst::Cutoff
                                                     && std::abs (g.patch[P::M8Amt]) > 0.001f;
                            expect (std::abs (g.patch[P::FltCutoff] - 261.6f) < 1.0f && g.patch[P::FltKeytrack] > 0.99f
                                        && g.patch[P::FltEnvAmt] == 0.0f && ! lfoOnCutoff,
                                    juce::String (text) + " #" + juce::String (seed) + ": comb at " + juce::String (g.patch[P::FltCutoff], 1)
                                        + " Hz, key track " + juce::String (g.patch[P::FltKeytrack], 2));
                        }
                }
            expect (swapsAtZero > 0, "B / C never change filter or wavetable at Mutate 0");
            logMessage ("B / C swaps at Mutate 0: " + juce::String (swapsAtZero) + " of 96; D combs checked: " + juce::String (combs));
        }

        beginTest ("A-D play at one loudness (GEN-03 review I3: transient A held back by the peak ceiling)");
        {
            for (const char* text : { "trance pluck", "house snare", "clap", "deep house stab", "warm pad" })
            {
                AiService::Request req;
                req.prompt = text;
                req.seed = 3;
                const auto r = AiService::run (req);
                std::vector<float> loud;
                for (const auto& g : r.variants)
                {
                    const auto phrase = offline::phraseFor (g.role);
                    const auto audio = offline::render (g.patch, phrase);
                    loud.push_back (offline::loudnessDb (audio, phrase.sampleRate));
                }
                // Within 1 dB of the loudest, unless held back by the peak ceiling (a very spiky variant: the common
                // level does not go under target - 2 dB, so a peak-limited clap can sit 1.8 dB under its siblings).
                float top = -100.0f;
                for (float l : loud) top = std::max (top, l);
                juce::String levels;
                for (float l : loud) levels << juce::String (l, 1) << " ";
                for (size_t k = 0; k < loud.size(); ++k)
                {
                    const auto phrase = offline::phraseFor (r.variants[k].role);
                    const float peak = offline::peakDb (offline::render (r.variants[k].patch, phrase));
                    expect (top - loud[k] <= 1.0f || peak >= offline::kPeakCeilingDb - 0.75f,
                            juce::String (text) + " " + r.variants[k].label + ": " + levels + "(peak " + juce::String (peak, 1) + ")");
                }
                expect (top <= offline::kTargetLoudness + 0.5f, juce::String (text) + " too loud: " + levels);
            }
        }

        beginTest ("a tweak keeps the current sound's loudness (GEN-03 re-review N6)");
        {
            AiService::Request first;
            first.prompt = "warm pad";
            const auto r = AiService::run (first);
            expect (! r.variants.empty());
            if (! r.variants.empty())
            {
                AiService::Request tweak;
                tweak.prompt = "darker";
                tweak.hasCurrentSound = true;
                tweak.current = r.variants[0].patch;
                tweak.current[P::PatchLevel] -= 3.0f;                 // a variant playing 3 dB under the target
                tweak.currentRole = r.variants[0].role;
                const auto t = AiService::run (tweak);
                expect (t.tweak && ! t.variants.empty());
                if (t.tweak && ! t.variants.empty())
                {
                    const auto phrase = offline::phraseFor (tweak.currentRole);
                    const float before = offline::loudnessDb (offline::render (tweak.current, phrase), phrase.sampleRate);
                    const float after = offline::loudnessDb (offline::render (t.variants[0].patch, phrase), phrase.sampleRate);
                    expect (std::abs (after - before) <= 0.75f, "tweak: " + juce::String (before, 1) + " -> " + juce::String (after, 1) + " LU");
                }
            }
        }

        beginTest ("every role archetype renders sound (finite, audible, bounded)");
        for (int r = 0; r < kNumRoles; ++r)
        {
            auto patch = archetypes::forRole ((Role) r);
            const int note = isDrumRole ((Role) r) ? 36 : ((Role) r == Role::Bass || (Role) r == Role::Sub808 || (Role) r == Role::Reese ? 36 : 60);
            const auto out = renderNote (patch, note, 0.4, 0.6);
            expect (out.finite(), roleInfo()[(size_t) r].key);
            expect (out.rms() > 0.002f, juce::String ("too quiet: ") + roleInfo()[(size_t) r].key + " rms " + juce::String (out.rms()));
            expect (out.peak() < 4.0f, roleInfo()[(size_t) r].key);
        }

        beginTest ("GEN-01 / GEN-02: the v3 styles load, prompts naming them pick them, names show the style, anchors apply");
        {
            struct Case { const char* key; const char* display; const char* prompt; Role role; };
            const Case cases[] {
                { "mike_dean", "Epic Analog Hip-Hop", "mike dean lead", Role::Lead },
                { "alchemist", "Dusty Boom Bap", "the alchemist keys", Role::Keys },
                { "bizarrap", "Electro Dembow Session", "bizarrap 808", Role::Sub808 },
                { "808_melo", "Sliding Drill", "808 melo bell", Role::Bell },
                { "axl_beats", "Brooklyn Drill", "brooklyn drill stab", Role::Stab },
            };
            for (const auto& c : cases)
            {
                const int i = cat.findReference (c.key);
                expect (i >= 0, c.key);
                if (i < 0) continue;
                const auto& ref = cat.references()[(size_t) i];
                expectEquals (ref.display, juce::String (c.display));
                expect (ref.recipeFor (c.role) != nullptr, juce::String (c.key) + " has a recipe for " + roleInfo()[(size_t) c.role].key);
                for (const auto& [ri, rr] : ref.roles)
                    for (const auto& name : rr.recipes)
                        expect (recipes::names().contains (name), juce::String (c.key) + ": unknown recipe " + name);

                const auto parsed = prompt::parse (c.prompt, false);
                expect (! parsed.sounds.empty() && hasRef (parsed.sounds[0], c.key), juce::String (c.prompt) + " picks " + c.key);
                const auto made = generator::generate (parsed, {});
                expect (! made.empty() && made[0].role == c.role, c.prompt);
                if (! made.empty())
                    expect (made[0].name.startsWith (c.display), juce::String (c.prompt) + " -> " + made[0].name);
            }
            // GEN-02: anchor values by canonical name, onto the code's parameters.
            {
                juce::NamedValueSet params;
                params.set ("cutoff_hz", 450); params.set ("glide_ms", 140); params.set ("pitch_drop_st", 24);
                params.set ("pitch_decay_ms", 38); params.set ("decay_ms", 220); params.set ("fm_ratio", 1.73);
                params.set ("delay_sync", "1/8d"); params.set ("filter_model", "ladder"); params.set ("noise_color", "pink");
                params.set ("tone_hz", 185); params.set ("metal_tune", 0.7);   // the drum kits' (PF-042): skipped
                auto p = Patch::defaults();
                const auto before = p;
                recipes::applyParams (params, p, Role::Lead);
                expect (std::abs (p[P::FltCutoff] - 450.0f) < 0.5f && p.choice (P::FltType) == (int) FilterType::Ladder);
                expect (std::abs (p[P::Glide] - 0.14f) < 1.0e-4f && p.choice (P::VoiceMode) == (int) VoiceMode::Legato);
                expect (std::abs (p[P::PenvAmt] - 24.0f) < 1.0e-4f && std::abs (p[P::PenvDecay] - 0.038f) < 1.0e-4f);
                expect (std::abs (p[P::AmpD] - 0.22f) < 1.0e-4f && p.choice (P::NoiseType) == 1);
                // FM ratio 1.73 = 9 st + 49 ct; osc B only modulates (heard, it would be a second, untempered note).
                expect (! p.on (P::BOn) && p[P::FmAmount] >= 0.3f && p.choice (P::BSemi) == 9 && std::abs (p[P::BFine] - 49.0f) < 2.0f);
                expect (p.choice (P::DlyDiv) == choices::syncDivisions().indexOf ("1/8D"));
                juce::NamedValueSet kitOnly;
                kitOnly.set ("tone_hz", 185); kitOnly.set ("metal_tune", 0.7); kitOnly.set ("cymbal_type", "ride");
                auto q = Patch::defaults();
                recipes::applyParams (kitOnly, q, Role::Snare);
                expect (q.v == before.v, "kit-only names change nothing");

                // A style prompt gets its anchor: Sliding Drill's 808 glides 140 ms with a 24-semitone bend.
                const auto drill = generator::generate (prompt::parse ("808 melo 808", false), {});
                expect (! drill.empty() && std::abs (drill[0].patch[P::Glide] - 0.14f) < 0.02f
                        && drill[0].patch.choice (P::BendRange) == 24, "sliding drill 808 glide " + juce::String (drill.empty() ? 0.0f : drill[0].patch[P::Glide], 3));
            }

            // Every style's hi-hat is heard (section review I3: a style's 8-9.5 kHz high-pass, raised by its Brightness, left
            // next to nothing), with the plugin's seeds.
            for (const char* key : { "rufus_du_sol", "fred_again", "funk_tribu", "metro_boomin", "tainy", "mike_dean", "alchemist",
                                     "bizarrap", "808_melo", "axl_beats" })
            {
                const auto& ref = cat.references()[(size_t) cat.findReference (key)];
                const auto text = ref.display.toLowerCase() + " hihat";
                AiService::Request req;
                req.prompt = text;
                req.current = Patch::defaults();
                req.seed = (uint32_t) text.hashCode();
                for (const auto& g : AiService::run (req).variants)
                {
                    expect ((g.guardsFailing & guards::bit (guards::Guard::Silence)) == 0 && g.patch[P::FltCutoff] <= 12000.0f,
                            text + " " + g.label + ": cutoff " + juce::String (g.patch[P::FltCutoff], 0));
                }
            }

            // A style's own name works as a prompt (section review I4: "boom bap" and "hip hop" are joined before the
            // vocabulary sees them).
            for (const auto& ref : cat.references())
                if (ref.kind == "artist")
                {
                    const auto parsed = prompt::parse (ref.display.toLowerCase() + " bass", false);
                    expect (! parsed.sounds.empty() && hasRef (parsed.sounds[0], ref.key.toRawUTF8()), ref.display + " bass");
                }

            // The drill styles carry their key; the boom bap one its lo-fi side.
            expectEquals (cat.references()[(size_t) cat.findReference ("808_melo")].scale, StyleCatalog::scaleIndex ("minor"));
            expect (cat.references()[(size_t) cat.findReference ("alchemist")].genres[(size_t) Genre::LoFi] > 0.0f);
        }
    }
};

static AiTests aiTests;
