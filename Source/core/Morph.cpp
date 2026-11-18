#include "Morph.h"
#include "../ai/PatchGenerator.h"
#include <random>

namespace vf::morph
{

namespace
{
    struct Tables
    {
        std::array<bool, (size_t) kNumParams> morphable {};
        std::array<juce::NormalisableRange<float>, (size_t) kNumParams> ranges;
        std::array<bool, (size_t) kNumParams> continuous {};
    };

    const Tables& tables()
    {
        static const Tables t = []
        {
            Tables r;
            for (const auto& s : paramTable())
            {
                const auto i = (size_t) idx (s.index);
                r.morphable[i] = s.scope == Scope::Sound || s.scope == Scope::Fx;
                r.continuous[i] = s.kind == Kind::Float;
                r.ranges[i] = s.range();
            }
            return r;
        }();
        return t;
    }

    // Switches that fade through a level / mix instead of flipping at the nearest corner.
    struct OnAmount { P on, amount; };
    constexpr OnAmount kFades[] {
        { P::AOn, P::ALevel }, { P::BOn, P::BLevel }, { P::DrvOn, P::DrvMix }, { P::SqOn, P::SqDepth },
        { P::MfxOn, P::MfxMix }, { P::GfxOn, P::GfxMix }, { P::DlyOn, P::DlyMix }, { P::RevOn, P::RevMix },
        { P::PumpOn, P::PumpDepth }, { P::DimOn, P::DimMix }, { P::TrOn, P::TrLevel },
    };
}

void warm() { (void) tables(); }

std::array<float, 4> weights (float x, float y) noexcept
{
    x = juce::jlimit (0.0f, 1.0f, x);
    y = juce::jlimit (0.0f, 1.0f, y);
    return { (1.0f - x) * (1.0f - y), x * (1.0f - y), (1.0f - x) * y, x * y };
}

int nearest (float x, float y) noexcept
{
    return (x >= 0.5f ? 1 : 0) + (y >= 0.5f ? 2 : 0);
}

std::pair<float, float> cornerPosition (int corner) noexcept
{
    return { (corner & 1) != 0 ? 1.0f : 0.0f, (corner & 2) != 0 ? 1.0f : 0.0f };
}

void blend (const Corners& c, float x, float y, Patch& target) noexcept
{
    const auto& t = tables();
    const auto w = weights (x, y);
    const auto& near = c.p[(size_t) nearest (x, y)];

    for (size_t i = 0; i < (size_t) kNumParams; ++i)
    {
        if (! t.morphable[i])
            continue;
        if (t.continuous[i])
        {
            const auto& r = t.ranges[i];
            float n = 0.0f;
            for (size_t k = 0; k < 4; ++k)
                n += w[k] * r.convertTo0to1 (juce::jlimit (r.start, r.end, c.p[k].v[i]));
            target.v[i] = r.convertFrom0to1 (juce::jlimit (0.0f, 1.0f, n));
        }
        else
            target.v[i] = near.v[i];
    }

    // Effects / oscillators: on while any corner that contributes has them on; the mix fades.
    for (const auto& f : kFades)
    {
        const auto on = (size_t) idx (f.on), amt = (size_t) idx (f.amount);
        const auto& r = t.ranges[amt];
        bool any = false;
        float n = 0.0f;
        for (size_t k = 0; k < 4; ++k)
            if (c.p[k].v[on] >= 0.5f)
            {
                any = any || w[k] > 1.0e-4f;
                n += w[k] * r.convertTo0to1 (juce::jlimit (r.start, r.end, c.p[k].v[amt]));
            }
        target.v[on] = any ? 1.0f : 0.0f;
        target.v[amt] = r.convertFrom0to1 (juce::jlimit (0.0f, 1.0f, n));
    }

    // Modulation routes: the nearest corner's route, its amount faded by the corners that share it.
    for (int s = 0; s < kNumModSlots; ++s)
    {
        const auto src = (size_t) idx (modSrc (s)), dst = (size_t) idx (modDst (s)), amt = (size_t) idx (modAmt (s));
        const auto inv = (size_t) idx (modInv (s));
        float a = 0.0f;
        for (size_t k = 0; k < 4; ++k)
            if (juce::roundToInt (c.p[k].v[src]) == juce::roundToInt (near.v[src])
                && juce::roundToInt (c.p[k].v[dst]) == juce::roundToInt (near.v[dst])
                && juce::roundToInt (c.p[k].v[inv]) == juce::roundToInt (near.v[inv]))
                a += w[k] * c.p[k].v[amt];
        target.v[src] = near.v[src];
        target.v[dst] = near.v[dst];
        target.v[inv] = near.v[inv];
        target.v[amt] = a;
    }
}

Patch dice (const Patch& current, float amount, uint32_t seed, uint32_t locks)
{
    amount = juce::jlimit (0.0f, 1.0f, amount);
    Patch p = current;
    if (amount <= 0.0f)
        return p;

    std::mt19937 rng (seed == 0 ? 1u : seed);
    std::normal_distribution<float> gauss (0.0f, 1.0f);
    std::uniform_real_distribution<float> uni (0.0f, 1.0f);
    const float sigma = 0.22f * amount;

    auto nudge = [&] (P param, float scale)
    {
        const auto& s = spec (param);
        p[param] = s.denormalise (juce::jlimit (0.0f, 1.0f, s.normalise (p[param]) + gauss (rng) * sigma * scale));
    };
    auto chance = [&] (float probability) { return uni (rng) < probability * amount; };

    // Oscillators: shape, width, blend (tuning stays).
    if (p.on (P::AOn)) { nudge (P::APos, 1.2f); nudge (P::ADetune, 0.6f); nudge (P::ASpread, 0.5f); }
    if (p.on (P::BOn)) { nudge (P::BPos, 1.2f); nudge (P::BDetune, 0.6f); nudge (P::BSpread, 0.5f); nudge (P::BLevel, 0.5f); }
    if (p[P::FmAmount] > 0.01f || chance (0.2f)) nudge (P::FmAmount, 0.6f);
    if (p[P::SubLevel] > 0.01f) nudge (P::SubLevel, 0.4f);
    if (p[P::NoiseLevel] > 0.01f) nudge (P::NoiseLevel, 0.4f);
    if (chance (0.25f)) p[P::ATable] = (float) (((int) p[P::ATable] + 1 + (int) (uni (rng) * 5.0f)) % choices::tables().size());
    if (p.on (P::BOn) && chance (0.25f)) p[P::BTable] = (float) (((int) p[P::BTable] + 1 + (int) (uni (rng) * 5.0f)) % choices::tables().size());

    // Filter: brightness and bite; the type may change within the low-pass family.
    nudge (P::FltCutoff, 1.0f);
    nudge (P::FltRes, 0.7f);
    nudge (P::FltEnvAmt, 0.8f);
    if (p[P::FltDrive] > 0.01f) nudge (P::FltDrive, 0.5f);
    static constexpr FilterType lowPass[] { FilterType::LP12, FilterType::LP24, FilterType::Ladder, FilterType::Diode, FilterType::Scream };
    const auto type = (FilterType) p.choice (P::FltType);
    if (std::find (std::begin (lowPass), std::end (lowPass), type) != std::end (lowPass) && chance (0.3f))
        p[P::FltType] = (float) lowPass[(size_t) (uni (rng) * 4.99f)];
    if (p.on (P::Flt2On)) { nudge (P::Flt2Cutoff, 0.8f); nudge (P::Flt2Res, 0.5f); }

    // Envelopes: keep the shape class (a pluck stays a pluck), vary its timing.
    nudge (P::AmpD, 0.5f);
    nudge (P::AmpR, 0.5f);
    if (p[P::AmpA] > 0.05f) nudge (P::AmpA, 0.4f);
    if (p[P::AmpS] > 0.05f) nudge (P::AmpS, 0.3f);
    nudge (P::FltA, 0.5f);
    nudge (P::FltD, 0.6f);
    nudge (P::FltS, 0.5f);

    // Modulation: amounts of the routes that exist, LFO speed.
    for (int s = 0; s < kNumModSlots; ++s)
        if (p.choice (modSrc (s)) != 0 && p.choice (modDst (s)) != 0)
            nudge (modAmt (s), 0.6f);
    if (! p.on (P::Lfo1Sync)) nudge (P::Lfo1Rate, 0.5f);

    // Effects: sends and character.
    if (p.on (P::DrvOn)) nudge (P::DrvAmt, 0.6f);
    if (p.on (P::MfxOn)) { nudge (P::MfxMix, 0.5f); nudge (P::MfxDepth, 0.5f); }
    if (p.on (P::GfxOn)) nudge (P::GfxMix, 0.5f);
    if (p.on (P::DlyOn)) { nudge (P::DlyMix, 0.5f); nudge (P::DlyFeedback, 0.4f); }
    if (p.on (P::RevOn)) { nudge (P::RevMix, 0.5f); nudge (P::RevDecay, 0.5f); nudge (P::RevSize, 0.4f); }
    if (p.on (P::RevOn) && chance (0.15f)) p[P::RevType] = (float) (int) (uni (rng) * 4.99f);
    if (p.on (P::DlyOn) && chance (0.15f)) p[P::DlyMode] = (float) (int) (uni (rng) * 2.99f);

    generator::applyLocks (p, current, locks);
    p.clampAll();
    return p;
}

std::unique_ptr<juce::XmlElement> toXml (const Corners& corners)
{
    auto xml = std::make_unique<juce::XmlElement> ("Morph");
    const auto& t = tables();
    for (const auto& c : corners.p)
    {
        auto* e = xml->createNewChildElement ("Corner");
        for (const auto& s : paramTable())
            if (t.morphable[(size_t) idx (s.index)])
                e->setAttribute (s.id, (double) c[s.index]);
    }
    return xml;
}

std::optional<Corners> fromXml (const juce::XmlElement& xml, const Patch& fallback)
{
    Corners corners;
    int k = 0;
    for (auto* e : xml.getChildWithTagNameIterator ("Corner"))
    {
        if (k >= 4) break;
        Patch p = fallback;
        for (const auto& s : paramTable())
            if (e->hasAttribute (s.id) && tables().morphable[(size_t) idx (s.index)])
                p[s.index] = s.clamp ((float) e->getDoubleAttribute (s.id));
        corners.p[(size_t) k++] = p;
    }
    if (k != 4)
        return std::nullopt;
    return corners;
}

} // namespace vf::morph
