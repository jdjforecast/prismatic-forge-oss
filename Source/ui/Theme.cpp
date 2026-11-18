#include "Theme.h"
#include <VibeForgeData.h>

namespace vf::ui::type
{

namespace
{
    // Variable fonts from Resources/fonts (google/fonts, SIL OFL 1.1), instanced at the spec weights.
    struct Faces
    {
        juce::Typeface::Ptr groteskSemiBold, interRegular, interMedium, interSemiBold, mono;
    };

    juce::Typeface::Ptr weighted (const juce::Typeface::Ptr& base, float weight)
    {
        if (base == nullptr)
            return nullptr;
        const juce::FontVariableSetting settings[] { { juce::FontFeatureTag ("wght"), weight } };
        if (auto t = base->cloneWithVariableSettings (settings))
            return t;
        return base;
    }

    const Faces& faces()
    {
        static const Faces f = []
        {
            auto load = [] (const char* data, int size)
            {
                return juce::Typeface::createSystemTypefaceFor (data, (size_t) size);
            };
            const auto grotesk = load (VibeForgeData::SpaceGroteskVariable_ttf, VibeForgeData::SpaceGroteskVariable_ttfSize);
            const auto inter = load (VibeForgeData::InterVariable_ttf, VibeForgeData::InterVariable_ttfSize);
            const auto mono = load (VibeForgeData::JetBrainsMonoVariable_ttf, VibeForgeData::JetBrainsMonoVariable_ttfSize);
            return Faces { weighted (grotesk, 600.0f), weighted (inter, 400.0f), weighted (inter, 500.0f),
                           weighted (inter, 600.0f), weighted (mono, 400.0f) };
        }();
        return f;
    }

    juce::Font make (const juce::Typeface::Ptr& face, float height, float tracking = 0.0f, bool fallbackBold = false)
    {
        if (face == nullptr)
            return juce::Font (juce::FontOptions (height, fallbackBold ? juce::Font::bold : juce::Font::plain).withKerningFactor (tracking));
        return juce::Font (juce::FontOptions (face).withHeight (height).withKerningFactor (tracking));
    }
}

juce::Font header (float height) { return make (faces().groteskSemiBold, height, 0.04f, true); }
juce::Font preset (float height) { return make (faces().groteskSemiBold, height, 0.0f, true); }
juce::Font label (float height)  { return make (faces().interMedium, height, height < 10.0f ? 0.06f : 0.0f); }
juce::Font body (float height, bool bold) { return make (bold ? faces().interSemiBold : faces().interRegular, height, 0.0f, bold); }
juce::Font value (float height)  { return make (faces().mono, height); }

juce::Typeface::Ptr sans (bool bold) { return bold ? faces().interSemiBold : faces().interRegular; }

} // namespace vf::ui::type
