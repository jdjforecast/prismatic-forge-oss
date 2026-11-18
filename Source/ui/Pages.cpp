#include "Pages.h"
#include "Help.h"
#include "Visualizers.h"

namespace vf::ui
{

void Page::resized()
{
    layoutRows (getLocalBounds());
}

void Page::layoutRows (juce::Rectangle<int> area)
{
    float totalH = 0.0f;
    for (const auto& r : rows) totalH += r.heightWeight;

    const int available = area.getHeight() - sizes::gap * juce::jmax (0, (int) rows.size() - 1);
    for (size_t ri = 0; ri < rows.size(); ++ri)
    {
        const auto& row = rows[ri];
        const int h = ri + 1 == rows.size() ? area.getHeight() : (int) ((float) available * row.heightWeight / totalH);
        auto rowArea = area.removeFromTop (h);
        area.removeFromTop (sizes::gap);

        float totalW = 0.0f;
        for (const auto& [c, w] : row.items) totalW += w;
        const int availableW = rowArea.getWidth() - sizes::gap * juce::jmax (0, (int) row.items.size() - 1);
        for (size_t i = 0; i < row.items.size(); ++i)
        {
            const auto& [comp, weight] = row.items[i];
            const int w = i + 1 == row.items.size() ? rowArea.getWidth() : (int) ((float) availableW * weight / totalW);
            comp->setBounds (rowArea.removeFromLeft (w));
            rowArea.removeFromLeft (sizes::gap);
        }
    }
}

void Page::paint (juce::Graphics& g)
{
    std::vector<juce::Rectangle<int>> cards;
    std::function<void (juce::Component&)> collect = [&] (juce::Component& c)
    {
        for (auto* child : c.getChildren())
        {
            if (! child->isVisible() || child->getProperties()["overlay"])   // a pop-over draws its own shadow
                continue;
            if (dynamic_cast<Panel*> (child) != nullptr || child->getProperties()["card"])
                cards.push_back (getLocalArea (child->getParentComponent(), child->getBounds()));
            else
                collect (*child);
        }
    };
    collect (*this);

    uint64_t key = 1469598103934665603ull;
    for (const auto& r : cards)
        for (int v : { r.getX(), r.getY(), r.getWidth(), r.getHeight() })
            key = (key ^ (uint64_t) (uint32_t) v) * 1099511628211ull;

    shadows.draw (g, getLocalBounds(), key, [&cards] (juce::Graphics& sg, juce::Rectangle<int>)
    {
        for (const auto& r : cards)
            chassis::drawCardShadow (sg, r.toFloat().reduced (0.5f));
    });
}

//==============================================================================
namespace
{
    // An oscillator's waveform with its unison options under it (SQ-03): where notes start the wave (Phase) and how
    // the unison voices spread their pitch (Detune).
    class OscVisual final : public juce::Component
    {
    public:
        OscVisual (UiContext& ctx, P table, P position, P on, juce::Colour accent, P phaseParam, P curveParam)
            : wave (ctx, table, position, on, accent), phase (ctx, phaseParam, {}), curve (ctx, curveParam, {})
        {
            for (auto* c : std::initializer_list<juce::Component*> { &wave, &phase, &curve })
                addAndMakeVisible (*c);
        }

        void resized() override
        {
            auto r = getLocalBounds();
            auto options = r.removeFromBottom (2 * kRow + 4);
            r.removeFromBottom (6);
            wave.setBounds (r);
            auto row = [&options] { auto line = options.removeFromTop (kRow); options.removeFromTop (4); return line; };
            phase.setBounds (row().withTrimmedLeft (kLabel));
            curve.setBounds (row().withTrimmedLeft (kLabel));
        }

        void paint (juce::Graphics& g) override
        {
            g.setFont (font (sizes::optionLabelFont));
            g.setColour (colours::textDim);
            g.drawText ("Phase", juce::Rectangle<int> (0, phase.getY(), kLabel - 4, kRow), juce::Justification::centredLeft);
            g.drawText ("Detune", juce::Rectangle<int> (0, curve.getY(), kLabel - 4, kRow), juce::Justification::centredLeft);
        }

    private:
        static constexpr int kRow = sizes::optionRowH, kLabel = sizes::optionLabelW;
        WaveDisplay wave;
        ChoiceBox phase, curve;
    };
}

//==============================================================================
SoundPage::SoundPage (UiContext& c) : Page (c)
{
    // Role colours (SPEC 8.1): oscillators = wavetable motion (violet), levels amber, filter and
    // envelopes magenta, time / pitch cyan.
    auto* a = panel ("Osc A", P::AOn, colours::violet);
    a->makeVisual<OscVisual> (true, 0.42f, ctx, P::ATable, P::APos, P::AOn, colours::violet, P::APhase, P::ADetuneCurve);
    a->make<ChoiceBox> (ctx, P::ATable, "Table");
    a->make<Knob> (ctx, P::APos, "Position");
    a->make<Knob> (ctx, P::ALevel, "Level");
    a->make<Knob> (ctx, P::AOct, "Octave");
    a->make<Knob> (ctx, P::ASemi, "Semi");
    a->make<Knob> (ctx, P::AFine, "Fine");
    a->make<Knob> (ctx, P::AUnison, "Unison");
    a->make<Knob> (ctx, P::ADetune, "Detune");
    a->make<Knob> (ctx, P::ASpread, "Spread");
    a->setColumns (3);

    auto* b = panel ("Osc B", P::BOn, colours::violet);
    b->makeVisual<OscVisual> (true, 0.36f, ctx, P::BTable, P::BPos, P::BOn, colours::violet, P::BPhase, P::BDetuneCurve);
    b->make<ChoiceBox> (ctx, P::BTable, "Table");
    b->make<Knob> (ctx, P::BPos, "Position");
    b->make<Knob> (ctx, P::BLevel, "Level");
    b->make<Knob> (ctx, P::BOct, "Octave");
    b->make<Knob> (ctx, P::BSemi, "Semi");
    b->make<Knob> (ctx, P::FmAmount, "FM > A");
    b->make<Knob> (ctx, P::BFine, "Fine");
    b->make<Knob> (ctx, P::BUnison, "Unison");
    b->make<Knob> (ctx, P::BDetune, "Detune");
    b->make<Knob> (ctx, P::BSpread, "Spread");
    b->make<Toggle> (ctx, P::BSync, "Sync");
    b->setColumns (4);

    auto* sn = panel ("Sub / Noise", std::nullopt, colours::amber);
    sn->make<Knob> (ctx, P::SubLevel, "Sub");
    sn->make<Knob> (ctx, P::NoiseLevel, "Noise");
    sn->make<ChoiceBox> (ctx, P::SubShape, "Sub shape");
    sn->make<ChoiceBox> (ctx, P::NoiseType, "Noise type");
    sn->make<ChoiceBox> (ctx, P::SubOct, "Sub octave");
    sn->setColumns (2);

    auto* f = panel ("Filter", std::nullopt, colours::magenta);
    f->makeVisual<FilterDisplay> (false, 0.36f, ctx, colours::magenta);
    f->make<ChoiceBox> (ctx, P::FltType, "Type");
    f->make<Knob> (ctx, P::FltCutoff, "Cutoff");
    f->make<Knob> (ctx, P::FltRes, "Resonance");
    f->make<Knob> (ctx, P::FltDrive, "Drive");
    f->make<Knob> (ctx, P::FltKeytrack, "Key track");
    f->make<Knob> (ctx, P::FltEnvAmt, "Env amt");
    f->make<Knob> (ctx, P::FltMorph, "Morph");               // SQ-04: LP12's LP -> BP -> HP
    f->setColumns (4);

    auto* amp = panel ("Amp Envelope", std::nullopt, colours::magenta);
    amp->makeVisual<EnvelopeDisplay> (true, 0.34f, ctx, P::AmpA, P::AmpD, P::AmpS, P::AmpR, colours::magenta,
                                      std::array<P, 3> { P::AmpACurve, P::AmpDCurve, P::AmpRCurve });
    amp->make<Knob> (ctx, P::AmpA, "Attack");
    amp->make<Knob> (ctx, P::AmpD, "Decay");
    amp->make<Knob> (ctx, P::AmpS, "Sustain");
    amp->make<Knob> (ctx, P::AmpR, "Release");
    amp->make<Knob> (ctx, P::AmpVel, "Velocity");
    amp->make<Knob> (ctx, P::AmpACurve, "A curve");          // SQ-05
    amp->make<Knob> (ctx, P::AmpDCurve, "D curve");
    amp->make<Knob> (ctx, P::AmpRCurve, "R curve");
    amp->setColumns (4);

    auto* fe = panel ("Filter Envelope", std::nullopt, colours::magenta);
    fe->makeVisual<EnvelopeDisplay> (false, 0.42f, ctx, P::FltA, P::FltD, P::FltS, P::FltR, colours::magenta);
    fe->make<Knob> (ctx, P::FltA, "Attack");
    fe->make<Knob> (ctx, P::FltD, "Decay");
    fe->make<Knob> (ctx, P::FltS, "Sustain");
    fe->make<Knob> (ctx, P::FltR, "Release");
    fe->setColumns (4);

    auto* f2 = panel ("Filter 2", P::Flt2On, colours::magenta);
    f2->make<ChoiceBox> (ctx, P::Flt2Type, "Type");
    f2->make<ChoiceBox> (ctx, P::FltRouting, "Routing");
    f2->make<Knob> (ctx, P::Flt2Follow, "Follow");
    f2->make<Knob> (ctx, P::Flt2Cutoff, "Cutoff");
    f2->make<Knob> (ctx, P::Flt2Res, "Resonance");
    f2->setColumns (3);

    auto* pe = panel ("Pitch Env", std::nullopt, colours::magenta);
    pe->make<Knob> (ctx, P::PenvAmt, "Amount");
    pe->make<Knob> (ctx, P::PenvDecay, "Decay");
    pe->setColumns (2);

    // Transient layer (SQ-10): a short attack on every note, after the amp envelope.
    auto* tr = panel ("Transient", P::TrOn, colours::amber);
    tr->make<ChoiceBox> (ctx, P::TrType, "Type");
    tr->make<Knob> (ctx, P::TrLevel, "Level");
    tr->make<Knob> (ctx, P::TrLength, "Length");
    tr->make<Knob> (ctx, P::TrTone, "Tone");
    tr->make<Knob> (ctx, P::TrHp, "High-pass");
    tr->make<Knob> (ctx, P::TrStart, "Smp start");
    tr->setColumns (3);

    auto* v = panel ("Voice", std::nullopt, colours::cyan);
    v->make<ChoiceBox> (ctx, P::VoiceMode, "Mode");
    v->make<Knob> (ctx, P::Glide, "Glide");
    v->make<Knob> (ctx, P::BendRange, "Bend");
    v->make<ChoiceBox> (ctx, P::OscPhase, "Phase");            // Reset / Random (a box: the 4-column panel has no room for the switch's label)
    v->make<Knob> (ctx, P::Drift, "Drift");                    // A2 analog life (engine 5)
    v->make<Knob> (ctx, P::VoiceVariance, "Variance");
    v->make<Knob> (ctx, P::Warmth, "Warmth");
    v->make<ChoiceBox> (ctx, P::UnisonStack, "Stack");
    v->setColumns (4);

    addRow (1.25f, { { a, 5.4f }, { b, 6.2f }, { sn, 2.4f }, { f, 4.0f } });
    addRow (1.0f, { { amp, 4.0f }, { fe, 2.8f }, { f2, 3.2f }, { pe, 2.4f }, { tr, 3.6f }, { v, 5.4f } });
}

//==============================================================================
namespace
{
    // One mod-matrix row (SPEC 8.4): "01  Source v  ->  Destination v  [amount]  +68%". The source
    // text takes the source's role colour.
    juce::Colour sourceColour (int source)
    {
        switch ((ModSrc) source)
        {
            case ModSrc::Lfo1: case ModSrc::Lfo2: case ModSrc::KeyTrack: return colours::cyan;      // modulation sources
            case ModSrc::ModEnv: case ModSrc::FiltEnv:                   return colours::magenta;   // envelopes
            case ModSrc::Velocity: case ModSrc::ModWheel: case ModSrc::Aftertouch: return colours::amber;  // playing dynamics
            case ModSrc::Random:                                         return colours::violet;    // texture
            case ModSrc::Off: case ModSrc::Count:                        break;
        }
        return colours::textDim;
    }

    class ModSlot final : public juce::Component, private juce::Timer
    {
    public:
        ModSlot (UiContext& c, int s)
            : ctx (c), slot (s), src (c, modSrc (s), {}), dst (c, modDst (s), {}), amt (c, modAmt (s), {})
        {
            number = juce::String (slot + 1).paddedLeft ('0', 2);
            amt.setCompact (true);
            addAndMakeVisible (src);
            addAndMakeVisible (dst);
            addAndMakeVisible (amt);
            // Invert (PF-043): the source flipped (1 - x one-way, -x two-way).
            inv.setClickingTogglesState (true);
            inv.setTooltip ("Invert the source: an envelope or velocity works backwards (full when it is zero), an LFO "
                            "or key track swings the other way.");
            inv.getProperties().set ("helpParam", idx (modInv (s)));
            invAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (ctx.apvts, spec (modInv (s)).id, inv);
            addAndMakeVisible (inv);
            if (slot == kMovementSlot)
                setTooltip ("Slot 8 is driven by the Movement macro (CC 73): turning Movement scales this amount.");
            startTimerHz (4);
            timerCallback();
        }

        bool isActive() const
        {
            auto real = [this] (P q) { auto* p = ctx.processor.getParam (q); return p->convertFrom0to1 (p->getValue()); };
            return juce::roundToInt (real (modSrc (slot))) != 0 && juce::roundToInt (real (modDst (slot))) != 0
                && std::abs (real (modAmt (slot))) > 1.0e-4f;
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced (0, 2);
            r.removeFromLeft (28);                                      // number
            amt.setBounds (r.removeFromRight (78));
            r.removeFromRight (4);
            inv.setBounds (r.removeFromRight (sizes::modInvW).withSizeKeepingCentre (sizes::modInvW, juce::jmin (sizes::modInvH, r.getHeight())));
            r.removeFromRight (4);
            const int w = (r.getWidth() - 22) / 2;
            src.setBounds (r.removeFromLeft (w));
            arrow = r.removeFromLeft (22);
            dst.setBounds (r);
        }

        void paint (juce::Graphics& g) override
        {
            const bool active = isActive();
            g.setFont (type::value (11.0f));
            g.setColour (active ? colours::text : colours::textDim);
            g.drawText (number, getLocalBounds().removeFromLeft (26), juce::Justification::centredLeft);
            g.setColour (active ? colours::violet : colours::textDisabled);
            g.setFont (type::body (13.0f));
            g.drawText (juce::String::fromUTF8 ("\xe2\x86\x92"), arrow, juce::Justification::centred);   // ->
            if (slot == kMovementSlot)
            {
                g.setFont (type::label (8.5f));
                g.setColour (colours::violet);
                g.drawText ("MOV", getLocalBounds().removeFromLeft (28).removeFromBottom (11), juce::Justification::centredLeft);
            }
        }

        void setTooltip (const juce::String& t) { src.getCombo().setTooltip (t); dst.getCombo().setTooltip (t); }

    private:
        void timerCallback() override
        {
            const int s = src.getCombo().getSelectedItemIndex();
            const auto c = sourceColour (s);
            if (src.getCombo().findColour (juce::ComboBox::textColourId) != c)
            {
                src.getCombo().setColour (juce::ComboBox::textColourId, c);
                src.getCombo().repaint();
            }
            const bool a = isActive();
            if (a != wasActive) { wasActive = a; repaint(); }
        }

        UiContext& ctx;
        int slot;
        juce::String number;
        juce::Rectangle<int> arrow;
        bool wasActive = false;
        ChoiceBox src, dst;
        Knob amt;
        juce::TextButton inv { "INV" };
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> invAttachment;
    };

    // The matrix card: a header with how many slots do something, then the rows.
    class MatrixPanel final : public Panel, private juce::Timer
    {
    public:
        explicit MatrixPanel (UiContext& c) : Panel (c, "Modulation Matrix", std::nullopt, colours::violet)
        {
            for (int s = 0; s < kNumModSlots; ++s)
                slots.push_back (make<ModSlot> (c, s));
            setColumns (2);
            startTimerHz (4);
        }

        void paintOverChildren (juce::Graphics& g) override
        {
            int active = 0;
            for (auto* s : slots) active += s->isActive() ? 1 : 0;
            g.setFont (type::value (10.5f));
            g.setColour (active > 0 ? colours::violet : colours::textDim);
            g.drawText (juce::String (active) + " of " + juce::String (kNumModSlots) + " active",
                        juce::Rectangle<int> (getWidth() - 200, 4, 170, 20), juce::Justification::centredRight);
        }

    private:
        void timerCallback() override { repaint (getWidth() - 200, 0, 200, 26); }
        std::vector<ModSlot*> slots;
    };
}

ModPage::ModPage (UiContext& c) : Page (c)
{
    auto lfo = [this] (const char* name, int which, P shape, P sync, P rate, P div, P retrig, P phase, P smooth, juce::Colour colour)
    {
        auto* p = panel (name, std::nullopt, colour);
        p->makeVisual<LfoDisplay> (true, 0.3f, ctx, which, shape, sync, rate, div, phase, smooth, colour);
        p->make<ChoiceBox> (ctx, shape, "Shape");
        p->make<Toggle> (ctx, sync, "Sync");                     // short: four columns since PF-047
        p->make<Knob> (ctx, rate, "Rate (Hz)");
        p->make<Knob> (ctx, phase, "Phase");                     // PF-047
        p->make<ChoiceBox> (ctx, div, "Division");
        p->make<Toggle> (ctx, retrig, "Retrig");
        p->make<Knob> (ctx, smooth, "Smooth");
        p->setColumns (4);
        return p;
    };

    // LFOs and the mod envelope are modulation sources: cyan (SPEC 8.1).
    auto* l1 = lfo ("LFO 1", 0, P::Lfo1Shape, P::Lfo1Sync, P::Lfo1Rate, P::Lfo1Div, P::Lfo1Retrig, P::Lfo1Phase, P::Lfo1Smooth, colours::cyan);
    auto* l2 = lfo ("LFO 2", 1, P::Lfo2Shape, P::Lfo2Sync, P::Lfo2Rate, P::Lfo2Div, P::Lfo2Retrig, P::Lfo2Phase, P::Lfo2Smooth, colours::cyan);

    auto* me = panel ("Mod Envelope", std::nullopt, colours::cyan);
    me->makeVisual<EnvelopeDisplay> (false, 0.42f, ctx, P::ModA, P::ModD, P::ModS, P::ModR, colours::cyan);
    me->make<Knob> (ctx, P::ModA, "Attack");
    me->make<Knob> (ctx, P::ModD, "Decay");
    me->make<Knob> (ctx, P::ModS, "Sustain");
    me->make<Knob> (ctx, P::ModR, "Release");
    me->setColumns (4);

    auto matrixOwned = std::make_unique<MatrixPanel> (ctx);
    auto* matrix = matrixOwned.get();
    addAndMakeVisible (*matrix);
    panels.push_back (std::move (matrixOwned));

    addRow (0.7f, { { l1, 1.0f }, { l2, 1.0f }, { me, 0.9f } });
    addRow (1.5f, { { matrix, 1.0f } });
}

//==============================================================================
namespace
{
    // The effects in processing order (dsp/fx/FxChain.h), each lit in its role colour while it is on.
    class ChainHeader final : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
    {
    public:
        explicit ChainHeader (UiContext& c) : ctx (c)
        {
            setTooltip ("The effects run in this fixed order. Lit = on. DSP = measured share of the audio callback's time used by this instance.");
            startTimerHz (4);
        }

        void paint (juce::Graphics& g) override
        {
            struct Stage { const char* name; std::optional<P> on; juce::Colour colour; };
            static const Stage stages[] {
                { "DRIVE", P::DrvOn, colours::amber }, { "SQUASH", P::SqOn, colours::amber },
                { "MOD FX", P::MfxOn, colours::violet }, { "GRANULAR", P::GfxOn, colours::violet },
                { "DIMENSION", P::DimOn, colours::violet }, { "DELAY", P::DlyOn, colours::cyan }, { "REVERB", P::RevOn, colours::cyan },
                { "PUMP", P::PumpOn, colours::amber }, { "OUTPUT", std::nullopt, colours::amber } };

            const auto r = getLocalBounds().toFloat();
            chassis::drawInset (g, r.reduced (0.5f));
            auto text = getLocalBounds().reduced (12, 0);
            g.setFont (type::header (11.0f));
            g.setColour (colours::textDim);
            g.drawText ("SIGNAL CHAIN", text.removeFromLeft (110), juce::Justification::centredLeft);

            // DSP load, measured (right).
            g.setFont (type::value (11.0f));
            const auto loadText = juce::String::formatted ("DSP %.1f %%", 100.0 * load);
            g.setColour (load > 0.7f ? colours::red : colours::text);
            g.drawText (loadText, text.removeFromRight (100), juce::Justification::centredRight);

            const auto arrow = juce::String::fromUTF8 ("  \xe2\x86\x92  ");
            float x = (float) text.getX();
            const auto font = type::value (11.0f);
            g.setFont (font);
            for (size_t i = 0; i < std::size (stages); ++i)
            {
                const auto& s = stages[i];
                const bool on = ! s.on.has_value() || ctx.processor.getParam (*s.on)->getValue() >= 0.5f;
                g.setColour (on ? s.colour : colours::textDisabled);
                const float w = juce::GlyphArrangement::getStringWidth (font, s.name);
                g.drawText (s.name, juce::Rectangle<float> (x, 0.0f, w + 2.0f, (float) getHeight()), juce::Justification::centredLeft);
                x += w;
                if (i + 1 < std::size (stages))
                {
                    g.setColour (colours::textDisabled);
                    const float aw = juce::GlyphArrangement::getStringWidth (font, arrow);
                    g.drawText (arrow, juce::Rectangle<float> (x, 0.0f, aw + 2.0f, (float) getHeight()), juce::Justification::centredLeft);
                    x += aw;
                }
            }
        }

    private:
        void timerCallback() override
        {
            load = ctx.processor.getDspLoad();
            repaint();
        }

        UiContext& ctx;
        float load = 0.0f;
    };
}

void FxPage::resized()
{
    auto r = getLocalBounds();
    chainHeader->setBounds (r.removeFromTop (30));
    r.removeFromTop (sizes::gap);
    layoutRows (r);
}

FxPage::FxPage (UiContext& c) : Page (c)
{
    chainHeader = std::make_unique<ChainHeader> (ctx);
    addAndMakeVisible (*chainHeader);

    // Role colours (SPEC 8.1): drive / squash / pump / output amber, mod FX and granular violet,
    // delay and reverb cyan.
    auto* drive = panel ("Drive", P::DrvOn, colours::amber);
    drive->make<ChoiceBox> (ctx, P::DrvType, "Type");
    drive->make<Knob> (ctx, P::DrvAmt, "Amount");
    drive->make<Knob> (ctx, P::DrvTone, "Tone");
    drive->make<Knob> (ctx, P::DrvMix, "Mix");
    drive->setColumns (2);

    // Squash as a 3-band OTT (SQ-07): depth and time for all bands, each band's amount, the two split points.
    auto* sq = panel ("Squash", P::SqOn, colours::amber);
    sq->make<Knob> (ctx, P::SqDepth, "Depth");
    sq->make<Knob> (ctx, P::SqTime, "Time");
    sq->make<Knob> (ctx, P::SqSplitLow, "Low split");
    sq->make<Knob> (ctx, P::SqSplitHigh, "High split");
    sq->make<Knob> (ctx, P::SqLow, "Low");
    sq->make<Knob> (ctx, P::SqMid, "Mid");
    sq->make<Knob> (ctx, P::SqHigh, "High");
    sq->make<Toggle> (ctx, P::SqAutoGain, "Auto");             // auto gain (the help says so)
    sq->setColumns (4);

    auto* mfx = panel ("Mod FX", P::MfxOn, colours::violet);
    mfx->make<ChoiceBox> (ctx, P::MfxMode, "Mode");
    mfx->make<Knob> (ctx, P::MfxRate, "Rate");
    mfx->make<Knob> (ctx, P::MfxDepth, "Depth");
    mfx->make<Knob> (ctx, P::MfxFeedback, "Feedback");
    mfx->make<Knob> (ctx, P::MfxMix, "Mix");
    mfx->setColumns (3);

    auto* gr = panel ("Granular", P::GfxOn, colours::violet);
    gr->make<Knob> (ctx, P::GfxSize, "Size");
    gr->make<Knob> (ctx, P::GfxDensity, "Density");
    gr->make<Knob> (ctx, P::GfxPitch, "Pitch");
    gr->make<Knob> (ctx, P::GfxShimmer, "Shimmer");
    gr->make<Knob> (ctx, P::GfxSpray, "Spray");
    gr->make<Knob> (ctx, P::GfxReverse, "Reverse");
    gr->make<Knob> (ctx, P::GfxFeedback, "Feedback");
    gr->make<Knob> (ctx, P::GfxMix, "Mix");
    gr->make<Toggle> (ctx, P::GfxFreeze, "Freeze");
    gr->setColumns (5);

    // Dimension (SQ-09): width from the mid into the side; the mono sum never changes.
    auto* dim = panel ("Dimension", P::DimOn, colours::violet);
    dim->make<Knob> (ctx, P::DimTime, "Time");
    dim->make<Knob> (ctx, P::DimRate, "Rate");
    dim->make<Knob> (ctx, P::DimDepth, "Depth");
    dim->make<Knob> (ctx, P::DimMix, "Mix");
    dim->setColumns (2);

    auto* dly = panel ("Delay", P::DlyOn, colours::cyan);
    dly->make<ChoiceBox> (ctx, P::DlyDiv, "Time");
    dly->make<ChoiceBox> (ctx, P::DlyMode, "Mode");
    dly->make<Knob> (ctx, P::DlyFeedback, "Feedback");
    dly->make<Knob> (ctx, P::DlyTone, "Tone");
    dly->make<Knob> (ctx, P::DlyMix, "Mix");
    dly->make<Toggle> (ctx, P::DlyPingPong, "Ping-pong");
    dly->setColumns (3);

    auto* rev = panel ("Reverb", P::RevOn, colours::cyan);
    rev->make<ChoiceBox> (ctx, P::RevType, "Type");
    rev->make<Knob> (ctx, P::RevSize, "Size");
    rev->make<Knob> (ctx, P::RevDecay, "Decay");
    rev->make<Knob> (ctx, P::RevDamp, "Damping");
    rev->make<Knob> (ctx, P::RevPredelay, "Pre-delay");
    rev->make<Knob> (ctx, P::RevMix, "Mix");
    rev->setColumns (3);

    auto* pump = panel ("Pump", P::PumpOn, colours::amber);
    pump->make<ChoiceBox> (ctx, P::PumpRate, "Rate");
    pump->make<Knob> (ctx, P::PumpDepth, "Depth");
    pump->make<Knob> (ctx, P::PumpCurve, "Curve");
    pump->setColumns (3);

    auto* out = panel ("Output", std::nullopt, colours::amber);
    out->make<Knob> (ctx, P::OutWidth, "Width");
    out->make<Knob> (ctx, P::OutHp, "High-pass");
    out->make<Knob> (ctx, P::OutLp, "Low-pass");
    out->make<Knob> (ctx, P::OutTilt, "Tilt");
    out->make<Knob> (ctx, P::MasterGain, "Gain");
    out->make<Toggle> (ctx, P::OutMonoBass, "Mono bass");
    out->setColumns (3);

    addRow (1.0f, { { drive, 2.2f }, { sq, 3.2f }, { mfx, 2.8f }, { gr, 4.6f } });
    addRow (1.0f, { { dim, 2.0f }, { dly, 3.0f }, { rev, 3.0f }, { pump, 2.4f }, { out, 3.2f } });
}

//==============================================================================
//==============================================================================
ImportSection::ImportSection (UiContext& c) : ctx (c)
{
    for (auto* b : { &importButton, &previewsButton, &stop })
        addAndMakeVisible (*b);
    importButton.setTooltip ("Pick a folder of audio (samples, or another synth's preset previews). Each sound is analysed "
                             "and matched into a Prismatic Forge preset under Presets/Imported/<folder>.");
    previewsButton.setTooltip ("Pick a folder of preset previews (short audio demos of another synth's presets). Nothing is "
                               "copied - each preview becomes a Prismatic Forge synth patch for your own use, under "
                               "Imported > Synth previews. Drums, vocals and acoustic instruments are skipped. About 3 s per "
                               "preset; it resumes if stopped.");
    importButton.onClick = [this] { chooseFolder (false); };
    previewsButton.onClick = [this] { chooseFolder (true); };
    stop.onClick = [this] { ctx.processor.getImporter().cancel(); };
    ctx.processor.getImporter().addChangeListener (this);
    changeListenerCallback (nullptr);
}

ImportSection::~ImportSection()
{
    ctx.processor.getImporter().removeChangeListener (this);
}

void ImportSection::changeListenerCallback (juce::ChangeBroadcaster*)
{
    auto& imp = ctx.processor.getImporter();
    const bool running = imp.isRunning();
    importButton.setEnabled (! running);
    previewsButton.setEnabled (! running);
    stop.setVisible (running);
    if (running) startTimerHz (4); else stopTimer();
    if (! running && imp.message().isNotEmpty())
    {
        ctx.toast (imp.message());
        ctx.refreshPresets();
    }
    repaint();
}

void ImportSection::chooseFolder (bool previews)
{
    chooser = std::make_unique<juce::FileChooser> (previews ? "Choose a folder of preset previews"
                                                            : "Choose a folder of sounds to turn into presets", juce::File());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [safe = juce::Component::SafePointer<ImportSection> (this), previews] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr || ! fc.getResult().isDirectory())
                                  return;
                              if (! previews)
                              {
                                  safe->ctx.processor.getImporter().start (fc.getResult());
                                  return;
                              }
                              // Previews go to one folder whatever the library's name (EXP-31m); an old install's
                              // earlier previews import is not imported twice.
                              libraryimport::Options options;
                              options.folderName = presets::kPreviewsFolder;
                              options.earlierOutput = presets::legacyPreviewsDir();
                              safe->ctx.processor.getImporter().start (fc.getResult(), options);
                          });
}

void ImportSection::resized()
{
    auto r = getLocalBounds().reduced (14, 10);
    auto buttons = r.removeFromBottom (28);
    importButton.setBounds (buttons.removeFromLeft (150));
    buttons.removeFromLeft (8);
    previewsButton.setBounds (buttons.removeFromLeft (200));
    buttons.removeFromLeft (8);
    stop.setBounds (buttons.removeFromLeft (70));
}

juce::String ImportSection::introText()
{
    return "Turn a folder of sounds into Prismatic Forge presets: each one is analysed and re-created with the synth. "
           "Works with sample packs and with other synths' preset previews. "
           "Only audio is analysed; nothing is copied into the presets.";
}

void ImportSection::paint (juce::Graphics& g)
{
    const auto area = getLocalBounds().toFloat();
    chassis::drawCard (g, area.reduced (0.5f));

    auto text = getLocalBounds().reduced (14, 10);
    g.setFont (type::header (12.5f));
    g.setColour (colours::text);
    g.drawText ("IMPORT SOUNDS AS PRESETS", text.removeFromTop (20), juce::Justification::centredLeft);

    auto& imp = ctx.processor.getImporter();
    g.setFont (font (11.5f));
    if (imp.isRunning())
    {
        const auto p = imp.progress();
        auto bar = text.removeFromTop (22).reduced (0, 6).toFloat();
        g.setColour (colours::track);
        g.fillRoundedRectangle (bar, 3.0f);
        g.setGradientFill (accentGradient (bar));
        const float frac = p.total > 0 ? (float) p.done / (float) p.total : 0.0f;
        g.fillRoundedRectangle (bar.withWidth (juce::jmax (6.0f, bar.getWidth() * frac)), 3.0f);
        g.setColour (colours::textDim);
        g.drawText (juce::String (p.done) + " / " + juce::String (p.total) + "   " + juce::String (p.written) + " new   "
                        + (p.current.isNotEmpty() ? "analysing \"" + p.current + "\"" : juce::String()),
                    text.removeFromTop (18), juce::Justification::centredLeft, true);
    }
    else
    {
        g.setColour (colours::textDim);
        g.drawFittedText (introText(), text.removeFromTop (48), juce::Justification::topLeft, 3);
        if (imp.message().isNotEmpty())
        {
            g.setColour (colours::green);
            g.drawText (imp.message(), text.removeFromTop (18), juce::Justification::centredLeft, true);
        }
    }
}

//==============================================================================
HostSettings::HostSettings (UiContext& c)
    : ctx (c), onStop (c, P::OnStop, "On stop"), quality (c, P::Quality, "Quality"), offlineHq (c, P::QualityOfflineHq, "HQ when rendering offline")
{
    getProperties().set ("card", true);
    addRow (onStop, "When Live stops: notes fade in 5 ms (tails ring), fade and cut the effect tails, or release naturally.");
    addRow (quality, "Filter and drive (and FM / sync) run at 1x (Draft: lightest CPU), 2x (Standard) or 4x (HQ: cleanest top end). New notes use it.");
    addRow (offlineHq, "Exporting or freezing in Live renders at HQ, whatever the Quality above.");

    // Engine revision: older sets keep the engine they were made with (they load as 1).
    engineLabel.setFont (font (11.0f));
    engineLabel.setColour (juce::Label::textColourId, colours::textDim);
    engineLabel.setBorderSize ({});
    engineRow.addAndMakeVisible (engineLabel);
    engineRow.addAndMakeVisible (engineBox);
    engineBox.addItem ("1 - Original", 1);
    engineBox.addItem ("2 - Clean low end", 2);
    engineBox.addItem ("3 - Filters keep their bass", 3);
    engineBox.addItem ("4 - Reverb decays as shown", 4);
    engineBox.addItem ("5 - Analog life", 5);
    engineBox.addItem ("6 - VIBE sum under 0 dB (newest)", 6);
    engineBox.onChange = [this]
    {
        if (auto* prm = ctx.apvts.getParameter (spec (P::EngineVersion).id); prm != nullptr && engineBox.getSelectedId() > 0)
        {
            prm->beginChangeGesture();
            prm->setValueNotifyingHost (prm->convertTo0to1 ((float) engineBox.getSelectedId()));
            prm->endChangeGesture();
        }
    };
    {
        const auto h = help::forParam (P::EngineVersion);
        engineBox.setTooltip (h.title + ": " + h.what);
    }
    addRow (engineRow, "Sets made before an update keep their engine and sound the same. 2: effects add no bass; Mono Bass leaves kicks untouched. 3: new wavetables; Ladder, LP12 and LP24 keep their bass. 4: every reverb type rings for the Decay it shows. 5: Drift, Variance, Warmth and Unison Stack work. 6: the main sound, the VIBE lanes' own sounds and the drums together stay under 0 dB.");

    // UI scale: a label above a box, like the parameter boxes.
    scaleLabel.setFont (font (11.0f));
    scaleLabel.setColour (juce::Label::textColourId, colours::textDim);
    scaleLabel.setBorderSize ({});
    scaleRow.addAndMakeVisible (scaleLabel);
    scaleRow.addAndMakeVisible (scaleBox);
    int id = 1;
    for (const char* s : { "75%", "100%", "125%", "150%", "200%" })
        scaleBox.addItem (s, id++);
    scaleBox.onChange = [this]
    {
        static constexpr float steps[] { 0.75f, 1.0f, 1.25f, 1.5f, 2.0f };
        const int i = scaleBox.getSelectedItemIndex();
        if (i >= 0) ctx.setUiScale (steps[i]);
    };
    scaleBox.setTooltip ("Window size (the aspect ratio stays fixed). You can also drag the corner. Saved with the set.");
    addRow (scaleRow, "Window size: 75 % to 200 %. Dragging the window corner snaps to the same steps.");
    timerCallback();
    startTimerHz (2);
}

void HostSettings::timerCallback()
{

    if (auto* v = ctx.apvts.getRawParameterValue (spec (P::EngineVersion).id))
        if (const int engine = juce::roundToInt (v->load()); engineBox.getSelectedId() != engine)
            engineBox.setSelectedId (engine, juce::dontSendNotification);

    static constexpr float steps[] { 0.75f, 1.0f, 1.25f, 1.5f, 2.0f };
    const float s = ctx.uiScale();
    int best = 1;
    for (int i = 0; i < 5; ++i)
        if (std::abs (steps[i] - s) < std::abs (steps[best] - s)) best = i;
    if (scaleBox.getSelectedItemIndex() != best)
        scaleBox.setSelectedItemIndex (best, juce::dontSendNotification);
}

void HostSettings::addRow (juce::Component& comp, const juce::String& note)
{
    rows.push_back ({ &comp, note });
    addAndMakeVisible (comp);
    resized();
}

void HostSettings::resized()
{
    auto r = getLocalBounds().reduced (14, 10);
    r.removeFromTop (26);
    for (auto& [comp, note] : rows)
    {
        auto row = r.removeFromTop (kRowHeight);
        comp->setBounds (row.removeFromLeft (juce::jmin (230, row.getWidth() / 2)));
        r.removeFromTop (kRowGap);
    }
    // Label above box, like the parameter boxes.
    for (auto [row, label, box] : { std::tuple<juce::Component*, juce::Label*, juce::ComboBox*> { &engineRow, &engineLabel, &engineBox },
                                    std::tuple<juce::Component*, juce::Label*, juce::ComboBox*> { &scaleRow, &scaleLabel, &scaleBox } })
    {
        label->setBounds (row->getLocalBounds().removeFromTop (14));
        box->setBounds (row->getLocalBounds().withTrimmedTop (14).withSizeKeepingCentre (row->getWidth(), juce::jmin (24, row->getHeight() - 14)));
    }
}

void HostSettings::paint (juce::Graphics& g)
{
    chassis::drawCard (g, getLocalBounds().toFloat().reduced (0.5f));
    auto r = getLocalBounds().reduced (14, 10);
    g.setFont (type::header (12.5f));
    g.setColour (colours::text);
    g.drawText ("PLAYING & HOST", r.removeFromTop (20), juce::Justification::centredLeft);
    r.removeFromTop (6);
    g.setFont (type::label (10.5f));
    g.setColour (colours::textDim);
    for (auto& [comp, note] : rows)
    {
        auto row = r.removeFromTop (kRowHeight);
        row.removeFromLeft (juce::jmin (230, row.getWidth() / 2) + 12);
        g.drawFittedText (note, row.withTrimmedTop (12), juce::Justification::centredLeft, 3);
        r.removeFromTop (kRowGap);
    }
}

SettingsPage::SettingsPage (UiContext& c)
    : Page (c), keyboardSize (c, P::ControllerKeys, "Keyboard"), fitChords (c, P::ControllerZone, "Fit chords"), mpeOn (c, P::MpeOn, "MPE"),
      mpeBend (c, P::MpeBendRange, "MPE bend range"),
      host (c), importSection (c)
{
    addAndMakeVisible (keyboardSize);
    addAndMakeVisible (fitChords);
    addAndMakeVisible (mpeOn);
    addAndMakeVisible (mpeBend);
    keyboardInfo.setFont (font (11.0f));
    keyboardInfo.setColour (juce::Label::textColourId, colours::textDim);
    keyboardInfo.setBorderSize ({});
    keyboardInfo.setJustificationType (juce::Justification::centredLeft);
    addAndMakeVisible (keyboardInfo);
    importSection.getProperties().set ("card", true);
    addAndMakeVisible (importSection);
    addAndMakeVisible (host);
    akai.onClick = [this] { ctx.processor.getMidiLearn().loadAkaiDefaults(); refreshMappings(); ctx.toast ("Akai knob map loaded: CC70-77 -> macros"); };
    clearAll.onClick = [this] { ctx.processor.getMidiLearn().clearAll(); refreshMappings(); ctx.toast ("All MIDI mappings cleared"); };
    addAndMakeVisible (akai);
    addAndMakeVisible (clearAll);
    refreshMappings();
    timerCallback();
    startTimerHz (2);
}

void SettingsPage::setAiSection (std::unique_ptr<juce::Component> section)
{
    aiSection = std::move (section);
    aiSection->getProperties().set ("card", true);
    addAndMakeVisible (*aiSection);
    resized();
}

void SettingsPage::timerCallback()
{
    const auto& ml = ctx.processor.getMidiLearn();
    if (ml.mappings().size() + ml.noteMappings().size() != lastMappingCount)
        refreshMappings();

    // Real values only: the keyboard recognised, the notes played, where chords sit (PF-044).
    auto& proc = ctx.processor;
    const auto [lowest, highest] = proc.playedSpan();
    const auto range = proc.controllerRange();
    const auto device = proc.getHardware().deviceName();
    auto noteName = [] (int n) { return juce::MidiMessage::getMidiNoteName (n, true, true, 4); };   // as the keyboard names its keys
    juce::String text = device.isNotEmpty() ? device + " (" + controller::nameOf (controller::fromDeviceName (device)) + ")"
                                            : juce::String ("No keyboard recognised by name");
    text << (lowest >= 0 ? ", played " + noteName (lowest) + " to " + noteName (highest) : juce::String()) << ". "
         << (proc.controllerProfile() == controller::Profile::Unknown
                 ? juce::String (proc.getPatchFromParameters().on (P::ControllerZone) ? "Chords sit where the style puts them."
                                                                                       : "Fit chords is off: chords sit where the style puts them.")
                 : "One-finger chords and the chord track sit " + noteName (range.lo) + " to " + noteName (range.hi) + ".");
    if (keyboardInfo.getText() != text)
        keyboardInfo.setText (text, juce::dontSendNotification);
}

void SettingsPage::refreshMappings()
{
    const auto maps = ctx.processor.getMidiLearn().mappings();
    const auto notes = ctx.processor.getMidiLearn().noteMappings();
    lastMappingCount = maps.size() + notes.size();
    static const char* modeNames[] { "", "  (relative)", "  (relative 64)", "  (pad)", "  (toggle pad)" };
    mappingText.clear();
    for (const auto& m : maps)
        mappingText << "CC " << juce::String (m.cc).paddedLeft (' ', 3) << "  ->  " << spec (m.param).name
                    << modeNames[juce::jlimit (0, 4, (int) m.mode)] << "\n";
    for (const auto& n : notes)
        mappingText << "Note " << juce::MidiMessage::getMidiNoteName (n.note, true, true, 3)
                    << (n.channel > 0 ? " ch " + juce::String (n.channel) : juce::String (" (any ch)")) << "  ->  " << spec (n.param).name << "\n";
    if (mappingText.isEmpty())
        mappingText = "No mappings yet. Right-click any knob and choose MIDI Learn.";
    repaint();
}

void SettingsPage::resized()
{
    auto r = getLocalBounds();
    auto left = r.removeFromLeft (r.getWidth() / 2 - sizes::gap / 2);
    r.removeFromLeft (sizes::gap);
    importSection.setBounds (left.removeFromBottom (juce::jmin (150, left.getHeight() / 2)));
    left.removeFromBottom (sizes::gap);
    auto buttons = left.removeFromBottom (34).reduced (10, 2);
    akai.setBounds (buttons.removeFromLeft (220));
    buttons.removeFromLeft (8);
    clearAll.setBounds (buttons.removeFromLeft (170));
    // The keyboard (PF-044) and MPE (PF-045): one row of controls, what Auto found under it.
    left.removeFromBottom (sizes::settingsRowGap);
    keyboardInfo.setBounds (left.removeFromBottom (sizes::settingsInfoH).reduced (14, 0));
    auto keys = left.removeFromBottom (sizes::settingsRowH).reduced (14, 0);
    keyboardSize.setBounds (keys.removeFromLeft (sizes::keyboardBoxW));
    keys.removeFromLeft (sizes::settingsCtlGap);
    fitChords.setBounds (keys.removeFromLeft (sizes::fitChordsW).withTrimmedTop (sizes::settingsToggleTop));
    keys.removeFromLeft (sizes::settingsCtlGap);
    mpeOn.setBounds (keys.removeFromLeft (sizes::mpeToggleW).withTrimmedTop (sizes::settingsToggleTop));
    keys.removeFromLeft (sizes::settingsCtlGap);
    mpeBend.setBounds (keys.removeFromLeft (sizes::mpeBendW));
    if (aiSection != nullptr)
        aiSection->setBounds (r.removeFromTop (juce::jmin (sizes::aiCardH, r.getHeight() / 2)));
    r.removeFromTop (sizes::gap);
    host.setBounds (r);
}

void SettingsPage::paint (juce::Graphics& g)
{
    Page::paint (g);
    auto r = getLocalBounds();
    auto leftInt = r.removeFromLeft (r.getWidth() / 2 - sizes::gap / 2);
    leftInt.removeFromBottom (juce::jmin (150, leftInt.getHeight() / 2) + sizes::gap);
    auto left = leftInt.toFloat();
    chassis::drawCardShadow (g, left);
    chassis::drawCard (g, left);

    auto text = left.reduced (14.0f).toNearestInt();
    g.setFont (type::header (12.5f));
    g.setColour (colours::text);
    g.drawText ("MIDI CONTROLLER MAPPINGS", text.removeFromTop (20), juce::Justification::centredLeft);
    g.setFont (type::label (11.0f));
    g.setColour (colours::textDim);
    g.drawFittedText ("Right-click any knob > MIDI Learn, then move a control. Absolute knobs use pickup (they take over when they "
                      "reach the current value). Ableton's own MIDI map (Cmd-M) also works on the first 64 parameters.",
                      text.removeFromTop (46), juce::Justification::topLeft, 3);
    text.removeFromTop (6);
    g.reduceClipRegion (text.withBottom (keyboardSize.getY() - sizes::settingsRowGap));   // a long list stops above the keyboard row
    g.setFont (type::value (12.0f));
    g.setColour (colours::text);
    g.drawMultiLineText (mappingText, text.getX(), text.getY() + 12, text.getWidth());
}

//==============================================================================
void PlaceholderPage::paint (juce::Graphics& g)
{
    const auto r = getLocalBounds().toFloat();
    g.setColour (colours::panel);
    g.fillRoundedRectangle (r, sizes::corner);
    g.setColour (colours::outline);
    g.drawRoundedRectangle (r.reduced (0.5f), sizes::corner, 1.0f);
    g.setFont (font (18.0f, true));
    g.setGradientFill (accentGradient (r));
    g.drawText (title, r.withTrimmedBottom (r.getHeight() * 0.5f).toNearestInt(), juce::Justification::centredBottom);
    g.setFont (font (13.0f));
    g.setColour (colours::textDim);
    g.drawFittedText (body, r.withTrimmedTop (r.getHeight() * 0.5f + 8).reduced (40, 0).toNearestInt(), juce::Justification::centredTop, 3);
}

} // namespace vf::ui
