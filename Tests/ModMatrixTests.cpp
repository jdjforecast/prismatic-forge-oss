// PF-043: modulation matrix with 16 slots and an invert switch per slot (appended, non-automatable).
#include "TestHelpers.h"
#include "core/Morph.h"
#include "ai/PatchEdit.h"
#include "ai/Recipes.h"
#include "render/OfflineRenderer.h"

using namespace vf;
using namespace vf::edit;

namespace
{
    // One note's level (fx off, no velocity scaling) with a route in `slot`.
    double levelDb (int slot, ModSrc source, float amount, bool invert, int note = 60, float velocity = 0.8f)
    {
        Patch p = Patch::defaults();
        for (auto id : { P::DrvOn, P::SqOn, P::MfxOn, P::GfxOn, P::DlyOn, P::RevOn, P::PumpOn }) off (p, id);
        set (p, P::AmpVel, 0.0f);
        set (p, P::AmpS, 1.0f);
        set (p, P::M8Amt, 0.0f);                                  // the Movement slot's default route off
        if (slot >= 0)
        {
            set (p, modSrc (slot), (float) source);
            set (p, modDst (slot), (float) ModDst::Amp);
            set (p, modAmt (slot), amount);
            set (p, modInv (slot), invert ? 1.0f : 0.0f);
        }
        RenderSpec spec;
        spec.sampleRate = 48000.0;
        spec.seconds = 0.4;
        spec.fx = false;
        spec.notes = { { 0.0, 0.35, note, velocity } };
        const auto b = offline::render (p, spec);
        double e = 0.0;
        for (int i = 4800; i < 14400; ++i) e += (double) b.getSample (0, i) * b.getSample (0, i);
        return 10.0 * std::log10 (e / 9600.0);
    }
}

class ModMatrixTests final : public juce::UnitTest
{
public:
    ModMatrixTests() : juce::UnitTest ("Mod matrix 16 slots + invert (PF-043)", "Prismatic") {}

    void runTest() override
    {
        beginTest ("slots 9-16 and the invert switches are appended, non-automatable, version hint 2");
        {
            expectEquals (kNumModSlots, 16);
            for (int s = 0; s < kNumModSlots; ++s)
            {
                const juce::String n (s + 1);
                expectEquals (spec (modSrc (s)).id, "mod" + n + "_src");
                expectEquals (spec (modDst (s)).id, "mod" + n + "_dst");
                expectEquals (spec (modAmt (s)).id, "mod" + n + "_amt");
                expectEquals (spec (modInv (s)).id, "mod" + n + "_inv");
                for (auto q : { modSrc (s), modDst (s), modAmt (s), modInv (s) })
                {
                    expect (isModParam (q));
                    if (s >= 8 || q == modInv (s))
                        expect (! spec (q).automatable && spec (q).versionHint == 2, spec (q).id);
                }
            }
            expect (! isModParam (P::MacroEnergy) && ! isModParam (P::Quality));
        }

        beginTest ("a route in slot 12 plays like the same route in slot 2");
        {
            const double two = levelDb (1, ModSrc::Velocity, -0.5f, false), twelve = levelDb (11, ModSrc::Velocity, -0.5f, false);
            expectWithinAbsoluteError (twelve, two, 1.0e-6);
            expect (two < levelDb (-1, ModSrc::Off, 0.0f, false) - 3.0, "the route does something");
        }

        beginTest ("invert: a one-way source becomes 1 - x, a two-way source -x");
        {
            // Velocity 0.8, amount -0.5 on Amp: 1 - 0.4 = 0.6 plain, 1 - 0.1 = 0.9 inverted.
            const double plain = levelDb (12, ModSrc::Velocity, -0.5f, false), inverted = levelDb (12, ModSrc::Velocity, -0.5f, true);
            expectWithinAbsoluteError (inverted - plain, 20.0 * std::log10 (0.9 / 0.6), 0.05);
            // Key track at C5 (72): (72 - 60) / 60 = 0.2; amount 0.5: 1.1 plain, 0.9 inverted.
            const double up = levelDb (14, ModSrc::KeyTrack, 0.5f, false, 72), down = levelDb (14, ModSrc::KeyTrack, 0.5f, true, 72);
            expectWithinAbsoluteError (up - down, 20.0 * std::log10 (1.1 / 0.9), 0.05);
        }

        beginTest ("recipes fill slots 1-7, then 9-16 (slot 8 stays the Movement macro's)");
        {
            Patch p = Patch::defaults();
            for (int i = 0; i < 9; ++i)
                recipes::addModRoute (p, ModSrc::Lfo2, (ModDst) ((int) ModDst::Pitch + i), 0.1f * (float) (i + 1));
            for (int s = 0; s < 7; ++s)
                expectEquals (p.choice (modSrc (s)), (int) ModSrc::Lfo2);
            expectEquals (p.choice (P::M8Src), (int) ModSrc::Lfo1, "the Movement slot keeps its route");
            expectEquals (p.choice (modSrc (8)), (int) ModSrc::Lfo2);
            expectEquals (p.choice (modSrc (9)), (int) ModSrc::Lfo2);
            expectEquals (p.choice (modSrc (10)), (int) ModSrc::Off);
        }

        beginTest ("Morph: a route's invert goes with it; a corner that inverts it does not add to its amount");
        {
            morph::warm();
            morph::Corners c;
            for (auto& p : c.p) p = Patch::defaults();
            for (size_t k = 0; k < 4; ++k)
            {
                c.p[k][modSrc (0)] = (float) (int) ModSrc::Lfo1;
                c.p[k][modDst (0)] = (float) (int) ModDst::Cutoff;
                c.p[k][modAmt (0)] = 0.5f;
                c.p[k][modInv (0)] = k == 1 ? 1.0f : 0.0f;          // only B (top right) inverts the route
            }
            for (auto [x, y, inverted] : std::initializer_list<std::tuple<float, float, bool>> { { 0.2f, 0.5f, false }, { 0.9f, 0.1f, true } })
            {
                auto t = Patch::defaults();
                morph::blend (c, x, y, t);
                const auto w = morph::weights (x, y);
                expect ((t[modInv (0)] > 0.5f) == inverted, "the nearest corner's invert");
                const float expected = inverted ? w[1] * 0.5f : (w[0] + w[2] + w[3]) * 0.5f;
                expectWithinAbsoluteError (t[modAmt (0)], expected, 1.0e-5f, "only corners with the same route and invert add up");
            }
        }
    }
};

static ModMatrixTests modMatrixTests;
