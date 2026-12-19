#include <juce_core/juce_core.h>
#include "params/Macros.h"
#include "params/Patch.h"
#include <set>

using namespace vf;

class ParamTableTests final : public juce::UnitTest
{
public:
    ParamTableTests() : juce::UnitTest ("ParamTable", "M1") {}

    void runTest() override
    {
        beginTest ("table size, unique ids, enum order");
        {
            const auto& t = paramTable();
            expectEquals ((int) t.size(), kNumParams);
            std::set<juce::String> ids;
            for (int i = 0; i < kNumParams; ++i)
            {
                expect (idx (t[(size_t) i].index) == i, "entry out of enum order: " + t[(size_t) i].id);
                expect (t[(size_t) i].id.isNotEmpty());
                expect (ids.insert (t[(size_t) i].id).second, "duplicate id " + t[(size_t) i].id);
                expectEquals (findParamIndex (t[(size_t) i].id), i);
            }
            expectEquals (findParamIndex ("does_not_exist"), -1);
        }

        beginTest ("defaults in range, choices valid, normalise round-trip");
        for (const auto& s : paramTable())
        {
            expect (s.def >= s.min - 1.0e-6f && s.def <= s.max + 1.0e-6f, "default out of range: " + s.id);
            if (s.kind == Kind::Choice)
                expect (s.choices.size() >= 2, "choice needs >= 2 options: " + s.id);
            for (float n : { 0.0f, 0.25f, 0.5f, 0.77f, 1.0f })
            {
                const float real = s.denormalise (n);
                const float back = s.denormalise (s.normalise (real));
                expectWithinAbsoluteError (back, real, std::max (1.0e-3f, std::abs (real) * 1.0e-4f), s.id);
            }
            expectEquals (s.clamp (std::numeric_limits<float>::quiet_NaN()), s.def);
        }

        beginTest ("host order: <= 64 automatable, macros first, no duplicates");
        {
            const auto& order = hostOrder();
            expect (order.size() <= 64);
            for (int m = 0; m < kNumMacros; ++m)
                expect (order[(size_t) m] == P::MacroEnergy + m);
            std::set<int> seen;
            for (auto p : order)
                expect (seen.insert (idx (p)).second);

            int automatable = 0;
            for (const auto& s : paramTable())
                automatable += s.automatable ? 1 : 0;
            expectEquals (automatable, (int) (order.size() + automatableInPlace().size()));
            expect (automatable <= 64, "Live auto-populates its device panel only for 64 or fewer");
            for (auto p : automatableInPlace())
                expect (seen.count (idx (p)) == 0, "in place, not in the host order: " + spec (p).id);

           #if ! VF_HEADLESS
            auto layout = createParameterLayout();
            juce::ignoreUnused (layout);
           #endif
        }

        beginTest ("scopes");
        {
            expect (spec (P::FltCutoff).scope == Scope::Sound);
            expect (spec (P::RevMix).scope == Scope::Fx);
            expect (spec (P::MacroEnergy).scope == Scope::Performance);
            expect (spec (P::SceneBuild).scope == Scope::Performance);
            expect (spec (P::VibeKey).scope == Scope::Session);
            expect (spec (P::MasterGain).scope == Scope::Session);
        }

        beginTest ("choice lists match enums");
        {
            expectEquals (choices::modSources().size(), (int) ModSrc::Count);
            expectEquals (choices::modDestinations().size(), (int) ModDst::Count);
            expectEquals (spec (P::FltType).choices.size(), (int) FilterType::Scream + 1);
            expect (spec (P::Flt2Type).choices == spec (P::FltType).choices);
            expectEquals (spec (P::DrvType).choices.size(), (int) DriveType::Transformer + 1);
            expectEquals (spec (P::RevType).choices.size(), (int) ReverbType::Shimmer + 1);
            expectEquals (spec (P::DlyMode).choices.size(), (int) DelayMode::Reverse + 1);
            expectEquals (choices::modFxModes().size(), 5);
            expectEquals (choices::syncDivisions().size(), 17);
            expectWithinAbsoluteError (choices::divisionInBeats (7), 1.0, 1e-9);   // 1/4
        }

        beginTest ("macros: 0.5 is identity");
        {
            Patch base = Patch::defaults();
            Patch out;
            applyMacros (base, out);
            for (int i = 0; i < kNumParams; ++i)
                expectEquals (out.v[(size_t) i], base.v[(size_t) i]);
        }

        beginTest ("macros: extremes reach targets and force effects on");
        {
            Patch base = Patch::defaults();
            base[P::RevOn] = 0.0f;
            base[P::MacroSpace] = 1.0f;
            Patch out;
            applyMacros (base, out);
            expect (out.on (P::RevOn));
            expectWithinAbsoluteError (out[P::RevMix], 0.7f, 1e-4f);

            base[P::MacroSpace] = 0.0f;
            applyMacros (base, out);
            expectWithinAbsoluteError (out[P::RevMix], 0.0f, 1e-4f);

            base = Patch::defaults();
            base[P::MacroTone] = 0.0f;
            applyMacros (base, out);
            expectWithinAbsoluteError (out[P::FltCutoff], 60.0f, 0.5f);
            base[P::MacroTone] = 0.75f;
            applyMacros (base, out);
            expect (out[P::FltCutoff] > base[P::FltCutoff] && out[P::FltCutoff] < 20000.0f);
        }
    }
};

static ParamTableTests paramTableTests;
