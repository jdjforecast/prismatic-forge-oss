#include "Widgets.h"
#include "HelpView.h"

namespace vf::ui
{

//==============================================================================
juce::Colour roleColour (P p)
{
    if (isModParam (p))
        return colours::violet;                                   // modulation amounts / routing

    switch (p)
    {
        // Energy, drive, gain, dynamics
        case P::MasterGain: case P::PatchLevel: case P::ALevel: case P::BLevel: case P::SubLevel:
        case P::NoiseLevel: case P::SmpLevel: case P::AmpVel: case P::FltDrive: case P::FmAmount:
        case P::DrvAmt: case P::DrvTone: case P::DrvMix: case P::SqDepth: case P::SqTime:
        case P::SqLow: case P::SqMid: case P::SqHigh: case P::SqSplitLow: case P::SqSplitHigh: case P::SqAutoGain:
        case P::TrOn: case P::TrLevel: case P::TrLength: case P::TrTone: case P::TrHp: case P::TrStart:
        case P::PumpDepth: case P::PumpCurve: case P::MacroEnergy: case P::MacroGrit: case P::MacroPump:
            return colours::amber;

        // Filter, resonance, envelopes, sequencer triggers
        case P::FltCutoff: case P::FltRes: case P::FltKeytrack: case P::FltEnvAmt:
        case P::Flt2Cutoff: case P::Flt2Res: case P::Flt2Follow:
        case P::AmpA: case P::AmpD: case P::AmpS: case P::AmpR: case P::AmpACurve: case P::AmpDCurve: case P::AmpRCurve:
        case P::FltA: case P::FltD: case P::FltS: case P::FltR:
        case P::ModA: case P::ModD: case P::ModS: case P::ModR:
        case P::PenvAmt: case P::PenvDecay: case P::OutHp: case P::OutLp: case P::OutTilt:
        case P::DlyTone: case P::RevDamp: case P::MacroTone: case P::MacroLength: case P::PatGate:
            return colours::magenta;

        // Movement, texture (wavetable motion, unison spread, grains, mod FX)
        case P::APos: case P::BPos: case P::AUnison: case P::BUnison: case P::ADetune: case P::BDetune:
        case P::ASpread: case P::BSpread: case P::SmpStart: case P::GrPos: case P::GrSize: case P::GrDensity:
        case P::GrSpray: case P::GrPitchRand: case P::GrReverse: case P::GfxSize: case P::GfxDensity:
        case P::GfxPitch: case P::GfxShimmer: case P::GfxSpray: case P::GfxReverse: case P::GfxFeedback:
        case P::GfxMix: case P::MfxDepth: case P::MfxFeedback: case P::MfxMix:
        case P::DimMix: case P::DimTime: case P::DimRate: case P::DimDepth:
        case P::MacroMovement: case P::MacroTexture: case P::MorphX: case P::MorphY: case P::DiceAmount:
            return colours::violet;

        // Space, time, pitch and modulation sources (reverb, delay, width, glide, LFOs, tuning...)
        default:
            return colours::cyan;
    }
}

juce::String formatValue (P p, float v)
{
    const auto& s = spec (p);
    switch (s.kind)
    {
        case Kind::Choice: return s.choices[juce::jlimit (0, s.choices.size() - 1, juce::roundToInt (v))];
        case Kind::Bool:   return v >= 0.5f ? "On" : "Off";
        case Kind::Int:
        {
            const int n = juce::roundToInt (v);
            const bool signedUnit = s.min < 0.0f;
            return (signedUnit && n > 0 ? "+" : "") + juce::String (n) + (s.unit.isNotEmpty() ? " " + s.unit : juce::String());
        }
        case Kind::Float: break;
    }

    auto sig = [] (float x, int digits)
    {
        // `digits` significant digits, no trailing noise: 1.84, 18.4, 184
        const float a = std::abs (x);
        const int decimals = a >= 100.0f ? 0 : (a >= 10.0f ? juce::jmax (0, digits - 2) : juce::jmax (0, digits - 1));
        return juce::String::formatted ("%.*f", decimals, (double) x);
    };

    if (s.unit == "Hz")
        return v >= 1000.0f ? sig (v / 1000.0f, 3) + " kHz" : sig (v, 3) + " Hz";
    if (s.unit == "s")
        return v < 1.0f ? sig (v * 1000.0f, 3) + " ms" : juce::String::formatted ("%.2f s", (double) v);
    if (s.unit == "ms")
        return juce::String (juce::roundToInt (v)) + " ms";
    if (s.unit == "dB")
        return (v > 0.05f ? "+" : "") + juce::String::formatted ("%.1f dB", (double) v);
    if (s.unit == "st" || s.unit == "ct")
        return (v > 0.0f ? "+" : "") + juce::String::formatted ("%.*f ", s.unit == "st" ? 1 : 0, (double) v) + s.unit;
    if (s.unit.isNotEmpty())
        return sig (v, 3) + " " + s.unit;

    if (s.min < 0.0f && s.max > 0.0f)                              // bipolar amounts: +68%
    {
        const int pc = juce::roundToInt (100.0f * v / s.max);
        return (pc > 0 ? "+" : "") + juce::String (pc) + "%";
    }
    if (s.min >= 0.0f && s.max <= 2.0f)                            // 0..1 (0..2 for width): 64%
        return juce::String (juce::roundToInt (100.0f * v)) + "%";
    return juce::String::formatted ("%.2f", (double) v);
}

//==============================================================================
Knob::Knob (UiContext& c, P p, juce::String l, bool big)
    : ctx (c), param (p), label (std::move (l)), large (big), role (roleColour (p))
{
    slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    slider.setRotaryParameters (juce::MathConstants<float>::pi * 1.25f, juce::MathConstants<float>::pi * 2.75f, true);
    slider.setMouseDragSensitivity (large ? 220 : 180);
    slider.setVelocityBasedMode (false);
    slider.onRightClick = [this] { showMenu(); };
    slider.addMouseListener (this, false);
    slider.onValueChange = [this] { repaint(); };
    slider.onDragStart = [this] { repaint(); };
    slider.onDragEnd = [this] { repaint(); };
    addAndMakeVisible (slider);

    attachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (ctx.apvts, spec (param).id, slider);
    slider.setDoubleClickReturnValue (true, (double) spec (param).def);

    getProperties().set ("helpParam", idx (param));
    const auto h = help::forParam (param);
    slider.setTooltip (h.title + ": " + (h.what.isNotEmpty() ? h.what : spec (param).name)
                       + "  (double-click: reset, shift-drag: fine, right-click: more)");

    mappedCc = ctx.processor.getMidiLearn().ccForParam (param);
    updateModRange();
    startTimerHz (4);
}

Knob::~Knob() = default;

void Knob::updateModRange()
{
    // Which matrix destination moves this parameter, and how far (the voice's own scaling).
    struct Target { ModDst dst; enum { Add, Octaves, Semis, Doubling } how; float scale; };
    std::optional<Target> t;
    switch (param)
    {
        case P::FltCutoff:  t = Target { ModDst::Cutoff, Target::Octaves, 5.0f }; break;
        case P::FltRes:     t = Target { ModDst::Resonance, Target::Add, 1.0f }; break;
        case P::APos:       t = Target { ModDst::OscAPos, Target::Add, 1.0f }; break;
        case P::BPos:       t = Target { ModDst::OscBPos, Target::Add, 1.0f }; break;
        case P::FmAmount:   t = Target { ModDst::Fm, Target::Add, 1.0f }; break;
        case P::SubLevel:   t = Target { ModDst::SubLevel, Target::Add, 1.0f }; break;
        case P::NoiseLevel: t = Target { ModDst::Noise, Target::Add, 1.0f }; break;
        case P::ADetune: case P::BDetune: t = Target { ModDst::Detune, Target::Add, 1.0f }; break;
        case P::SmpStart: case P::GrPos:  t = Target { ModDst::SmpPos, Target::Add, 1.0f }; break;
        case P::GrDensity:  t = Target { ModDst::GrainDensity, Target::Doubling, 2.0f }; break;
        case P::BSemi:      t = Target { ModDst::OscBPitch, Target::Semis, 24.0f }; break;
        default: break;
    }

    juce::Range<float> r;
    if (t.has_value())
    {
        auto real = [this] (P q) { auto* prm = ctx.processor.getParam (q); return prm->convertFrom0to1 (prm->getValue()); };
        float depth = 0.0f;
        for (int s = 0; s < kNumModSlots; ++s)
            if (juce::roundToInt (real (modSrc (s))) != 0 && juce::roundToInt (real (modDst (s))) == (int) t->dst)
                depth += std::abs (real (modAmt (s)));
        if (depth > 0.0f)
        {
            const auto& sp = spec (param);
            const float v = real (param);
            float lo = v, hi = v;
            switch (t->how)
            {
                case Target::Add:      lo = v - depth * t->scale; hi = v + depth * t->scale; break;
                case Target::Semis:    lo = v - depth * t->scale; hi = v + depth * t->scale; break;
                case Target::Octaves:  lo = v * std::exp2 (-depth * t->scale); hi = v * std::exp2 (depth * t->scale); break;
                case Target::Doubling: lo = v * std::exp2 (-depth * t->scale); hi = v * std::exp2 (depth * t->scale); break;
            }
            r = { sp.normalise (lo), sp.normalise (hi) };
        }
    }
    if (r != modRange)
    {
        modRange = r;
        repaint();
    }
}

void Knob::timerCallback()
{
    const int cc = ctx.processor.getMidiLearn().ccForParam (param);
    const bool isArmed = ctx.processor.getMidiLearn().armedParameter() == idx (param);
    if (cc != mappedCc || isArmed != armed)
    {
        mappedCc = cc;
        armed = isArmed;
        repaint();
    }
    updateModRange();
}

juce::Rectangle<int> Knob::knobArea() const
{
    auto r = getLocalBounds();
    if (compact)
        return r.removeFromLeft (juce::jmin (32, r.getHeight())).withSizeKeepingCentre (juce::jmin (32, r.getHeight()), juce::jmin (32, r.getHeight()));
    if (large)
        r.removeFromBottom (30);                     // label + "CC 70 · 64%"
    else
    {
        r.removeFromTop (14);                        // label
        r.removeFromBottom (14);                     // value
    }
    const int size = juce::jmin (r.getWidth(), r.getHeight(), large ? 64 : 54);
    return r.withSizeKeepingCentre (size, size);
}

void Knob::resized()
{
    slider.setBounds (knobArea());
}

void Knob::paint (juce::Graphics& g)
{
    const auto area = knobArea();
    const auto bounds = area.toFloat();
    const bool enabled = isEnabled();
    const bool active = slider.isMouseButtonDown();
    const auto& sp = spec (param);
    const float norm = (float) slider.valueToProportionOfLength (slider.getValue());
    const auto rotary = slider.getRotaryParameters();
    const float start = rotary.startAngleRadians, end = rotary.endAngleRadians;
    const auto centre = bounds.getCentre();
    const float radius = bounds.getWidth() * 0.5f;
    const float thickness = juce::jmax (2.5f, radius * 0.1f);
    const float arcR = radius - thickness * 0.5f - 3.0f;         // room for the halo outside

    // Cap (static per size): dark body with a soft rim light.
    cap.draw (g, area, 1, [arcR, thickness] (juce::Graphics& cg, juce::Rectangle<int> a)
    {
        const auto c = a.toFloat().getCentre();
        const float capR = arcR - thickness * 1.2f;
        const auto disc = juce::Rectangle<float> (capR * 2.0f, capR * 2.0f).withCentre (c);
        juce::DropShadow (tokens::bgChassis.darker (0.6f).withAlpha (0.7f), 6, { 0, 2 }).drawForRectangle (cg, disc.toNearestInt());
        cg.setGradientFill (juce::ColourGradient (tokens::bgRaised.interpolatedWith (tokens::lineField, 0.5f), c.x - capR * 0.3f, c.y - capR * 0.4f,
                                                  tokens::bgInset, c.x + capR, c.y + capR, true));
        cg.fillEllipse (disc);
        cg.setColour (tokens::white.withAlpha (0.1f));
        cg.drawEllipse (disc.reduced (0.5f), 1.0f);
        cg.setColour (tokens::bgChassis);
        cg.drawEllipse (disc.expanded (0.5f), 1.0f);
    });

    // Track
    juce::Path track;
    track.addCentredArc (centre.x, centre.y, arcR, arcR, 0.0f, start, end, true);
    g.setColour (colours::track);
    g.strokePath (track, juce::PathStrokeType (thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

    // Modulation halo: the range the matrix sweeps (violet text tone, 50 %).
    if (modRange.getLength() > 0.0005f)
    {
        const float haloR = arcR + thickness * 0.5f + 2.5f;
        juce::Path halo;
        halo.addCentredArc (centre.x, centre.y, haloR, haloR, 0.0f, start + juce::jlimit (0.0f, 1.0f, modRange.getStart()) * (end - start),
                            start + juce::jlimit (0.0f, 1.0f, modRange.getEnd()) * (end - start), true);
        g.setColour (colours::violet.withAlpha (0.5f));
        g.strokePath (halo, juce::PathStrokeType (1.5f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // Value arc in the role colour (bipolar parameters grow from the centre); it glows while moved.
    const bool bipolar = sp.min < 0.0f && sp.max > 0.0f;
    const float zeroPos = bipolar ? (float) slider.valueToProportionOfLength (0.0) : 0.0f;
    const float a0 = start + zeroPos * (end - start), a1 = start + norm * (end - start);
    if (std::abs (a1 - a0) > 0.001f)
    {
        juce::Path value;
        value.addCentredArc (centre.x, centre.y, arcR, arcR, 0.0f, juce::jmin (a0, a1), juce::jmax (a0, a1), true);
        const auto c = enabled ? role : colours::textDisabled;
        if (active)
            chassis::drawGlow (g, value, c, 0, thickness);
        g.setColour (c);
        g.strokePath (value, juce::PathStrokeType (thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    // Pointer
    const float capR = arcR - thickness * 1.2f;
    g.setColour (enabled ? colours::text : colours::textDisabled);
    g.drawLine ({ centre.getPointOnCircumference (capR * 0.3f, a1), centre.getPointOnCircumference (capR * 0.85f, a1) },
                juce::jmax (1.5f, thickness * 0.55f));

    // Label and value.
    const auto valueText = formatValue (param, (float) slider.getValue());
    if (compact)
    {
        g.setFont (type::value (10.5f));
        g.setColour (enabled ? (hovering || active ? role : colours::text) : colours::textDisabled);
        g.drawFittedText (valueText, getLocalBounds().withTrimmedLeft (area.getRight() + 4), juce::Justification::centredLeft, 1);
    }
    else if (large)
    {
        auto text = getLocalBounds().removeFromBottom (30);
        g.setFont (font (12.5f, true));
        g.setColour (enabled ? colours::text : colours::textDim);
        g.drawFittedText (label, text.removeFromTop (16), juce::Justification::centred, 1);
        g.setFont (type::value (10.0f));
        g.setColour (hovering || active ? role : colours::textDim);
        const auto readout = mappedCc >= 0 ? "CC " + juce::String (mappedCc) + juce::String::fromUTF8 (" \xc2\xb7 ") + valueText : valueText;
        g.drawFittedText (readout, text, juce::Justification::centred, 1);
    }
    else
    {
        auto r = getLocalBounds();
        g.setFont (type::label (10.5f));
        g.setColour (enabled ? colours::textDim : colours::textDisabled);
        g.drawFittedText (label, r.removeFromTop (14), juce::Justification::centred, 1);
        g.setFont (type::value (10.5f));
        g.setColour (enabled ? (hovering || active ? role : colours::text) : colours::textDisabled);
        g.drawFittedText (valueText, r.removeFromBottom (14), juce::Justification::centred, 1);

        if (mappedCc >= 0)
        {
            const auto badge = juce::Rectangle<int> (juce::jmin (getWidth() - 24, area.getRight() - 4), area.getY(), 24, 11);
            g.setColour (colours::violetFill);
            g.fillRoundedRectangle (badge.toFloat(), 3.0f);
            g.setColour (colours::text);
            g.setFont (type::value (8.0f));
            g.drawText ("CC" + juce::String (mappedCc), badge, juce::Justification::centred);
        }
    }

    if (armed)
    {
        g.setColour (colours::amber);
        g.drawRoundedRectangle (bounds.reduced (1.0f), sizes::corner, 1.5f);
    }
}

void Knob::showMenu()
{
    auto& ml = ctx.processor.getMidiLearn();
    juce::PopupMenu m;
    m.addSectionHeader (spec (param).name);
    m.addItem (1, "MIDI Learn (move a knob on your controller)");
    m.addItem (2, "MIDI Learn - relative encoder (2's complement)");
    m.addItem (3, "MIDI Learn - relative encoder (offset 64)");
    if (mappedCc >= 0)
        m.addItem (4, "Clear MIDI mapping (CC" + juce::String (mappedCc) + ")");
    m.addSeparator();
    m.addItem (6, "Type a value...");
    m.addItem (5, "Reset to default (" + formatValue (param, spec (param).def) + ")");

    // The menu can outlive the knob (editor closed while it is open): JUCE then calls back with 0.
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&slider),
                     [safe = juce::Component::SafePointer<Knob> (this), &ml] (int r)
    {
        auto* self = safe.getComponent();
        if (self == nullptr || r == 0)
            return;
        self->handleMenuResult (r, ml);
    });
}

void Knob::typeValue()
{
    const auto& sp = spec (param);
    auto* w = new juce::AlertWindow (sp.name, "Type a value" + (sp.unit.isNotEmpty() ? " in " + sp.unit : juce::String())
                                                  + " (" + formatValue (param, sp.min) + " to " + formatValue (param, sp.max) + ")",
                                     juce::MessageBoxIconType::NoIcon);
    w->addTextEditor ("v", juce::String (slider.getValue(), 4).trimCharactersAtEnd ("0").trimCharactersAtEnd ("."));
    w->addButton ("Set", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe = juce::Component::SafePointer<Knob> (this), w] (int result)
    {
        if (safe == nullptr || result != 1)
            return;
        const auto& s = spec (safe->param);
        auto text = w->getTextEditorContents ("v").trim().toLowerCase();
        double v = text.getDoubleValue();
        if (text.endsWith ("k") || text.endsWith ("khz")) v *= 1000.0;              // 1.8k -> 1800 Hz
        if (s.unit == "s" && text.endsWith ("ms")) v *= 0.001;                    // 250ms -> 0.25 s
        if (s.unit.isEmpty() && text.endsWith ("%")) v *= 0.01 * (s.min < 0.0f ? s.max : 1.0f);
        safe->slider.setValue ((double) s.clamp ((float) v), juce::sendNotificationSync);
    }), true);
}

void Knob::handleMenuResult (int r, MidiLearn& ml)
{
    switch (r)
    {
        case 1: ml.arm (param, CcMode::Absolute); ctx.toast ("Move a knob or fader on your controller..."); break;
        case 2: ml.arm (param, CcMode::RelativeTwos); ctx.toast ("Turn an endless encoder on your controller..."); break;
        case 3: ml.arm (param, CcMode::RelativeOffset64); ctx.toast ("Turn an endless encoder on your controller..."); break;
        case 4: ml.clearParam (param); ctx.toast ("MIDI mapping cleared"); break;
        case 5: slider.setValue ((double) spec (param).def, juce::sendNotificationSync); break;
        case 6: typeValue(); break;
        default: break;
    }
    timerCallback();
}

//==============================================================================
ChoiceBox::ChoiceBox (UiContext& ctx, P param, juce::String l) : label (std::move (l))
{
    combo.addItemList (spec (param).choices, 1);
    addAndMakeVisible (combo);
    attachment = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment> (ctx.apvts, spec (param).id, combo);
    getProperties().set ("helpParam", idx (param));
    const auto h = help::forParam (param);
    combo.setTooltip (h.title + ": " + (h.what.isNotEmpty() ? h.what : spec (param).name));
}

void ChoiceBox::resized()
{
    auto r = getLocalBounds();
    if (label.isNotEmpty())
        r.removeFromTop (14);
    combo.setBounds (r.withSizeKeepingCentre (r.getWidth(), juce::jmin (24, r.getHeight())));
}

void ChoiceBox::paint (juce::Graphics& g)
{
    if (label.isEmpty())
        return;
    g.setFont (font (11.0f));
    g.setColour (colours::textDim);
    g.drawText (label, getLocalBounds().removeFromTop (14), juce::Justification::centredLeft);
}

//==============================================================================
Toggle::Toggle (UiContext& ctx, P param, juce::String l)
{
    button.setButtonText (l);
    button.getProperties().set ("role", (juce::int64) roleColour (param).getARGB());
    addAndMakeVisible (button);
    attachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (ctx.apvts, spec (param).id, button);
    getProperties().set ("helpParam", idx (param));
    const auto h = help::forParam (param);
    button.setTooltip (h.title + ": " + (h.what.isNotEmpty() ? h.what : spec (param).name));
}

void Toggle::resized()
{
    // Only the switch and its label react to clicks, not the empty rest of the grid cell.
    const auto r = getLocalBounds();
    const auto text = button.getButtonText();
    const int w = juce::jmin (r.getWidth(), 36 + (text.isEmpty() ? 0 : juce::GlyphArrangement::getStringWidthInt (font (12.0f), text) + 10));
    button.setBounds (r.withWidth (w).withSizeKeepingCentre (w, juce::jmin (r.getHeight(), 26)));
}

//==============================================================================
Panel::Panel (UiContext& c, juce::String t, std::optional<P> onParam, juce::Colour a)
    : ctx (c), title (std::move (t)), accent (a)
{
    // "i" button: a help card for this panel (what it does, how to use it).
    helpTopic = help::topicForPanel (title);
    if (helpTopic.isNotEmpty())
    {
        getProperties().set ("helpTopic", helpTopic);
        info = std::make_unique<juce::TextButton> ("i");
        info->setTooltip ("How to use " + title);
        info->getProperties().set ("round", true);
        info->onClick = [this]
        {
            if (auto e = help::forTopic (helpTopic))
                HelpCard::show (*e, *info);
        };
        addAndMakeVisible (*info);
    }

    if (onParam.has_value())
    {
        power = std::make_unique<juce::ToggleButton>();
        power->getProperties().set ("role", (juce::int64) accent.getARGB());
        addAndMakeVisible (*power);
        powerAttachment = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment> (ctx.apvts, spec (*onParam).id, *power);
        power->onStateChange = [this] { repaint(); };
    }
}

void Panel::addControl (juce::Component* c)
{
    controls.push_back (c);
    addAndMakeVisible (c);
}

juce::Rectangle<int> Panel::getContentArea() const
{
    return getLocalBounds().reduced (8).withTrimmedTop (sizes::panelTitleH - 2);
}

void Panel::resized()
{
    if (power != nullptr)
        power->setBounds (getWidth() - 40, 5, 34, 16);
    if (info != nullptr)
        info->setBounds (getWidth() - (power != nullptr ? 64 : 26), 5, 18, 16);
    auto content = controlArea.has_value() ? *controlArea : getContentArea();
    if (visual != nullptr)
    {
        if (visualLeft)
        {
            visual->setBounds (content.removeFromLeft ((int) ((float) content.getWidth() * visualFraction)).reduced (0, 2));
            content.removeFromLeft (8);
        }
        else
        {
            visual->setBounds (content.removeFromTop ((int) ((float) content.getHeight() * visualFraction)));
            content.removeFromTop (6);
        }
    }
    layoutGrid (content, controls, columns);
}

void Panel::paint (juce::Graphics& g)
{
    // Static card: rendered once per size (and power state), then blitted.
    const bool on = power == nullptr || power->getToggleState();
    card.draw (g, getLocalBounds(), on ? 1u : 2u, [this, on] (juce::Graphics& cg, juce::Rectangle<int> area)
    {
        chassis::drawCard (cg, area.toFloat().reduced (0.5f));
        cg.setColour (on ? accent : colours::textDisabled);
        cg.fillRoundedRectangle (juce::Rectangle<float> (10.0f, 9.0f, 3.0f, 10.0f), 1.5f);
        cg.setColour (on ? colours::text : colours::textDim);
        cg.setFont (type::header (12.5f));
        cg.drawText (title.toUpperCase(), juce::Rectangle<int> (18, 4, getWidth() - 60, 20), juce::Justification::centredLeft);
    });
}

//==============================================================================
void layoutGrid (juce::Rectangle<int> area, const std::vector<juce::Component*>& items, int columns, int gap)
{
    if (items.empty() || columns <= 0)
        return;
    const int rows = ((int) items.size() + columns - 1) / columns;
    const int cellW = (area.getWidth() - gap * (columns - 1)) / columns;
    const int cellH = (area.getHeight() - gap * (rows - 1)) / rows;

    for (size_t i = 0; i < items.size(); ++i)
    {
        const int row = (int) i / columns, col = (int) i % columns;
        items[i]->setBounds (area.getX() + col * (cellW + gap), area.getY() + row * (cellH + gap), cellW, cellH);
    }
}

} // namespace vf::ui
