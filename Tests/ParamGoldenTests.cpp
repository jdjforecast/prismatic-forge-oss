// PF-013: saved projects never break (SPEC N3). Every host-visible parameter - its host index, ID,
// kind, range, default, choice list and version hint - is compared with Tests/golden/params.json.
// Existing entries may never change; appended parameters are allowed and are recorded with
//   VF_UPDATE_GOLDEN=1 ./VibeForgeTests "Param golden"
// which only ever appends (it refuses to rewrite an entry that differs).
#include <juce_audio_processors/juce_audio_processors.h>
#include "PluginProcessor.h"

namespace
{
    juce::File goldenFile()
    {
        return juce::File (VIBEFORGE_FIXTURES_DIR).getSiblingFile ("golden").getChildFile ("params.json");
    }

    juce::var describe (juce::AudioProcessorParameter& p, int index)
    {
        auto* obj = new juce::DynamicObject();
        auto* ranged = dynamic_cast<juce::RangedAudioParameter*> (&p);
        jassert (ranged != nullptr);
        const auto& range = ranged->getNormalisableRange();

        juce::String kind = "float";
        juce::Array<juce::var> choices;
        if (auto* c = dynamic_cast<juce::AudioParameterChoice*> (&p))
        {
            kind = "choice";
            for (const auto& s : c->choices)
                choices.add (s);
        }
        else if (dynamic_cast<juce::AudioParameterBool*> (&p) != nullptr)
            kind = "bool";
        else if (dynamic_cast<juce::AudioParameterInt*> (&p) != nullptr)
            kind = "int";

        obj->setProperty ("index", index);
        obj->setProperty ("id", ranged->getParameterID());
        obj->setProperty ("kind", kind);
        obj->setProperty ("min", (double) range.start);
        obj->setProperty ("max", (double) range.end);
        obj->setProperty ("interval", (double) range.interval);
        obj->setProperty ("skew", (double) range.skew);
        obj->setProperty ("default", (double) range.convertFrom0to1 (ranged->getDefaultValue()));
        obj->setProperty ("choices", choices);
        obj->setProperty ("versionHint", ranged->getVersionHint());
        obj->setProperty ("automatable", ranged->isAutomatable());
        return juce::var (obj);
    }

    juce::Array<juce::var> currentLayout()
    {
        auto procOwner = std::make_unique<VibeForgeProcessor>(); auto& proc = *procOwner;
        juce::Array<juce::var> list;
        const auto& params = proc.getParameters();
        for (int i = 0; i < params.size(); ++i)
            list.add (describe (*params[i], i));
        return list;
    }

    // Empty = same; otherwise what differs.
    juce::String compare (const juce::var& golden, const juce::var& current)
    {
        juce::StringArray diffs;
        for (auto* key : { "index", "id", "kind", "choices", "versionHint", "automatable" })
            if (juce::JSON::toString (golden[key], true) != juce::JSON::toString (current[key], true))
                diffs.add (juce::String (key) + " " + juce::JSON::toString (golden[key], true) + " -> " + juce::JSON::toString (current[key], true));
        for (auto* key : { "min", "max", "interval", "skew", "default" })
        {
            const double a = golden[key], b = current[key];
            // The one default that moves: engine_version's is the newest engine (new instances use it; saved sets keep
            // the engine they were saved with). It may go up by one revision, with the golden file refreshed after.
            if (juce::String (key) == "default" && golden["id"].toString() == "engine_version" && std::abs (b - a - 1.0) < 1.0e-6)
                continue;
            if (std::abs (a - b) > 1.0e-6 * std::max (1.0, std::abs (a)))
                diffs.add (juce::String (key) + " " + juce::String (a, 7) + " -> " + juce::String (b, 7));
        }
        return diffs.joinIntoString ("; ");
    }
}

class ParamGoldenTests final : public juce::UnitTest
{
public:
    ParamGoldenTests() : juce::UnitTest ("Param golden (PF-013)", "Prismatic") {}

    void runTest() override
    {
        juce::ScopedJuceInitialiser_GUI gui;
        const auto current = currentLayout();
        const auto file = goldenFile();
        const bool update = juce::SystemStats::getEnvironmentVariable ("VF_UPDATE_GOLDEN", {}) == "1";

        beginTest ("existing parameters never change (IDs, host order, ranges, defaults, choices, version hints)");
        auto golden = juce::JSON::parse (file);
        const bool bootstrapping = ! golden.isArray();
        if (bootstrapping)
        {
            expect (update, "missing golden file " + file.getFullPathName() + " (run with VF_UPDATE_GOLDEN=1 to create it)");
            golden = juce::Array<juce::var>();
        }

        const auto* goldenList = golden.getArray();
        int changed = 0;
        for (int i = 0; i < goldenList->size(); ++i)
        {
            if (i >= current.size())
            {
                expect (false, "parameter removed: " + (*goldenList)[i]["id"].toString());
                ++changed;
                continue;
            }
            const auto diff = compare ((*goldenList)[i], current[i]);
            if (diff.isNotEmpty())
            {
                expect (false, (*goldenList)[i]["id"].toString() + ": " + diff);
                ++changed;
            }
        }

        beginTest ("appended parameters have a higher version hint than the v1 layout");
        for (int i = goldenList->size(); i < current.size() && ! bootstrapping; ++i)
        {
            expect ((int) current[i]["versionHint"] >= 2, current[i]["id"].toString() + " appended with version hint 1");
            logMessage ("appended (not yet in the golden file): " + current[i]["id"].toString());
        }

        if (update)
        {
            if (changed > 0)
                logMessage ("golden NOT updated: existing entries differ");
            else if (current.size() > goldenList->size())
            {
                juce::Array<juce::var> merged (*goldenList);
                for (int i = goldenList->size(); i < current.size(); ++i)
                    merged.add (current[i]);
                file.getParentDirectory().createDirectory();
                file.replaceWithText (juce::JSON::toString (juce::var (merged)) + "\n");
                logMessage ("golden updated: " + juce::String (current.size() - goldenList->size()) + " appended parameter(s)");
            }
        }
    }
};

static ParamGoldenTests paramGoldenTests;
