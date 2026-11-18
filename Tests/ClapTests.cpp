// B3: the CLAP judge. Without the AI pack the generator is the one before B3, bit for bit. The C++ log-mel and tokenizer
// match transformers' (golden files from tools/ml/convert_clap.py), and the pack's Core ML encoders match PyTorch.
#include "ai/AiService.h"
#include "ai/PromptMatch.h"
#include "ai/PromptParser.h"
#include "ml/ClapJudge.h"
#include "ml/ModelHost.h"
#include "packs/Packs.h"
#include "params/ParamTable.h"
#include "ui/PromptBar.h"
#include "ui/Help.h"
#include <juce_gui_basics/juce_gui_basics.h>
#include <cmath>
#include <cstring>

using namespace vf;

namespace
{
    // The 10 golden prompts (SOUND_ENGINE_V2 §5.5), a multi-sound and a kit prompt.
    const char* const kGoldenPrompts[] {
        "dark rolling techno bass with acid squelch", "dreamy reggaeton pluck", "dark reggaeton in F# minor",
        "bajo reggaeton en la menor 95 bpm", "808 deslizante estilo drill", "pad oscuro sin reverb",
        "very bright punchy ukg stab 130 bpm", "metro boomin bells", "happy house chords", "not too distorted reese",
    };

    juce::File fixtures() { return juce::File (VIBEFORGE_FIXTURES_DIR).getChildFile ("ml"); }

    // tools/ml/convert_clap.py's test signals, computed the same way (double, rounded once to float).
    std::vector<float> testSignal (const juce::String& kind, int n)
    {
        constexpr double sr = 48000.0, twoPi = 2.0 * juce::MathConstants<double>::pi;
        std::vector<float> x ((size_t) n);
        uint32_t state = 12345;
        for (int i = 0; i < n; ++i)
        {
            const double t = i / sr;
            double v = 0.0;
            if (kind == "tone")
                v = 0.5 * std::sin (twoPi * 220.0 * t) * std::exp (-t) + 0.3 * std::sin (twoPi * 3520.0 * t + 0.5 * std::sin (twoPi * 5.0 * t));
            else if (kind == "noise")
            {
                state = 1664525u * state + 1013904223u;
                v = 0.25 * (state / 2147483648.0 - 1.0) * std::exp (-3.0 * t);
            }
            else
            {
                for (double f : { 130.81, 155.56, 196.0 })
                {
                    const double s = std::sin (twoPi * f * t);
                    v += 0.2 * (s > 0.0 ? 1.0 : s < 0.0 ? -1.0 : 0.0);
                }
                v *= std::min (1.0, t / 0.05);
            }
            x[(size_t) i] = (float) v;
        }
        return x;
    }

    // The built AI pack (tools/ml/build_ai_pack.py -> build-dev/packs/AI), when there is one.
    juce::File builtPacks()
    {
        return juce::File (VIBEFORGE_FIXTURES_DIR).getParentDirectory().getParentDirectory().getChildFile ("build-dev/packs");
    }

    struct Fnv
    {
        uint64_t h = 1469598103934665603ull;
        void bytes (const void* p, size_t n)
        {
            for (size_t i = 0; i < n; ++i) h = (h ^ static_cast<const uint8_t*> (p)[i]) * 1099511628211ull;
        }
        void f (float v) { uint32_t b; std::memcpy (&b, &v, 4); bytes (&b, 4); }
        void s (const juce::String& t) { bytes (t.toRawUTF8(), t.getNumBytesAsUTF8()); }
    };

    AiService::Request request (const juce::String& prompt, bool reroll = false)
    {
        AiService::Request req;
        req.prompt = prompt;
        req.current = Patch::defaults();
        req.current[P::EngineVersion] = 5.0f;        // the engine kBefore was measured on (new instances moved to 6 in SEQ-3)
        const auto seed = (uint32_t) prompt.hashCode() + (reroll ? 7919u : 0u);   // AiService::generate / reroll
        req.seed = seed == 0 ? 1u : seed;
        req.reroll = reroll;
        return req;
    }

    // Every value of every variation, its names and labels, after the guards and loudness matching.
    uint64_t hashOf (const AiService::Result& r)
    {
        Fnv fnv;
        for (const auto& g : r.variants)
        {
            for (float v : g.patch.v) fnv.f (v);
            fnv.s (g.label); fnv.s (g.name); fnv.s (g.summary);
            const int ints[] { (int) g.role, (int) g.genre, (int) g.character, (int) g.seed, (int) g.guardsFailing };
            fnv.bytes (ints, sizeof (ints));
            for (float x : g.features) fnv.f (x);
        }
        return fnv.h;
    }
}

class ClapTests final : public juce::UnitTest
{
public:
    ClapTests() : juce::UnitTest ("CLAP judge (B3)", "B3") {}

    void runTest() override
    {
        beginTest ("no AI pack: A-D bit-identical to the generator before B3");
        {
            // Measured on main 3555188 (before B3) with this same code; the tests' packs folder is empty. Re-pinned by GEN-07c,
            // which changes the generator itself (the decay feature every variation carries, struck B-D, the z-scores): with
            // those three switched back this code gave main 2f0ddf4's 0x994137a02c8b45d8. Re-pinned by GEN-07e, which changes
            // the features every variation carries (onset for attack, decay from the onset's end, refreshed z-scores) and so
            // which B-D the diversity retry keeps: main d28e7d2 gave 0x86af433a02907d45, the new features with the limit
            // at 0.35 0x27a52a9274f52f3e, and with it at 0.41 (GEN-07e's re-derived limit) this.
            constexpr uint64_t kBefore = 0x4eb14adc934b1b23ull;
            Fnv all;
            juce::StringArray prompts (kGoldenPrompts, (int) std::size (kGoldenPrompts));
            prompts.addArray ({ "808 with a pad", "trap beat" });
            for (const auto& p : prompts)
            {
                const auto h = hashOf (AiService::run (request (p)));
                all.bytes (&h, sizeof (h));
            }
            const auto h = hashOf (AiService::run (request ("cold pads", true)));
            all.bytes (&h, sizeof (h));
            logMessage ("A-D hash " + juce::String::toHexString ((juce::int64) all.h));
            expect (all.h == kBefore, "A-D changed without the AI pack: " + juce::String::toHexString ((juce::int64) all.h));
        }

        // float32 FFT against numpy's float64: 0.052 dB at worst in quiet bins, 0.0034 dB on the frame means (2026-10-20).
        beginTest ("log-mel: transformers' ClapFeatureExtractor within 0.1 dB (frame means 0.01 dB)");
        {
            const auto golden = juce::JSON::parse (fixtures().getChildFile ("clap_mel.golden.json").loadFileAsString());
            const auto* cases = golden["cases"].getArray();
            expect (cases != nullptr && cases->size() == 3);
            double worst = 0.0, worstMean = 0.0;
            for (const auto& c : *cases)
            {
                const auto x = testSignal (c["signal"].toString(), (int) c["samples"]);
                const auto mel = ml::clap::logMel (x.data(), (int) x.size());
                expectEquals ((int) mel.size(), ml::clap::kFrames * ml::clap::kMels);
                const auto* frames = c["frames"].getArray();
                const auto* rows = c["mel"].getArray();
                for (int r = 0; r < frames->size(); ++r)
                {
                    const int frame = (int) (*frames)[r];
                    const auto* row = (*rows)[r].getArray();
                    for (int m = 0; m < ml::clap::kMels; ++m)
                        worst = std::max (worst, std::abs ((double) mel[(size_t) (frame * ml::clap::kMels + m)] - (double) (*row)[m]));
                }
                const auto* mean = c["mean"].getArray();
                for (int m = 0; m < ml::clap::kMels; ++m)
                {
                    double sum = 0.0;
                    for (int t = 0; t < ml::clap::kFrames; ++t) sum += mel[(size_t) (t * ml::clap::kMels + m)];
                    worstMean = std::max (worstMean, std::abs (sum / ml::clap::kFrames - (double) (*mean)[m]));
                }
            }
            logMessage ("log-mel max |diff| " + juce::String (worst, 5) + " dB, frame means " + juce::String (worstMean, 5) + " dB");
            expect (worst < 0.1 && worstMean < 0.01, juce::String (worst) + " / " + juce::String (worstMean));
        }

        beginTest ("tokenizer: transformers' RobertaTokenizer on the prompt corpus, id for id");
        {
            ml::clap::Tokenizer tok;
            juce::String error;
            const bool ok = tok.load (fixtures().getChildFile ("clap/vocab.json"), fixtures().getChildFile ("clap/merges.txt"), &error);
            expect (ok, error);
            const auto golden = juce::JSON::parse (fixtures().getChildFile ("clap_tokens.golden.json").loadFileAsString());
            int checked = 0, wrong = 0;
            for (const auto& c : *golden["cases"].getArray())
            {
                std::vector<int> want;
                for (const auto& v : *c["ids"].getArray()) want.push_back ((int) v);
                const auto got = tok.encode (c["text"].toString());
                ++checked;
                if (got != want)
                {
                    ++wrong;
                    juce::StringArray g, w;
                    for (int i : got) g.add (juce::String (i));
                    for (int i : want) w.add (juce::String (i));
                    logMessage ("  \"" + c["text"].toString() + "\": got " + g.joinIntoString (" ") + ", want " + w.joinIntoString (" "));
                }
            }
            expect (checked > 150 && wrong == 0, juce::String (wrong) + " of " + juce::String (checked) + " differ");
            std::vector<float> ids, mask;
            ml::clap::padIds (tok.encode (juce::String::repeatedString ("bass ", 200)), ids, mask);
            expect (ids.size() == 77 && ids[0] == 0.0f && ids[76] == 2.0f && mask[76] == 1.0f, "cut to 77 with </s> last");
        }

        beginTest ("selection with a fake judge: none scored = no judge; A the best, B-D the best of their character");
        {
            auto same = [] (const Patch& a, const Patch& b) { return std::memcmp (a.v.data(), b.v.data(), sizeof (float) * a.v.size()) == 0; };
            for (const char* text : { "dark reggaeton in F# minor", "warm analog pad", "bright supersaw lead" })
            {
                const auto parsed = prompt::parse (text, false);
                GenerateOptions plain;
                plain.seed = (uint32_t) juce::String (text).hashCode();
                const auto before = generator::generate (parsed, plain);

                // A judge that scores nothing (CLAP failed) changes nothing; its candidates start with today's sounds.
                std::vector<Patch> seen;
                auto unscored = plain;
                unscored.judge = [&seen] (std::vector<GeneratedPatch>& c)
                {
                    for (auto& g : c) { seen.push_back (g.patch); g.features = { -2.0f, 10.0f, 0.1f, -0.5f }; }
                };
                const auto after = generator::generate (parsed, unscored);
                expect (after.size() == 4 && seen.size() == (size_t) generator::kCandidates);
                bool identical = after.size() == before.size();
                for (size_t v = 0; identical && v < after.size(); ++v)
                    identical = same (after[v].patch, before[v].patch) && after[v].label == before[v].label;
                expect (identical, juce::String ("unscored judge changed A-D: ") + text);
                int first = 0;
                for (int c = 0; c < 4 && seen.size() == (size_t) generator::kCandidates; first += generator::kCandidatesPer[(size_t) c], ++c)
                    expect (same (seen[(size_t) first], before[(size_t) c].patch), "each character's first candidate is today's sound");

                // Fixed scores and features: candidate i sits at log2 centroid 10 + 0.4 pos[i], so 1 apart is 0.25 in the
                // diversity space (under the 0.41 limit; GEN-05's 0.35 before GEN-07e) and 10.2 apart is its 2.5. Candidates 0-5 direct, 6-7 darker, 8-9
                // aggressive, 10-11 experimental. A is the best of all; B-D the best of their character that passes, else
                // today's sound; ties keep the earlier.
                struct Case { std::array<float, 12> pos, score; std::array<int, 4> want; std::array<Character, 4> character; bool todayB, todayD; };
                const Case cases[] {
                    // A direct (3); B darker 7; C aggressive 8 (0.49 from B); D experimental 10 and 11 tie: 10.
                    { { 0, 1, 2, 3, 4, 5, 6, 7, 9, 10, 11.5f, 12 },
                      { 0.10f, 0.20f, 0.30f, 0.95f, 0.15f, 0.25f, 0.30f, 0.70f, 0.80f, 0.20f, 0.40f, 0.40f },
                      { 3, 7, 8, 10 }, { Character::Direct, Character::Darker, Character::Aggressive, Character::Experimental }, false, false },
                    // A is darker 7; the other darker (6) is 0.26 from it: B is today's; experimental 10 / 11 are 0.13 / 0.16
                    // from C (8): D is today's.
                    { { 0, 1, 2, 3, 4, 5, 6, 7, 9, 10, 9.5f, 9.6f },
                      { 0.10f, 0.20f, 0.30f, 0.50f, 0.15f, 0.25f, 0.30f, 0.99f, 0.80f, 0.20f, 0.40f, 0.40f },
                      { 7, 6, 8, 10 }, { Character::Darker, Character::Darker, Character::Aggressive, Character::Experimental }, true, true },
                };
                static const char* letters[] { "A", "B", "C", "D" };
                for (const auto& k : cases)
                {
                    std::vector<Patch> made;
                    auto fixed = plain;
                    fixed.judge = [&made, &k] (std::vector<GeneratedPatch>& c)
                    {
                        for (size_t i = 0; i < c.size(); ++i)
                        {
                            made.push_back (c[i].patch);
                            c[i].match = k.score[i];
                            c[i].features = { -2.0f, 10.0f + 0.4f * k.pos[i], 0.1f, -0.5f };
                        }
                    };
                    const auto picked = generator::generate (parsed, fixed);
                    expect (picked.size() == 4 && made.size() == (size_t) generator::kCandidates);
                    for (size_t v = 0; v < picked.size() && made.size() == (size_t) generator::kCandidates; ++v)
                    {
                        expect (same (picked[v].patch, made[(size_t) k.want[v]]), juce::String (text) + ": variation " + letters[v]);
                        expect (picked[v].label == letters[v] && picked[v].character == k.character[v], picked[v].label + " " + picked[v].summary);
                    }
                    if (picked.size() == 4 && before.size() == 4)
                    {
                        expect (! k.todayB || same (picked[1].patch, before[1].patch), "B falls back to today's");
                        expect (! k.todayD || same (picked[3].patch, before[3].patch), "D falls back to today's");
                    }
                }
            }
        }

        beginTest ("prompt bar: a real match under each chip that has one, nothing for NaN (N5)");
        {
            ui::PromptBar bar;
            bar.setBounds (0, 0, 1180, ui::sizes::promptH);
            bar.setVariantLabels ({ "A", "B", "C", "D" }, { "Dark Pad - Pad", "b", "c", "d" }, 0);
            constexpr float none = std::numeric_limits<float>::quiet_NaN();
            bar.setVariantScores ({ 0.441f, 0.402f, 0.366f, none });
            bar.setUnderstanding ("Pad - dark");
            juce::StringArray tips;
            for (auto* c : bar.getChildren())
                if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->getProperties()["chip"])
                    tips.add (b->getTooltip());
            expect (tips.size() == 4);
            expect (tips[0].startsWith ("Dark Pad - Pad\nPrompt match 0.44"), tips[0]);
            expect (! tips[3].contains ("match"), "no score, no words: " + tips[3]);
            expect (help::forTopic ("prompt_match").has_value(), "MATCH has a Help entry");
            bar.setVariantScores ({});
            for (auto* c : bar.getChildren())
                if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->getProperties()["chip"])
                    expect (! b->getTooltip().contains ("match"), "without the AI pack: nothing");
            if (const auto out = juce::SystemStats::getEnvironmentVariable ("VF_B3_SNAPSHOT", {}); out.isNotEmpty())
            {
                bar.setVariantScores ({ 0.441f, 0.402f, 0.366f, 0.318f });
                juce::FileOutputStream os { juce::File (out) };
                if (os.openedOk()) { os.setPosition (0); os.truncate(); juce::PNGImageFormat().writeImageToStream (bar.createComponentSnapshot (bar.getLocalBounds(), true, 2.0f), os); }
            }
        }

        beginTest ("the judge's text: English words from the parse; Spanish prompts by those alone");
        {
            auto first = [] (const char* p) { return prompt::parse (p, false).sounds.front(); };
            expectEquals (match::describe (first ("bajo oscuro de reggaeton")), juce::String ("dark reggaeton synth bass"));
            const auto es = match::textFor (first ("pad oscuro sin reverb"), "pad oscuro sin reverb");
            expect (es.typed.isEmpty() && es.described.contains ("dry") && es.described.endsWith ("synth pad"), es.described);
            const auto en = match::textFor (first ("dark rolling techno bass with acid squelch"), "dark rolling techno bass with acid squelch");
            expect (en.typed == "dark rolling techno bass with acid squelch" && en.described.contains ("acid"), en.described);
            // A negation is judged by the description alone (CLAP would hear "distorted" in "not too distorted").
            const auto neg = match::textFor (first ("not too distorted reese"), "not too distorted reese");
            expect (neg.typed.isEmpty() && neg.described.contains ("clean") && ! neg.described.contains ("distort"), neg.described);
            expect (match::textFor (first ("lead without reverb"), "lead without reverb").typed.isEmpty());
            // A style's name, never the artist's.
            const auto style = match::describe (first ("metro boomin bells"));
            expect (! style.containsIgnoreCase ("metro") && ! style.containsIgnoreCase ("boomin") && style.endsWith ("bell"), style);
        }

        beginTest ("the AI pack's encoders: PyTorch's embeddings (cosine >= 0.999)");
        {
            packs::setFolders ({ builtPacks(), builtPacks().getChildFile ("none"), builtPacks().getChildFile ("none.json"),
                                 builtPacks().getChildFile (".pack-hashes.json") });
            packs::scanNowForTests (false);
            juce::String why;
            if (! ml::clap::available (&why))
                logMessage ("skipped: no built AI pack with CLAP (tools/ml/build_ai_pack.py): " + why);
            else
            {
                const auto audio = juce::JSON::parse (fixtures().getChildFile ("clap_audio.golden.json").loadFileAsString());
                std::vector<std::vector<float>> mels;
                std::vector<std::vector<float>> want;
                for (const auto& c : *audio["cases"].getArray())
                {
                    const auto x = testSignal (c["signal"].toString(), (int) c["samples"]);
                    mels.push_back (ml::clap::logMel (x.data(), (int) x.size()));
                    want.emplace_back();
                    for (const auto& v : *c["embedding"].getArray()) want.back().push_back ((float) (double) v);
                }
                juce::String error;
                const auto got = ml::clap::embedMels (mels, &error);
                expect (got.size() == want.size(), error);
                for (size_t i = 0; i < got.size(); ++i)
                {
                    ml::clap::Embedding w {};
                    std::copy (want[i].begin(), want[i].end(), w.begin());
                    const float cos = ml::clap::cosine (got[i], w);
                    logMessage ("  audio case " + juce::String ((int) i) + ": cosine " + juce::String (cos, 5));
                    expect (cos >= 0.999f, juce::String (cos));
                }
                const auto text = juce::JSON::parse (fixtures().getChildFile ("clap_text.golden.json").loadFileAsString());
                for (const auto& c : *text["cases"].getArray())
                {
                    const auto e = ml::clap::embedText (c["text"].toString(), &error);
                    expect (e.has_value(), error);
                    if (! e) continue;
                    ml::clap::Embedding w {};
                    int k = 0;
                    for (const auto& v : *c["embedding"].getArray()) w[(size_t) k++] = (float) (double) v;
                    const float cos = ml::clap::cosine (*e, w);
                    logMessage ("  text \"" + c["text"].toString() + "\": cosine " + juce::String (cos, 5));
                    expect (cos >= 0.999f, juce::String (cos));
                }
            }
            if (ml::clap::available())
            {
                beginTest ("with the AI pack: A-D judged, a real match each, the same every time");
                const auto one = AiService::run (request ("dark reggaeton in F# minor"));
                const auto two = AiService::run (request ("dark reggaeton in F# minor"));
                expect (one.judged && one.variants.size() == 4);
                expect (hashOf (one) == hashOf (two), "deterministic");
                static const char* letters[] { "A", "B", "C", "D" };
                for (size_t i = 0; i < one.variants.size(); ++i)
                {
                    const auto& g = one.variants[i];
                    expect (g.label == letters[i] && std::isfinite (g.match) && g.match > -1.0f && g.match < 1.0f, g.label);
                    logMessage ("  " + g.label + " " + juce::String (g.match, 3) + " " + g.name + " (" + g.summary + ")");
                }
                // Today's A is among the candidates: the judged A matches at least as well (both heard the same way).
                auto today = AiService::Request (request ("dark reggaeton in F# minor"));
                today.clap = false;
                auto old = AiService::run (today).variants;
                expect (std::isnan (old.front().match), "no score without the judge");
                if (auto judge = match::Judge::make (one.parsed, "dark reggaeton in F# minor", Patch::defaults()[P::EngineVersion], nullptr))
                    judge->finish (old);
                expect (one.variants.front().match >= old.front().match - 0.005f,
                        juce::String (one.variants.front().match) + " vs today's " + juce::String (old.front().match));

                const auto multi = AiService::run (request ("808 with a pad"));
                expect (multi.judged && ! multi.variants.empty());
                for (const auto& g : multi.variants)
                    expect (std::isfinite (g.match), "multi-sound: " + g.label);
                auto tweak = request ("darker");
                tweak.hasCurrentSound = true;
                const auto t = AiService::run (tweak);
                expect (t.tweak && ! t.judged && std::isnan (t.variants.front().match), "a tweak has no match");
            }
            const auto none = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("vf-tests-no-packs");
            packs::setFolders ({ none.getChildFile ("Packs"), none.getChildFile ("Expansions"),
                                 none.getChildFile ("styles.user.json"), none.getChildFile (".pack-hashes.json") });
            packs::scanNowForTests (false);
        }
    }
};

static ClapTests clapTests;
