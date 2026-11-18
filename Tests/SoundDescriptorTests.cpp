// Tests on what generated sounds actually sound like (rendered and measured), not their parameters.
#include <juce_core/juce_core.h>
#include "ai/AiService.h"
#include "analysis/AudioFeatures.h"
#include "presets/PresetManager.h"
#include "render/OfflineRenderer.h"

using namespace vf;

namespace
{
    GeneratedPatch first (const juce::String& prompt)
    {
        AiService::Request req;
        req.prompt = prompt;
        auto r = AiService::run (req);
        return r.variants.empty() ? GeneratedPatch() : r.variants.front();
    }

    juce::AudioBuffer<float> phrase (const GeneratedPatch& g)
    {
        return offline::render (g.patch, offline::phraseFor (g.role));
    }

    // Energy share below ~120 Hz (two cascaded one-pole low-passes).
    float lowFraction (const juce::AudioBuffer<float>& b, double sr = 44100.0)
    {
        const float a = std::exp (-2.0f * 3.14159265f * 120.0f / (float) sr);
        double low = 0.0, all = 0.0;
        for (int ch = 0; ch < b.getNumChannels(); ++ch)
        {
            float z1 = 0.0f, z2 = 0.0f;
            const float* x = b.getReadPointer (ch);
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                z1 = x[i] + a * (z1 - x[i]);
                z2 = z1 + a * (z2 - z1);
                low += (double) z2 * z2;
                all += (double) x[i] * x[i];
            }
        }
        return all > 0.0 ? (float) (low / all) : 0.0f;
    }
}

class SoundDescriptorTests final : public juce::UnitTest
{
public:
    SoundDescriptorTests() : juce::UnitTest ("Sound descriptors of generated patches", "M3") {}

    void runTest() override
    {
        beginTest ("cold pads are much brighter than warm pads");
        {
            const auto cold = features::analyse (phrase (first ("cold pads")), 44100.0, 3.0);
            const auto warm = features::analyse (phrase (first ("warm pads")), 44100.0, 3.0);
            logMessage ("cold " + juce::String (cold.centroidMean) + " Hz, warm " + juce::String (warm.centroidMean) + " Hz");
            expect (cold.centroidMean > warm.centroidMean * 2.0f);
        }

        beginTest ("dreamy / space pads swell in slowly");
        for (auto prompt : { "dreamy pad", "space dive ambient", "cathedral pad", "soft pad" })
        {
            const auto g = first (prompt);
            expect (g.patch[P::AmpA] >= 0.3f, juce::String (prompt) + " attack " + juce::String (g.patch[P::AmpA]));
        }

        beginTest ("soft is never snappier than punchy, per role");
        for (auto role : { "pad", "pluck", "bass", "lead", "keys", "stab" })
        {
            const auto soft = first (juce::String ("soft ") + role);
            const auto punchy = first (juce::String ("punchy ") + role);
            expect (soft.patch[P::AmpA] >= punchy.patch[P::AmpA], juce::String (role) + ": soft " + juce::String (soft.patch[P::AmpA])
                                                                   + " < punchy " + juce::String (punchy.patch[P::AmpA]));
        }

        beginTest ("a cold kick keeps its low end");
        {
            const auto coldKit = AiService::run ([] { AiService::Request r; r.prompt = "cold techno drums"; return r; }());
            const auto warmKit = AiService::run ([] { AiService::Request r; r.prompt = "warm house drums"; return r; }());
            expect (! coldKit.variants.empty() && coldKit.variants.front().role == Role::Kick);
            const float cold = lowFraction (phrase (coldKit.variants.front()));
            const float warm = lowFraction (phrase (warmKit.variants.front()));
            logMessage ("low fraction: cold kick " + juce::String (cold, 3) + ", warm kick " + juce::String (warm, 3));
            expect (cold > 0.35f && cold > warm * 0.75f);
            expect (coldKit.variants.front().patch[P::RevMix] <= 0.05f || coldKit.variants.front().patch[P::RevOn] < 0.5f);
        }

        beginTest ("basses stay dry");
        for (auto prompt : { "dark rolling techno bass", "melodic techno bass", "deadmau5 bass", "acid techno bass" })
        {
            const auto g = first (prompt);
            const float rev = g.patch[P::RevOn] > 0.5f ? g.patch[P::RevMix] : 0.0f;
            const float dly = g.patch[P::DlyOn] > 0.5f ? g.patch[P::DlyMix] : 0.0f;
            expect (rev < 0.12f && dly < 0.12f, juce::String (prompt) + ": reverb " + juce::String (rev) + ", delay " + juce::String (dly));
        }

        beginTest ("a named waveform is used");
        {
            const auto g = first ("square bass");
            expect (std::abs (g.patch[P::APos] - 5.0f / 7.0f) < 0.02f);
        }

        beginTest ("every factory prompt: on target or peak-limited, never clipping");
        {
            int onTarget = 0, limited = 0, bad = 0;
            for (const auto& [prompt, category] : presets::factoryPrompts())
            {
                const auto g = first (prompt);
                const auto audio = phrase (g);
                const float loud = offline::loudnessDb (audio);
                const float peak = offline::peakDb (audio);
                if (std::abs (loud - offline::kTargetLoudness) <= 2.0f) ++onTarget;
                else if (peak >= offline::kPeakCeilingDb - 0.75f && loud < offline::kTargetLoudness) ++limited;
                else { ++bad; logMessage ("  off target: " + prompt + " " + juce::String (loud, 1) + " LU, peak " + juce::String (peak, 1)); }
                expect (peak <= -1.0f, prompt + " peaks at " + juce::String (peak, 1) + " dBFS");
            }
            logMessage ("factory loudness: " + juce::String (onTarget) + " on target, " + juce::String (limited) + " peak-limited, " + juce::String (bad) + " off");
            expectEquals (bad, 0);
        }
    }
};

static SoundDescriptorTests soundDescriptorTests;
