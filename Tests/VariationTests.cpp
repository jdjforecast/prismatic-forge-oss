#include <juce_core/juce_core.h>
#include "TestHelpers.h"
#include "ai/AiService.h"
#include "ai/PatchGenerator.h"
#include "ai/PromptParser.h"
#include "render/Guards.h"
#include "render/OfflineRenderer.h"

using namespace vf;
using namespace vftest;

// GEN-05: A-D at one loudness, and the diversity check in the feature space (generator_rules "loudness_match",
// "diversity").
class VariationTests final : public juce::UnitTest
{
public:
    VariationTests() : juce::UnitTest ("Variations: loudness match and diversity (GEN-05)", "Prismatic") {}

    void runTest() override
    {
        beginTest ("10 prompts: B-D within 1 dB of A (or held under it by their peak), peaks at -1 dBFS at most, all measured");
        {
            // Spiky sounds first: their peak holds them under the target, which used to leave them 1.4-4.7 dB under the
            // others.
            for (const char* text : { "techy minimal pluck", "reggaeton pluck", "house clap", "trap snare", "cold perc",
                                      "dembow energetic stab", "warm pad", "dark rolling techno bass", "trap 808 slide",
                                      "trance pluck with delay" })
            {
                AiService::Request req;
                req.prompt = text;
                req.current = Patch::defaults();
                req.seed = (uint32_t) juce::String (text).hashCode();   // the plugin's seed (AiService::generate)
                const auto r = AiService::run (req);
                expectEquals ((int) r.variants.size(), 4, text);
                float a = 0.0f, hi = -1000.0f;
                juce::String levels;
                std::vector<std::pair<float, float>> loudAndPeak;
                for (const auto& g : r.variants)
                {
                    const auto phrase = offline::phraseFor (g.role);
                    const auto audio = offline::render (g.patch, phrase);
                    const float loud = offline::loudnessDb (audio, phrase.sampleRate);
                    if (loudAndPeak.empty()) a = loud;
                    hi = std::max (hi, loud);
                    const float guardPeak = offline::peakDb (offline::render (g.patch, guards::testSpec (g.role)));
                    loudAndPeak.push_back ({ loud, std::max (offline::peakDb (audio), guardPeak) });
                    levels << g.label << " " << juce::String (loud, 1) << "  ";
                    expect (offline::peakDb (audio) <= guards::kPeakMaxDb + 0.05f, juce::String (text) + " " + g.label + ": phrase peak");
                    const auto spec = guards::testSpec (g.role);
                    expect (offline::peakDb (offline::render (g.patch, spec)) <= guards::kPeakMaxDb + 0.05f,
                            juce::String (text) + " " + g.label + ": guard render peak");
                    for (float f : g.features)
                        expect (std::isfinite (f), juce::String (text) + " " + g.label + ": features measured");
                }
                // A plays as loud as it can; a sibling too spiky to reach it stays under it, its peak at the -1.1 dBFS ceiling.
                for (const auto& [loud, peak] : loudAndPeak)
                    expect (std::abs (loud - a) <= 1.0f || (loud < a && peak >= guards::kPeakMaxDb - 0.25f),
                            juce::String (text) + ": " + levels);
                expect (hi <= offline::kTargetLoudness + 0.5f, juce::String (text) + " too loud: " + levels);
                logMessage (juce::String (text) + ": " + levels);
            }
        }

        beginTest ("feature distance: z-scores, symmetric, NaN when a sound was not measured");
        {
            GeneratedPatch a, b;
            expect (! std::isfinite (generator::featureDistance (a, b)));
            a.features = { -2.0f, 9.0f, 1.0f, -0.3f };
            b.features = a.features;
            expectEquals (generator::featureDistance (a, b), 0.0f);
            b.features[1] = 9.0f + 1.6272f;                     // one standard deviation brighter (GEN-07c's statistics)
            expect (std::abs (generator::featureDistance (a, b) - 1.0f) < 1.0e-3f);
            expect (std::abs (generator::featureDistance (a, b) - generator::featureDistance (b, a)) < 1.0e-6f);
        }

        beginTest ("diversity: a variation too close to another is made again once, with more jitter, and kept if it is further");
        {
            const auto parsed = prompt::parse ("warm pluck", false);
            GenerateOptions options;
            options.seed = 9;
            std::vector<int> calls;
            std::vector<uint32_t> seeds;
            options.check = [&] (GeneratedPatch& g, int index)
            {
                calls.push_back (index);
                seeds.push_back (g.seed);
                // The first four all sound alike; the retries an octave apart from each other (0.6 standard deviations).
                const float spread = calls.size() <= 4 ? 0.0f : (float) (calls.size() - 4);
                g.features = { -2.0f, 9.0f + spread, 1.0f, -0.3f };
                return true;
            };
            const auto v = generator::generate (parsed, options);
            expectEquals ((int) v.size(), 4);
            expectEquals ((int) calls.size(), 7, "B, C and D each made once more");
            if (calls.size() == 7 && v.size() == 4)
            {
                expect (calls[4] == 1 && calls[5] == 2 && calls[6] == 3);
                expect (seeds[4] == (seeds[1] ^ 0x5bd1e995u), "the retry has a seed of its own");
                for (size_t k = 1; k < 4; ++k)
                    expect (generator::featureDistance (v[k], v[0]) > generator::kMinDistance, "the further retry is kept");
                expectEquals (v[1].label, juce::String ("B"));
            }

            // A retry that is no better is dropped: the first make stays.
            calls.clear();
            seeds.clear();
            options.check = [&] (GeneratedPatch& g, int index)
            {
                calls.push_back (index);
                seeds.push_back (g.seed);
                g.features = { -2.0f, 9.0f, 1.0f, -0.3f };
                return true;
            };
            const auto same = generator::generate (parsed, options);
            expectEquals ((int) calls.size(), 7);
            if (same.size() == 4 && seeds.size() == 7)
                expect (same[1].seed == seeds[1], "the first make stays");
        }

        beginTest ("diversity: a retry the check rejected (silent) never replaces a variation");
        {
            const auto parsed = prompt::parse ("warm pluck", false);
            GenerateOptions options;
            options.seed = 9;
            int calls = 0;
            options.check = [&] (GeneratedPatch& g, int index)
            {
                ++calls;
                const bool retry = calls > 4;
                g.features = { -2.0f, retry ? 14.0f - (float) index : 9.0f, 1.0f, -0.3f };
                return ! retry;                                // every retry is "silent"
            };
            const auto v = generator::generate (parsed, options);
            expect (v.size() == 4 && calls > 4);
            for (const auto& g : v)
                expect (std::abs (g.features[1] - 9.0f) < 1.0e-6f, g.label + ": a rejected retry was kept");
        }

        beginTest ("diversity: a variation too far from A is made again with less jitter");
        {
            const auto parsed = prompt::parse ("dark rolling techno bass", false);
            GenerateOptions options;
            options.seed = 4;
            int count = 0;
            options.check = [&] (GeneratedPatch& g, int index)
            {
                ++count;
                // D lands 4 standard deviations of centroid away from A; its retry 1.
                const float centroid = index == 3 ? (count == 4 ? 9.0f + 4.0f * 1.6539f : 9.0f + 1.6539f)
                                                  : 9.0f + 0.5f * (float) index * 1.6539f;
                g.features = { -2.0f, centroid, 1.0f, -0.3f };
                return true;
            };
            const auto v = generator::generate (parsed, options);
            expectEquals (count, 5, "only D was made again");
            if (v.size() == 4)
                expect (generator::featureDistance (v[3], v[0]) < generator::kMaxDistanceFromA);

            // A check that measures nothing leaves the variations what they are without one: same seeds, same patches
            // (the random-number order does not depend on the check).
            GenerateOptions plain, quiet;
            plain.seed = quiet.seed = 4;
            quiet.check = [] (GeneratedPatch&, int) { return true; };
            const auto a = generator::generate (parsed, plain), b = generator::generate (parsed, quiet);
            expect (a.size() == 4 && b.size() == 4);
            for (size_t k = 0; k < a.size() && k < b.size(); ++k)
                expect (a[k].seed == b[k].seed && a[k].patch.v == b[k].patch.v, juce::String ((int) k));
        }

        beginTest ("diversity: retries made side by side give the variations made one by one (GEN-07e)");
        {
            // Features from the sound itself (its seed), so they don't depend on the order the checks run in; all close, so
            // B-D each miss and are made again. The executor runs its jobs last first.
            const auto parsed = prompt::parse ("warm pluck", false);
            std::atomic<int> calls { 0 };
            auto check = [&calls] (GeneratedPatch& g, int)
            {
                ++calls;
                g.features = { -2.0f + 0.01f * (float) (g.seed % 7u), 9.0f + 0.01f * (float) ((g.seed >> 3) % 5u), 1.0f, -0.3f };
                return true;
            };
            GenerateOptions oneByOne, sideBySide;
            oneByOne.seed = sideBySide.seed = 21;
            oneByOne.check = sideBySide.check = check;
            sideBySide.parallel = [] (int count, const std::function<void (int)>& job) { for (int i = count; --i >= 0;) job (i); };
            const auto a = generator::generate (parsed, oneByOne);
            const int first = calls.exchange (0);
            const auto b = generator::generate (parsed, sideBySide);
            expectEquals (first, 7, "B, C and D each made again");
            expectEquals (calls.load(), first);
            expect (a.size() == 4 && b.size() == 4);
            for (size_t k = 0; k < a.size() && k < b.size(); ++k)
                expect (a[k].seed == b[k].seed && a[k].patch.v == b[k].patch.v && a[k].features == b[k].features, juce::String ((int) k));

            // On the AI pool's threads (real concurrency) too.
            GenerateOptions pooled = sideBySide;
            pooled.parallel = [] (int count, const std::function<void (int)>& job) { AiService::parallel (count, job); };
            const auto c = generator::generate (parsed, pooled);
            for (size_t k = 0; k < a.size() && k < c.size(); ++k)
                expect (a[k].patch.v == c[k].patch.v && a[k].features == c[k].features, "pool " + juce::String ((int) k));

            // Centroids by variation, first make or retry (a variation's first check is always its first make). 1.6272 is
            // featureDistance's centroid deviation, so 0.25 apart is 0.15 (too close) and 1.0 apart 0.61.
            auto byIndex = [] (std::array<float, 4> made, std::array<float, 4> remade, std::array<std::atomic<int>, 4>& seen)
            {
                return [made, remade, &seen] (GeneratedPatch& g, int index)
                {
                    const bool again = seen[(size_t) index]++ > 0;
                    g.features = { -2.0f, (again ? remade : made)[(size_t) index], 1.0f, -0.3f };
                    return true;
                };
            };
            auto compare = [&] (std::array<float, 4> made, std::array<float, 4> remade, int oneByOneCalls, int sideBySideCalls, const juce::String& what)
            {
                std::array<std::atomic<int>, 4> seenA {}, seenB {};
                GenerateOptions x, y;
                x.seed = y.seed = 21;
                x.check = byIndex (made, remade, seenA);
                y.check = byIndex (made, remade, seenB);
                y.parallel = sideBySide.parallel;
                const auto p = generator::generate (parsed, x), q = generator::generate (parsed, y);
                int nx = 0, ny = 0;
                for (int k = 0; k < 4; ++k) { nx += seenA[(size_t) k].load(); ny += seenB[(size_t) k].load(); }
                expectEquals (nx, oneByOneCalls, what + ": checks one by one");
                expectEquals (ny, sideBySideCalls, what + ": checks side by side");
                for (size_t k = 0; k < p.size() && k < q.size(); ++k)
                    expect (p[k].patch.v == q[k].patch.v && p[k].features == q[k].features, what + " " + juce::String ((int) k));
            };
            // B is close to A and C to B; B's retry moves away, after which C no longer misses: its early retry is dropped.
            compare ({ 9.0f, 9.5f, 10.1f, 7.5f }, { 0.0f, 12.0f, 13.0f, 14.0f }, 5, 6, "dropped early retry");
            // B and D miss; B's retry lands on C, which then misses too: C's retry is made in order, after the early ones.
            compare ({ 9.0f, 9.1f, 11.0f, 11.1f }, { 0.0f, 11.05f, 15.0f, 14.0f }, 7, 7, "retry made in order");
        }

        beginTest ("struck sounds keep their strike: B-D never attack slower than A (GEN-07c)");
        {
            // "happy tropical marimba" D stepped Punch down to a 147 ms attack and lost its mallet. Bells, plucks, keys, log
            // drums and arps: their variations may change colour and motion, not soften the hit (drums: the guards).
            float worst = 0.0f;
            juce::String worstName;
            for (const char* text : { "happy tropical marimba", "afro house marimba pluck", "deep house rhodes keys",
                                      "warm lofi keys", "amapiano log drum", "glassy bell", "trance arp", "melodic techno arp" })
                for (uint32_t seed = 1; seed <= 12; ++seed)
                {
                    GenerateOptions options;
                    options.seed = seed;
                    const auto v = generator::generate (prompt::parse (text, false), options);
                    if (v.size() != 4) continue;
                    expect (isStruckMelodicRole (v[0].role), juce::String (text) + " made a " + roleInfo()[(size_t) v[0].role].key);
                    for (size_t k = 1; k < 4; ++k)
                    {
                        const float slower = v[k].patch[P::AmpA] - v[0].patch[P::AmpA];
                        if (slower > worst) { worst = slower; worstName = juce::String (text) + " " + v[k].label + " seed " + juce::String ((int) seed); }
                    }
                }
            logMessage ("slowest against A: +" + juce::String (worst * 1000.0f, 2) + " ms (" + worstName + ")");
            expect (worst <= 0.002f, "+" + juce::String (worst * 1000.0f, 1) + " ms: " + worstName);
        }
    }
};

static VariationTests variationTests;
