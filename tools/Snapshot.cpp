// Renders the editor (every tab) to PNG files for visual checks without opening a window.
// Usage: VibeForgeSnapshot <outputDir> [scale] [prompt] [sample file | demo | -] [vibe description]
#include "../Source/PluginEditor.h"
#include "../Source/PluginProcessor.h"
#include "../Source/ai/AiService.h"
#include "../Source/presets/PresetManager.h"
#include "../Source/ai/Vocabulary.h"
#include "../Source/analysis/SampleIO.h"
#include "../Source/render/OfflineRenderer.h"
#include "../Source/theory/VibeDescriber.h"
#include "../Source/packs/Packs.h"

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;

    if (argc > 1 && juce::String (argv[1]) == "--dump-fuzzy")
    {
        for (const auto& t : vf::Vocabulary::get().fuzzyTermList())
            std::printf ("%s\n", t.c_str());
        return 0;
    }

    if (argc > 1 && juce::String (argv[1]) == "--factory")
    {
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        std::printf ("root: %s\n", vf::presets::rootDir().getFullPathName().toRawUTF8());
        const int n = vf::presets::ensureFactoryPresets();
        std::printf ("factory presets written: %d in %.1f s\n", n, (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0);
        return 0;
    }

    // --scan-packs <folder>: runs the F-02 scanner on <folder>/Packs (every hash re-read, no cache) and prints what it
    // found as JSON, for pack builders' self-tests (tools/vocals/build_vocals_pack.py). Exit 0 when the scan finished.
    if (argc > 2 && juce::String (argv[1]) == "--scan-packs")
    {
        const auto base = juce::File::getCurrentWorkingDirectory().getChildFile (argv[2]);
        const auto cache = base.getChildFile (".scan-pack-hashes.json");
        cache.deleteFile();
        vf::packs::setFolders ({ base.getChildFile ("Packs"), base.getChildFile ("Expansions"),
                                 base.getChildFile ("styles.user.json"), cache });
        // Large files (samples, models) are hashed on a worker; wait for it (at most 120 s).
        for (int wait = 0; vf::packs::current().checking() && wait < 2400; ++wait)
            juce::Thread::sleep (50);
        const auto& s = vf::packs::current();
        juce::Array<juce::var> packs, skipped;
        for (const auto& p : s.packs)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", p.id);
            o->setProperty ("name", p.name);
            o->setProperty ("version", p.version);
            o->setProperty ("unusable", p.unusable);
            o->setProperty ("checking", p.checking);
            o->setProperty ("ready", vf::packs::ready (p.id));
            juce::Array<juce::var> files, licences;
            for (const auto& f : p.files)
            {
                auto* fo = new juce::DynamicObject();
                fo->setProperty ("path", f.path);
                fo->setProperty ("bytes", f.bytes);
                fo->setProperty ("verified", f.verified);
                fo->setProperty ("fileFor", vf::packs::fileFor (p.id, f.path) != juce::File());
                files.add (juce::var (fo));
            }
            for (const auto& l : p.licences)
            {
                auto* lo = new juce::DynamicObject();
                lo->setProperty ("name", l.name);
                lo->setProperty ("licence", l.licence);
                lo->setProperty ("ledger", l.ledger);
                licences.add (juce::var (lo));
            }
            o->setProperty ("files", files);
            o->setProperty ("licences", licences);
            packs.add (juce::var (o));
        }
        for (const auto& k : s.skipped)
        {
            auto* ko = new juce::DynamicObject();
            ko->setProperty ("pack", k.pack);
            ko->setProperty ("file", k.file);
            ko->setProperty ("reason", k.reason);
            skipped.add (juce::var (ko));
        }
        auto* out = new juce::DynamicObject();
        out->setProperty ("packs", packs);
        out->setProperty ("skipped", skipped);
        out->setProperty ("checking", s.checking());
        std::printf ("%s\n", juce::JSON::toString (juce::var (out), true).toRawUTF8());
        cache.deleteFile();
        return s.checking() ? 1 : 0;
    }

    // VF_SNAPSHOT_PACKS=<folder>: read Packs / Expansions from there instead of ~/Music/VibeForge (F-02 card checks).
    if (const auto packsBase = juce::SystemStats::getEnvironmentVariable ("VF_SNAPSHOT_PACKS", {}); packsBase.isNotEmpty())
    {
        const juce::File base (packsBase);
        vf::packs::setFolders ({ base.getChildFile ("Packs"), base.getChildFile ("Expansions"),
                                 base.getChildFile ("styles.user.json"), base.getChildFile (".pack-hashes.json") });
    }

    const juce::File outDir (argc > 1 ? juce::String (argv[1]) : juce::File::getCurrentWorkingDirectory().getFullPathName());
    const float scale = argc > 2 ? juce::String (argv[2]).getFloatValue() : 1.0f;
    outDir.createDirectory();

    VibeForgeProcessor processor;
    processor.setPlayConfigDetails (0, 2, 48000.0, 512);
    processor.prepareToPlay (48000.0, 512);

    // Optional: apply a generated sound from a prompt (argv[3]) directly to the parameters.
    if (argc > 3)
    {
        vf::AiService::Request req;
        req.prompt = juce::String (argv[3]);
        const auto result = vf::AiService::run (req);
        if (! result.variants.empty())
        {
            const auto& g = result.variants.front();
            for (const auto& s : vf::paramTable())
                if (auto* p = processor.getParam (s.index))
                    p->setValueNotifyingHost (s.normalise (g.patch[s.index]));
            processor.currentPresetName = g.name;
            std::printf ("generated: %s (%s)\n", g.name.toRawUTF8(), result.understanding.toRawUTF8());
        }
    }

    // Optional: argv[4] = audio file to load into the Sample page, or "demo" for a rendered reese.
    if (argc > 4 && juce::String (argv[4]) != "-")
    {
        vf::SampleDataPtr sample;
        if (juce::String (argv[4]) == "demo")
        {
            vf::AiService::Request req;
            req.prompt = "dark reese bass";
            const auto result = vf::AiService::run (req);
            vf::RenderSpec spec;
            spec.sampleRate = 44100.0;
            spec.seconds = 1.6;
            spec.notes.push_back ({ 0.0, 1.2, 36, 0.9f });
            sample = vf::sampleio::fromBuffer (vf::offline::render (result.variants.front().patch, spec), 44100.0, "demo_reese_C1");
        }
        else
        {
            juce::String error;
            sample = vf::sampleio::load (juce::File (juce::String (argv[4])), error);
            if (sample == nullptr)
                std::printf ("sample: %s\n", error.toRawUTF8());
        }
        processor.getSamples().adopt (sample);
        if (auto* p = processor.getParam (vf::P::SmpLevel))
            p->setValueNotifyingHost (vf::spec (vf::P::SmpLevel).normalise (0.5f));
        std::printf ("sample: %s\n", processor.getSamples().summary().toRawUTF8());
    }

    // Optional: VF_SNAPSHOT_MISSING_SAMPLE=<path>: restores a set whose sample can't be read (no data, file missing), so
    // SAMPLE shows the kept sample (FIX-06).
    if (const auto path = juce::SystemStats::getEnvironmentVariable ("VF_SNAPSHOT_MISSING_SAMPLE", {}); path.isNotEmpty())
    {
        juce::MemoryBlock state;
        processor.getStateInformation (state);
        if (auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize()))
        {
            xml->deleteAllChildElementsWithTagName ("Sample");
            auto* smp = xml->createNewChildElement ("Sample");
            smp->setAttribute ("name", juce::File (path).getFileNameWithoutExtension());
            smp->setAttribute ("file", path);
            juce::AudioProcessor::copyXmlToBinary (*xml, state);
            processor.setStateInformation (state.getData(), (int) state.getSize());
            std::printf ("missing sample: %s\n", processor.getUnreadableSample().has_value() ? "kept" : "not kept");
        }
    }

    // Optional: argv[5] = a vibe description applied to the Vibe page settings.
    if (argc > 5)
    {
        const auto d = vf::theory::describeVibe (juce::String (argv[5]));
        auto set = [&] (vf::P p, float v) { if (auto* prm = processor.getParam (p)) prm->setValueNotifyingHost (vf::spec (p).normalise (v)); };
        set (vf::P::VibeOn, 1.0f);
        set (vf::P::VibeKey, (float) d.key);
        set (vf::P::VibeScale, (float) (int) d.scale);
        set (vf::P::VibeChords, (float) d.chordMode);
        set (vf::P::VibeVoicing, (float) (int) d.voicing);
        if (d.patternStyle >= 0) { set (vf::P::PatStyle, (float) d.patternStyle); set (vf::P::PatOn, 1.0f); set (vf::P::PatSwing, d.swing); }
        processor.loadVibePattern (d.pattern);
        processor.vibeText = juce::String (argv[5]);
        std::printf ("vibe: %s\n", d.summary.toRawUTF8());
    }

    // Optional: VF_SNAPSHOT_KEYS=1..5 picks a keyboard size (PF-044), so its chord zone shows.
    if (const auto keys = juce::SystemStats::getEnvironmentVariable ("VF_SNAPSHOT_KEYS", {}); keys.isNotEmpty())
        if (auto* prm = processor.getParam (vf::P::ControllerKeys))
            prm->setValueNotifyingHost (vf::spec (vf::P::ControllerKeys).normalise ((float) keys.getIntValue()));
    processor.updateControllerProfile();

    // Play a chord so the scope and keyboard have something to show.
    juce::AudioBuffer<float> buffer (2, 512);
    for (int block = 0; block < 40; ++block)
    {
        juce::MidiBuffer midi;
        if (block == 0)
            for (int n : { 57, 60, 64 })
                midi.addEvent (juce::MidiMessage::noteOn (1, n, (juce::uint8) 100), 0);
        processor.processBlock (buffer, midi);
    }

    std::unique_ptr<juce::AudioProcessorEditor> editor (processor.createEditorAndMakeActive());
    auto* vfEditor = dynamic_cast<VibeForgeEditor*> (editor.get());
    if (vfEditor == nullptr)
        return 1;

    vfEditor->setSize (VibeForgeEditor::kBaseWidth, VibeForgeEditor::kBaseHeight);
    for (int tab = 0; tab < 7; ++tab)
    {
        vfEditor->selectTab (tab);
        const auto image = vfEditor->createComponentSnapshot (vfEditor->getLocalBounds(), true, scale);
        const auto file = outDir.getChildFile ("tab" + juce::String (tab) + ".png");
        file.deleteFile();
        juce::FileOutputStream out (file);
        juce::PNGImageFormat png;
        png.writeImageToStream (image, out);
        std::printf ("wrote %s\n", file.getFullPathName().toRawUTF8());
    }

    // VIBE as the sequencer (SEQ-1): each lane selected, then the Key & chords and Next chord pop-overs. Prints the grid
    // height and the drum row height (layout px at 1180 x 802; budgets: grid >= 200, drum rows >= 28).
    {
        vfEditor->selectTab (4);
        std::function<vf::ui::VibePage* (juce::Component&)> findPage = [&] (juce::Component& c) -> vf::ui::VibePage*
        {
            for (auto* child : c.getChildren())
            {
                if (auto* p = dynamic_cast<vf::ui::VibePage*> (child)) return p;
                if (auto* found = findPage (*child)) return found;
            }
            return nullptr;
        };
        if (auto* page = findPage (*vfEditor))
        {
            auto s = processor.getSequencer();
            s.drums = vf::vibe::makeDrumStyle (3, s.drums);
            s.drums.enabled = true;
            s.settings[1].enabled = true;                         // Bass on, through MIDI out (shows the amber label)
            s.settings[1].output = vf::vibe::LaneOutput::MidiOut;
            s.locked[1] = true;                                   // a locked lane
            processor.setSequencer (s);
            auto shoot = [&] (const juce::String& name)
            {
                const auto image = vfEditor->createComponentSnapshot (vfEditor->getLocalBounds(), true, scale);
                const auto file = outDir.getChildFile (name + ".png");
                file.deleteFile();
                juce::FileOutputStream out (file);
                juce::PNGImageFormat png;
                png.writeImageToStream (image, out);
                std::printf ("wrote %s\n", file.getFullPathName().toRawUTF8());
            };
            static const char* names[] { "vibe-chords", "vibe-bass", "vibe-arp", "vibe-free", "vibe-drums" };
            for (int lane = 0; lane < vf::ui::kLaneCount; ++lane)
            {
                page->selectLane (lane);
                const auto grid = page->laneEditor().gridBounds();
                if (lane == vf::ui::kDrumsLane)
                {
                    const auto area = page->laneEditor().drumEditorBounds();
                    std::printf ("layout: drum editor %d x %d px (chips + grid), drum grid %d x %d px, drum row %.1f px (budget >= 28)\n",
                                 area.getWidth(), area.getHeight(), grid.getWidth(), grid.getHeight(), (double) page->laneEditor().drumRowHeight());
                }
                else
                    std::printf ("layout: %s grid %d x %d px (budget >= 200 tall)\n", names[lane] + 5, grid.getWidth(), grid.getHeight());
                shoot (names[lane]);
            }

            // SEQ-4: the drum editor - a 2-bar pattern line on Perc (a LINE row: its hits where they play), a 75 % snare and a
            // 50 % hat, the Kick chip picked to paint; then the Text view; then a 64-step pattern (the step pages in the chip row).
            {
                const auto before = processor.getSequencer();
                auto s4 = before;
                const juce::String line ("<rim(5,12) rim(3,8)>");
                s4.drums.lineText[5] = line;
                s4.drums.lines[5] = vf::vibe::compileLine (line).line;
                s4.drums.chance[1][8] = 75;
                s4.drums.chance[3][10] = 50;
                processor.setSequencer (s4);
                page->selectLane (vf::ui::kDrumsLane);
                vfEditor->hideToast();
                auto& drumEditor = page->laneEditor().drumEditor();
                drumEditor.pick (0);
                shoot ("seq4-drum-editor");
                drumEditor.pick (-1);
                drumEditor.setTextView (true);
                shoot ("seq4-drum-text");
                drumEditor.setTextView (false);
                auto s64 = s4;
                for (int k = 16; k < 64; ++k)
                    for (int v = 0; v < vf::vibe::kDrumVoices; ++v)
                        s64.drums.vel[(size_t) v][(size_t) k] = s64.drums.vel[(size_t) v][(size_t) (k % 16)];
                s64.drums.length = 64;
                processor.setSequencer (s64);
                page->selectLane (vf::ui::kDrumsLane);
                std::printf ("layout: 64 steps: drum row %.1f px (budget >= 28)\n", (double) page->laneEditor().drumRowHeight());
                shoot ("seq4-drum-editor-64");
                processor.setSequencer (before);
            }

            page->selectLane (0);
            page->showPopOver ("keys");
            shoot ("vibe-keys-popover");
            page->showPopOver ("ideas");
            shoot ("vibe-ideas-popover");
            page->showPopOver ("feel");
            shoot ("vibe-feel-popover");
            page->showPopOver ("export");
            shoot ("vibe-export-popover");
            page->showPopOver ({});

            // SEQ-2: the Arp lane with its own sound (a copy of the main one), soloed with the drums; the keys play it.
            auto arpSound = processor.laneSoundFromMain();
            arpSound.name = "Glass Pluck";
            processor.setLaneSound (2, arpSound);
            processor.setLaneSolo (2, true);
            processor.setLaneSolo (vf::vibe::kDrumsLane, true);
            page->selectLane (2);
            shoot ("vibe-lane-sound");

            // SEQ-3: the Bass lane on its own sound with its quick controls (level, pan, macros), then its Sound menu with
            // two recent sounds, then Edit in SOUND - the SOUND page with the banner - and the VIBE page while it is open.
            processor.setLaneSolo (2, false);
            processor.setLaneSolo (vf::vibe::kDrumsLane, false);
            auto s3 = processor.getSequencer();
            s3.settings[1].output = vf::vibe::LaneOutput::Synth;
            processor.setSequencer (s3);
            auto bassSound = processor.laneSoundFromMain();
            bassSound.name = "Deep Rolling Bass";
            bassSound.role = "bass";
            bassSound.level = 0.8f;
            bassSound.pan = -0.2f;
            bassSound.patch[vf::P::MacroGrit] = 0.7f;
            processor.setLaneSound (1, bassSound);
            page->selectLane (1);
            vfEditor->hideToast();                       // the drums' toast from above would cover the sound row
            shoot ("vibe-lane-quick-controls");
            // SEQ-4: the tracks column with every kind of row - Bass and Arp with their own sounds (level and pan), Chords and
            // Free on the main sound ("Level: Main"), the drums' kit level.
            auto arpOwn = processor.laneSoundFromMain();
            arpOwn.name = "Glass Pluck";
            arpOwn.level = 1.4f;
            arpOwn.pan = 0.35f;
            processor.setLaneSound (2, arpOwn);
            auto s4t = processor.getSequencer();
            s4t.settings[2].enabled = true;
            processor.setSequencer (s4t);
            page->selectLane (2);
            vfEditor->hideToast();
            shoot ("seq4-tracks-column");
            processor.setLaneSound (2, {});
            page->selectLane (1);
            page->showPopOver ("sound");
            shoot ("vibe-lane-sound-menu");
            page->showPopOver ({});
            juce::String why;
            juce::MidiBuffer midiNone;
            if (processor.beginLaneEdit (1, &why))
            {
                processor.processBlock (buffer, midiNone);   // the audio thread holds the main sound
                processor.tickForTests();                // the lane's sound goes into the parameters
                vfEditor->selectTab (0);                 // (a tab change also shows the banner: no timer runs here)
                shoot ("edit-in-sound");
                vfEditor->selectTab (4);
                page->selectLane (1);                    // the sound row says it is open in SOUND
                shoot ("vibe-edit-in-sound-open");
                processor.endLaneEdit (false);
                processor.processBlock (buffer, midiNone);
                processor.tickForTests();
                vfEditor->selectTab (4);
            }
            else
                std::printf ("edit in SOUND refused: %s\n", why.toRawUTF8());
            page->selectLane (0);
            processor.setLaneSounds ({});
        }
    }

    vfEditor->showBrowser (true);
    {
        const auto image = vfEditor->createComponentSnapshot (vfEditor->getLocalBounds(), true, scale);
        const auto file = outDir.getChildFile ("browser.png");
        file.deleteFile();
        juce::FileOutputStream out (file);
        juce::PNGImageFormat png;
        png.writeImageToStream (image, out);
        std::printf ("wrote %s\n", file.getFullPathName().toRawUTF8());
    }
    vfEditor->showBrowser (false);

    editor.reset();
    return 0;
}
