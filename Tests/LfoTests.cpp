// PF-047: LFO phase and smooth. The display draws what the engine plays.
#include "TestHelpers.h"
#include "dsp/Lfo.h"
#if ! VF_HEADLESS
#include "ui/Visualizers.h"
#endif

using namespace vf;

namespace
{
    // An LFO stepped `perCycle` times a cycle (free-running at 1 Hz), `cycles` cycles: the values it returns.
    std::vector<float> run (LfoShape shape, float startPhase, float smooth, int perCycle, int cycles, double rate = 1.0)
    {
        const double sr = 48000.0;
        Lfo lfo;
        lfo.prepare (sr, 0x1234u);
        Transport t;
        t.sampleRate = sr;
        const int n = (int) std::lround (sr / rate / perCycle);
        std::vector<float> out;
        for (int i = 0; i < perCycle * cycles; ++i)
            out.push_back (lfo.tick (n, t, 0, shape, false, (float) rate, 0, startPhase, smooth));
        return out;
    }
}

class LfoTests final : public juce::UnitTest
{
public:
    LfoTests() : juce::UnitTest ("LFO phase and smooth (PF-047)", "Prismatic") {}

    void runTest() override
    {
        beginTest ("phase: the shape starts at its offset; 0 and no smoothing play the shape as before");
        {
            const auto plain = run (LfoShape::Sine, 0.0f, 0.0f, 100, 2);
            for (int i = 0; i < 200; ++i)
                expectWithinAbsoluteError (plain[(size_t) i], std::sin (6.2831853f * (float) (i % 100) / 100.0f), 1.0e-4f);
            const auto quarter = run (LfoShape::Sine, 0.25f, 0.0f, 100, 1);
            expectWithinAbsoluteError (quarter[0], 1.0f, 1.0e-4f);
            // Tempo sync: at ppq 0 the shape reads at its offset.
            Lfo lfo;
            lfo.prepare (48000.0, 1);
            Transport t;
            t.sampleRate = 48000.0;
            t.playing = true;
            t.ppqAtStart = 0.0;
            expectWithinAbsoluteError (lfo.tick (32, t, 0, LfoShape::Saw, true, 1.0f, 7, 0.5f), 0.0f, 1.0e-4f);
        }

        beginTest ("smooth rounds the corners, by the same share of the cycle at any rate");
        {
            const auto hard = run (LfoShape::Square, 0.0f, 0.0f, 200, 3);
            const auto soft = run (LfoShape::Square, 0.0f, 0.6f, 200, 3);
            float hardStep = 0.0f, softStep = 0.0f;
            for (size_t i = 201; i < 600; ++i)
            {
                hardStep = std::max (hardStep, std::abs (hard[i] - hard[i - 1]));
                softStep = std::max (softStep, std::abs (soft[i] - soft[i - 1]));
            }
            expect (hardStep > 1.9f && softStep < 0.2f, juce::String (hardStep) + " / " + juce::String (softStep));
            const auto slow = run (LfoShape::Square, 0.0f, 0.6f, 200, 3, 0.5), fast = run (LfoShape::Square, 0.0f, 0.6f, 200, 3, 4.0);
            for (size_t i = 400; i < 600; ++i)
                expectWithinAbsoluteError (slow[i], fast[i], 0.02f);
        }

        beginTest ("random shapes step where the shape as read wraps: smooth random has no jump with an offset");
        {
            const auto v = run (LfoShape::SmoothRandom, 0.5f, 0.0f, 200, 6);
            float worst = 0.0f;
            for (size_t i = 1; i < v.size(); ++i) worst = std::max (worst, std::abs (v[i] - v[i - 1]));
            expect (worst < 0.05f, "largest step " + juce::String (worst, 3));
        }

        beginTest ("synced S&H with Retrig and a note on every step still steps every step (review I3)");
        {
            for (int notesEvery : { 1, 2 })
            {
                Lfo lfo;
                lfo.prepare (48000.0, 0x1234u);
                Transport t;
                t.sampleRate = 48000.0;
                t.bpm = 120.0;
                t.playing = true;
                const int chunk = 32;
                const double samplesPerStep = 48000.0 * 0.5 / 4.0;            // a 16th at 120 bpm
                int steps = 0;
                float last = 0.0f;
                int nextNote = 0;
                for (int pos = 0; pos < (int) (samplesPerStep * 102); pos += chunk)
                {
                    t.ppqAtStart = pos / t.samplesPerBeat();
                    if (pos >= (int) (nextNote * samplesPerStep))           // a note on the grid retriggers
                    {
                        lfo.retrigger();
                        nextNote += notesEvery;
                    }
                    const float v = lfo.tick (chunk, t, 0, LfoShape::SampleHold, true, 1.0f, 13, 0.0f, 0.0f);   // 1/16
                    if (pos > 0 && std::abs (v - last) > 1.0e-6f) ++steps;
                    last = v;
                }
                expect (steps >= 100, juce::String (steps) + " steps in 102 sixteenths (notes every " + juce::String (notesEvery) + ")");
            }
        }

       #if ! VF_HEADLESS   // needs the processor (not in the headless build)
        beginTest ("the LFO display draws the engine's curve (phase and smooth in)");
        {
            for (auto [shape, phase, smooth] : std::initializer_list<std::tuple<LfoShape, float, float>> {
                     { LfoShape::Sine, 0.3f, 0.0f }, { LfoShape::Square, 0.0f, 0.5f }, { LfoShape::Triangle, 0.75f, 0.3f }, { LfoShape::Saw, 0.1f, 0.8f } })
            {
                const auto engine = run (shape, phase, smooth, 100, 3);
                const auto shown = ui::LfoDisplay::curve (shape, phase, smooth, 100, 2);
                float worst = 0.0f;
                for (size_t i = 0; i < 200; ++i) worst = std::max (worst, std::abs (engine[100 + i] - shown[i]));
                expect (worst < 0.03f, "shape " + juce::String ((int) shape) + ": differs by " + juce::String (worst, 3));
            }
        }
       #endif
    }
};

static LfoTests lfoTests;
