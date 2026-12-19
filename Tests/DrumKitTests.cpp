// PF-042: built-in drum kits (SPEC 11.2): kit files, their validation, Auto per drum style, the kit in the saved set.
#include "TestHelpers.h"
#if ! VF_HEADLESS
#include "PluginProcessor.h"
#endif
#include "dsp/drums/DrumEngine.h"
#include "dsp/drums/Kits.h"
#include "theory/Pattern.h"

using namespace vf;
using namespace vf::drums;

namespace
{
    float renderPeak (Row row, const KitParams& kit, double sr)
    {
        DrumEngine e;
        e.prepare (sr);
        e.setKit (kit);
        e.trigger (row, 1.0f);
        std::vector<float> out ((size_t) (2.5 * sr), 0.0f);
        for (int pos = 0; pos < (int) out.size(); pos += 256)
            e.render (out.data() + pos, nullptr, std::min (256, (int) out.size() - pos));
        float peak = 0.0f;
        for (float x : out)
        {
            if (! std::isfinite (x)) return std::numeric_limits<float>::quiet_NaN();
            peak = std::max (peak, std::abs (x));
        }
        return peak;
    }

    juce::String kitJson (const juce::String& extraKick = {})
    {
        return R"({ "schemaVersion": 1, "kitId": "test_kit", "name": "Test",
                    "kick": { "startHz": 200, "endHz": 50)" + extraKick + R"( },
                    "snare": { "mode": "clap" }, "hat": {}, "perc": { "mode": "tom", "freqHz": 150 } })";
    }
}

class DrumKitTests final : public juce::UnitTest
{
public:
    DrumKitTests() : juce::UnitTest ("Drum kits (PF-042)", "Prismatic") {}

    void runTest() override
    {
        beginTest ("the built-in kits load: Classic first, the three SPEC kits, one per v3 style");
        {
            const auto& kits = builtInKits();
            expectEquals ((int) kits.size(), 14);
            expect (! kits.empty() && kits[0].id == "classic");
            if (! kits.empty())
            {
                const KitParams defaults;
                expect (std::abs (kits[0].params.kick.startHz - defaults.kick.startHz) < 1.0e-4f
                        && std::abs (kits[0].params.hat.openDecayMs - defaults.hat.openDecayMs) < 1.0e-4f, "Classic = the schema defaults");
            }
            juce::StringArray ids;
            for (const auto& k : kits)
            {
                expect (! ids.contains (k.id), "duplicate " + k.id);
                ids.add (k.id);
            }
            for (const char* id : { "trap_808", "dembow", "uk_garage", "dark_cinematic_trap", "sliding_drill", "dusty_boombap" })
                expect (findKit (id) >= 0, id);
            // D1: kits show style names, never an artist.
            for (const char* artist : { "Metro", "Boomin", "Tainy", "Alchemist", "Bizarrap", "808 Melo", "Axl", "Mike Dean", "Fred", "Tribu" })
                for (const auto& k : kits)
                    expect (! k.name.containsIgnoreCase (artist), k.name);
        }

        beginTest ("validation (SPEC 11.4): invalid files are refused with the reason, missing values take the defaults");
        {
            const auto ok = parseKit (kitJson());
            expect (ok.has_value());
            if (ok)
            {
                expect (std::abs (ok->params.kick.startHz - 200.0f) < 1.0e-4f && ok->params.snare.mode == SnareMode::Clap
                        && ok->params.perc.mode == PercMode::Tom && std::abs (ok->params.hat.hpHz - 7500.0f) < 1.0e-4f);
            }
            juce::String why;
            expect (! parseKit ("{ nope", &why) && why.isNotEmpty());
            expect (! parseKit (kitJson().replace ("\"schemaVersion\": 1", "\"schemaVersion\": 2"), &why), "schema version");
            expect (! parseKit (kitJson().replace ("test_kit", "Bad Id!"), &why), "kit id");
            expect (! parseKit (kitJson().replace ("\"hat\": {},", ""), &why) && why.contains ("hat"), why);
            expect (! parseKit (kitJson (", \"drive\": 1.5"), &why) && why.contains ("drive"), why);
            expect (! parseKit (kitJson().replace ("\"clap\"", "\"cowbell\""), &why) && why.contains ("mode"), why);
            expect (! parseKit (kitJson().replace ("\"startHz\": 200", "\"startHz\": 40"), &why), "start under end");
        }

        beginTest ("Auto: each drum style's kit");
        {
            const auto& styles = vibe::drumStyleNames();
            auto autoFor = [&] (const char* name) { return builtInKits()[(size_t) autoKitFor (styles.indexOf (name))].id; };
            expectEquals (autoFor ("Trap"), juce::String ("trap_808"));
            expectEquals (autoFor ("Drill"), juce::String ("sliding_drill"));
            expectEquals (autoFor ("Dembow"), juce::String ("dembow"));
            expectEquals (autoFor ("UK garage"), juce::String ("uk_garage"));
            expectEquals (autoFor ("Boom bap"), juce::String ("dusty_boombap"));
            expectEquals (autoFor ("Lo-fi"), juce::String ("dusty_boombap"));
            expectEquals (autoFor ("House"), juce::String ("classic"));
            expectEquals (autoFor ("Four on the floor"), juce::String ("classic"));
        }

        beginTest ("every kit plays every row at 44.1, 48 and 96 kHz: finite, audible, under 0 dBFS (SPEC 10.2)");
        for (const auto& k : builtInKits())
            for (double sr : { 44100.0, 48000.0, 96000.0 })
                for (int r = 0; r < kRows; ++r)
                {
                    const float peak = renderPeak ((Row) r, k.params, sr);
                    if (peak > 0.85f)
                        logMessage ("close to full scale: " + k.id + " row " + juce::String (r) + " at " + juce::String (sr) + ": " + juce::String (peak, 3));
                    expect (std::isfinite (peak) && peak < 1.0f && peak > 0.01f,
                            k.id + " row " + juce::String (r) + " at " + juce::String (sr) + ": peak " + juce::String (peak, 3));
                }

        beginTest ("the saved set keeps the kit by id; a set from before kits keeps the Classic sound");
        {
            vibe::Sequencer s;
            expectEquals ((int) s.drums.kit, -1, "a new lane is Auto");
            s.drums.kit = (int16_t) findKit ("dembow");
            auto xml = vibe::toXml (s);
            expectEquals (xml->getChildByName ("Drums")->getStringAttribute ("kit"), juce::String ("dembow"));
            expectEquals ((int) vibe::sequencerFromXml (*xml).drums.kit, findKit ("dembow"));

            s.drums.kit = -1;
            xml = vibe::toXml (s);
            expectEquals ((int) vibe::sequencerFromXml (*xml).drums.kit, -1);

            xml->getChildByName ("Drums")->removeAttribute ("kit");
            expectEquals ((int) vibe::sequencerFromXml (*xml).drums.kit, findKit ("classic"), "an older set: Classic, not Auto");
            xml->getChildByName ("Drums")->setAttribute ("kit", "a_missing_expansion_kit");
            expectEquals ((int) vibe::sequencerFromXml (*xml).drums.kit, findKit ("classic"));

            // A new style keeps the kit choice.
            s.drums.kit = (int16_t) findKit ("uk_garage");
            expectEquals ((int) vibe::makeDrumStyle (3, s.drums).kit, findKit ("uk_garage"));
        }

       #if ! VF_HEADLESS   // needs the processor (not in the headless build)
        beginTest ("the processor hands the lane's kit to the drum engine: its own, or Auto's for the style");
        {
            auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
            auto s = proc.getSequencer();
            s.drums = vibe::makeDrumStyle (vibe::drumStyleNames().indexOf ("Trap"), s.drums);
            s.drums.kit = -1;
            proc.setSequencer (s);
            expectEquals (proc.currentDrumKit(), findKit ("trap_808"));
            s.drums.kit = (int16_t) findKit ("dembow");
            proc.setSequencer (s);
            expectEquals (proc.currentDrumKit(), findKit ("dembow"));
        }
       #endif
    }
};

static DrumKitTests drumKitTests;
