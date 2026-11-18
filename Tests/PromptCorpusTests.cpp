// Golden prompt corpus (Tests/fixtures/prompts.tsv): what the offline parser must understand.
#include <juce_core/juce_core.h>
#include "ai/PromptParser.h"
#include "ai/StyleCatalog.h"
#include "params/ParamTable.h"

using namespace vf;

namespace
{
    int roleByKey (const juce::String& k)
    {
        for (int i = 0; i < kNumRoles; ++i) if (k == roleInfo()[(size_t) i].key) return i;
        return -1;
    }
    int genreByKey (const juce::String& k)
    {
        for (int i = 0; i < kNumGenres; ++i) if (k == genreInfo()[(size_t) i].key) return i;
        return -1;
    }
    int dimByKey (const juce::String& k)
    {
        for (int i = 0; i < kNumDims; ++i) if (k == dimInfo()[(size_t) i].key) return i;
        return -1;
    }
    int flagByKey (const juce::String& k)
    {
        for (int i = 0; i < kNumFlags; ++i) if (k == flagInfo()[(size_t) i].key) return i;
        return -1;
    }
    bool hasIndex (const std::vector<std::pair<int, float>>& list, int index)
    {
        for (auto [i, w] : list) if (i == index && w > 0.0f) return true;
        return false;
    }
}

class PromptCorpusTests final : public juce::UnitTest
{
public:
    PromptCorpusTests() : juce::UnitTest ("Prompt corpus", "M3") {}

    void runTest() override
    {
        beginTest ("golden prompts");
        const auto file = juce::File (VIBEFORGE_FIXTURES_DIR).getChildFile ("prompts.tsv");
        expect (file.existsAsFile());
        int checked = 0, failed = 0;
        juce::StringArray failures;

        for (const auto& line : juce::StringArray::fromLines (file.loadFileAsString()))
        {
            if (line.trim().isEmpty() || line.startsWith ("#")) continue;
            const auto cols = juce::StringArray::fromTokens (line, "\t", "");
            if (cols.size() < 3) continue;
            const auto text = cols[0];
            const bool hasSound = cols[1].trim() == "1";
            const auto parsed = prompt::parse (text, hasSound);
            const auto& cat = StyleCatalog::get();

            for (const auto& clause : juce::StringArray::fromTokens (cols[2], " ", ""))
            {
                if (clause.isEmpty()) continue;
                ++checked;
                // Optional "@N" selects the sound.
                juce::String key = clause, value;
                if (clause.contains ("=")) { key = clause.upToFirstOccurrenceOf ("=", false, false); value = clause.fromFirstOccurrenceOf ("=", false, false); }
                int soundIndex = 0;
                if (key.contains ("@"))
                {
                    const auto after = key.fromFirstOccurrenceOf ("@", false, false);
                    soundIndex = after.getIntValue();
                    key = key.upToFirstOccurrenceOf ("@", false, false) + after.fromFirstOccurrenceOf (":", true, false);
                }
                const bool haveSound = soundIndex < (int) parsed.sounds.size();
                const SoundIntent s = haveSound ? parsed.sounds[(size_t) soundIndex] : SoundIntent();
                bool ok = haveSound;

                if (key == "role")          ok = ok && (int) s.topRole() == roleByKey (value);
                else if (key == "roles")
                {
                    const auto want = juce::StringArray::fromTokens (value, ",", "");
                    ok = want.size() == (int) parsed.sounds.size();
                    for (int i = 0; ok && i < want.size(); ++i)
                        ok = (int) parsed.sounds[(size_t) i].topRole() == roleByKey (want[i]);
                }
                else if (key == "genre")    ok = ok && s.hasGenreEvidence && (int) s.topGenre() == genreByKey (value);
                else if (key == "nogenre")  ok = ok && ! s.hasGenreEvidence;
                else if (key == "ref")      ok = ok && hasIndex (s.references, cat.findReference (value));
                else if (key == "noref")    ok = ok && ! hasIndex (s.references, cat.findReference (value));
                else if (key == "mood")     ok = ok && hasIndex (s.moods, cat.findMood (value));
                else if (key == "nomood")   ok = ok && ! hasIndex (s.moods, cat.findMood (value));
                else if (key == "kit")      ok = parsed.kit;
                else if (key == "nokit")    ok = ! parsed.kit;
                else if (key == "sounds")   ok = (int) parsed.sounds.size() == value.getIntValue();
                else if (key == "newsound") ok = ! parsed.tweak;
                else if (key == "spanish")  ok = ok && s.spanish;
                else if (key == "english")  ok = ok && ! s.spanish;
                else if (key == "shape")    ok = ok && s.waveShape == value.getIntValue();
                else if (key == "tweak")
                {
                    const int d = dimByKey (value.dropLastCharacters (1));
                    const float dir = value.endsWith ("+") ? 1.0f : -1.0f;
                    ok = parsed.tweak && ok && (int) s.tweakDim == d && std::abs (s.tweakDirection - dir) < 1.0e-6f;
                }
                else if (key.startsWith ("dim:"))
                {
                    const bool less = key.contains ("<");
                    const auto dimKey = key.substring (4).upToFirstOccurrenceOf (less ? "<" : ">", false, false);
                    const float x = key.fromFirstOccurrenceOf (less ? "<" : ">", false, false).getFloatValue();
                    const int d = dimByKey (dimKey);
                    ok = ok && d >= 0 && s.dimWeight[(size_t) d] > 0.0f && (less ? s.dim[(size_t) d] < x : s.dim[(size_t) d] > x);
                }
                else if (key.startsWith ("nodim:"))
                {
                    const int d = dimByKey (key.substring (6));
                    ok = ok && d >= 0 && s.dimWeight[(size_t) d] <= 0.0f;
                }
                else if (key.startsWith ("noflag:"))
                {
                    const int f = flagByKey (key.substring (7));
                    ok = ok && f >= 0 && s.flag[(size_t) f] <= 0.0f;
                }
                // Key, scale and tempo (whole prompt, GEN-06): key=F# (a VIBE Key name), scale=minor, nokey, bpm=95.
                else if (key == "key")      ok = parsed.key >= 0 && parsed.key == spec (P::VibeKey).choices.indexOf (value, true);
                else if (key == "nokey")    ok = parsed.key < 0;
                else if (key == "noscale")  ok = parsed.scale < 0;
                else if (key == "scale")    ok = parsed.scale >= 0 && parsed.scale == spec (P::VibeScale).choices.indexOf (value.replace ("_", " "), true);
                else if (key == "bpm")      ok = parsed.bpm == value.getIntValue();
                else if (key.startsWith ("flag:"))
                {
                    const int f = flagByKey (key.substring (5));
                    ok = ok && f >= 0 && s.flag[(size_t) f] > 0.5f;
                }
                else if (key.startsWith ("negated:"))
                {
                    const int d = dimByKey (key.substring (8));
                    ok = ok && d >= 0 && s.negated[(size_t) d];
                }
                else if (key == "noevidence")
                {
                    bool none = ! s.hasRoleEvidence && ! s.hasGenreEvidence && s.moods.empty() && s.references.empty() && ! s.wantsKit;
                    for (auto w : s.dimWeight) none = none && w <= 0.0f;
                    for (auto f : s.flag) none = none && f <= 0.0f;
                    ok = ok && none && ! parsed.kit;
                }
                else
                    ok = false;   // unknown clause: fail loudly

                if (! ok)
                {
                    ++failed;
                    failures.add ("\"" + text + "\" -> " + clause + "   (got " + (haveSound ? s.summary() : juce::String ("no sound"))
                                  + ", sounds " + juce::String ((int) parsed.sounds.size()) + (parsed.tweak ? ", tweak" : "") + ")");
                }
            }
        }
        for (const auto& f : failures) logMessage ("  FAIL " + f);
        logMessage ("corpus: " + juce::String (checked - failed) + " / " + juce::String (checked) + " expectations met");
        expectEquals (failed, 0);
    }
};

static PromptCorpusTests promptCorpusTests;
