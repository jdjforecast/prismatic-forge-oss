// ML-1: the role label on every VibeForgeDataset --recipe patch row (tools/DatasetPool.h). A factory sound carries the
// role it was generated for, an import its source library's category code; a sound whose role is not known is "unknown",
// never a guess. The pool file keeps the roles; a pool made before ML-1 loads with every role unknown.
#include "../tools/DatasetPool.h"

using namespace vf;

namespace
{
    juce::String classOf (int role) { return dataset::roleClasses()[(size_t) dataset::roleClassOf (role)]; }

    bool isFactoryPrompt (const juce::String& prompt)
    {
        for (const auto& entry : presets::factoryPrompts())
            if (entry.first == prompt) return true;
        return false;
    }

    bool samePatch (const Patch& a, const Patch& b)
    {
        return std::memcmp (a.v.data(), b.v.data(), sizeof (float) * (size_t) kNumParams) == 0;
    }

    juce::String previewSource (const juce::String& preview)
    {
        return "Analysed from the audio preview of \"" + preview + "\" (40% similar)";
    }
}

class DatasetTests final : public juce::UnitTest
{
public:
    DatasetTests() : juce::UnitTest ("Dataset role labels (ML-1)", "Prismatic") {}

    void runTest() override
    {
        beginTest ("factory sounds carry the role they were generated for");
        {
            const std::pair<const char*, const char*> cases[] {
                { "dark rolling techno bass", "bass" }, { "melodic techno lead with delay", "lead" },
                { "cosmic ambient pad", "pad" }, { "techy minimal pluck", "pluck" }, { "deep house rhodes keys", "keys" },
                { "wind texture", "fx" }, { "909 kick", "drum" } };
            for (const auto& [prompt, expected] : cases)
            {
                expect (isFactoryPrompt (prompt), prompt);
                const auto entries = dataset::factoryEntries (prompt, 1001);
                expect (! entries.empty(), prompt);
                for (const auto& e : entries)
                    expectEquals (classOf (e.role), juce::String (expected), prompt);
            }
        }

        beginTest ("an import carries its source's category code; without one its role is unknown");
        {
            PresetData d;
            d.info.role = "Bass";      // what the importer stores: the matcher's guess when the preview has no code
            d.info.source = previewSource ("BS Example Bass");
            expectEquals (classOf (dataset::importedRole (d)), juce::String ("bass"));
            d.info.source = previewSource ("PNO Example Piano");
            expectEquals (classOf (dataset::importedRole (d)), juce::String ("keys"));
            d.info.source = previewSource ("FX Example Riser");
            expectEquals (classOf (dataset::importedRole (d)), juce::String ("fx"));
            d.info.source = previewSource ("SY Example Saw");               // "Synth" names no role
            expectEquals (classOf (dataset::importedRole (d)), juce::String ("unknown"));
            d.info.source = previewSource ("Example Bass");                 // no category code: the role was guessed
            expectEquals (classOf (dataset::importedRole (d)), juce::String ("unknown"));
            d.info.source = previewSource ("GTR Example Nylon");                  // a category with no synth role
            expectEquals (classOf (dataset::importedRole (d)), juce::String ("unknown"));
            d.info.source = {};                                          // not an import from previews
            expectEquals (classOf (dataset::importedRole (d)), juce::String ("unknown"));
        }

        beginTest ("every generator role has a class; a row carries the class and the role");
        {
            for (int r = 0; r < kNumRoles; ++r)
                expect (dataset::roleClassOf (r) != dataset::kUnknownRoleClass, roleInfo()[(size_t) r].key);
            expectEquals (dataset::roleClassOf (-1), dataset::kUnknownRoleClass);
            expectEquals (dataset::roleClassOf (kNumRoles), dataset::kUnknownRoleClass);
            expectEquals (juce::String (dataset::roleClasses()[(size_t) dataset::kUnknownRoleClass]), juce::String ("unknown"));

            std::vector<float> labels { 0.5f };
            dataset::appendRoleLabels (labels, (int) Role::AcidBass);
            expect (labels.size() == 3 && (int) labels[1] == dataset::roleClassOf ((int) Role::AcidBass)
                    && (int) labels[2] == (int) Role::AcidBass);
            labels.clear();
            dataset::appendRoleLabels (labels, -1);
            expect (labels.size() == 2 && (int) labels[0] == dataset::kUnknownRoleClass && (int) labels[1] == kNumRoles);
        }

        beginTest ("the pool file keeps the roles; a pool from before ML-1 loads as unknown");
        {
            juce::TemporaryFile tmp ("vfpool");
            Patch lead = Patch::defaults();
            lead[P::FltCutoff] = 1234.0f;
            const std::vector<dataset::PoolEntry> pool { { lead, (int) Role::Lead }, { Patch::defaults(), -1 } };
            expect (dataset::savePool (tmp.getFile(), pool));
            const auto back = dataset::loadPool (tmp.getFile());
            expect (back.size() == 2 && back[0].role == (int) Role::Lead && back[1].role == -1);
            expect (back.size() == 2 && samePatch (back[0].patch, lead));

            juce::MemoryOutputStream old;          // the format before ML-1: count, params, the patches
            old.writeInt (2);
            old.writeInt (kNumParams);
            for (const auto& e : pool) old.write (e.patch.v.data(), sizeof (float) * (size_t) kNumParams);
            tmp.getFile().replaceWithData (old.getData(), old.getDataSize());
            const auto legacy = dataset::loadPool (tmp.getFile());
            expect (legacy.size() == 2 && legacy[0].role == -1 && legacy[1].role == -1);
            expect (legacy.size() == 2 && samePatch (legacy[0].patch, lead));

            old.write ("ROLE", 4);                 // a cut role block: every role unknown
            old.writeInt ((int) Role::Lead);
            tmp.getFile().replaceWithData (old.getData(), old.getDataSize());
            const auto cut = dataset::loadPool (tmp.getFile());
            expect (cut.size() == 2 && cut[0].role == -1 && cut[1].role == -1);
        }
    }
};

static DatasetTests datasetTests;
