#include "Visualizers.h"
#include "../dsp/Wavetables.h"
#include <complex>

namespace vf::ui
{

void setParamFromUi (UiContext& ctx, P p, float realValue)
{
    if (auto* param = ctx.processor.getParam (p))
    {
        param->beginChangeGesture();
        param->setValueNotifyingHost (spec (p).normalise (realValue));
        param->endChangeGesture();
    }
}

namespace
{
    float current (UiContext& ctx, P p) { return ctx.processor.getPatchFromParameters()[p]; }

    struct ShapePreset { const char* name; float position; };
    constexpr ShapePreset kAnalogShapes[] { { "Sin", 0.0f }, { "Tri", 1.0f / 7.0f }, { "Saw", 3.0f / 7.0f },
                                            { "Sqr", 5.0f / 7.0f }, { "Pls", 6.0f / 7.0f } };
}

//==============================================================================
juce::String WaveDisplay::frameName (int table, float position)
{
    static const char* names[Wavetables::kNumTables][Wavetables::kFrames] {
        { "Sine", "Triangle", "Tri-Saw", "Saw", "Saw-Square", "Square", "Pulse 25%", "Pulse 10%" },
        { "Soft", "Hollow", "Bright", "Peak 6", "Peak 12", "Comb", "Buzz", "Noisy" },
        { "Vowel U", "U-O", "Vowel O", "O-A", "Vowel A", "A-E", "Vowel E", "Vowel I" },
        { "FM 1:1 soft", "FM 1:1", "FM 1:2", "FM 1:2 hot", "FM 1:3", "FM 2:3", "FM 1:4", "FM 3:4" },
        { "Drawbar 1", "Drawbar 2", "Organ", "E-Piano", "Wurli", "Clav", "Bell", "Glass" },
        { "Sync 1.5", "Sync 2.3", "Sync 3.2", "Sync 4.6", "Fold 2", "Fold 4", "Fold 7", "Sync drive" } };
    const int t = juce::jlimit (0, Wavetables::kNumTables - 1, table);
    const int f = juce::jlimit (0, Wavetables::kFrames - 1, juce::roundToInt (position * (Wavetables::kFrames - 1)));
    return names[t][f];
}

WaveDisplay::WaveDisplay (UiContext& c, P table, P pos, P on, juce::Colour a)
    : ctx (c), tableParam (table), posParam (pos), onParam (on), accent (a)
{
    for (size_t i = 0; i < shapes.size(); ++i)
    {
        auto& b = shapes[i];
        b.setButtonText (kAnalogShapes[i].name);
        b.getProperties().set ("chip", true);
        static const char* fullNames[] { "Sine", "Triangle", "Saw", "Square", "Pulse" };
        b.setTooltip (juce::String ("Analog ") + fullNames[i]);
        b.onClick = [this, i]
        {
            setParamFromUi (ctx, tableParam, 0.0f);
            setParamFromUi (ctx, posParam, kAnalogShapes[i].position);
            setParamFromUi (ctx, onParam, 1.0f);
        };
        addAndMakeVisible (b);
    }
    setMouseCursor (juce::MouseCursor::LeftRightResizeCursor);
    setTooltip ("Drag to morph the waveform, scroll to change table, right-click for shapes");
    timerCallback();
    startTimerHz (30);
}

juce::Rectangle<int> WaveDisplay::waveArea() const
{
    return getLocalBounds().withTrimmedBottom (22);
}

void WaveDisplay::resized()
{
    auto row = getLocalBounds().removeFromBottom (18);
    const int w = row.getWidth() / (int) shapes.size();
    for (auto& b : shapes)
        b.setBounds (row.removeFromLeft (w).reduced (1, 0));
}

void WaveDisplay::timerCallback()
{
    const auto p = ctx.processor.getPatchFromParameters();
    const int t = p.choice (tableParam);
    const float pos = p[posParam];
    const bool on = p.on (onParam);
    if (t != lastTable || std::abs (pos - lastPos) > 1.0e-4f || on != lastOn)
    {
        lastTable = t;
        lastPos = pos;
        lastOn = on;
        for (size_t i = 0; i < shapes.size(); ++i)
            shapes[i].setToggleState (t == 0 && std::abs (pos - kAnalogShapes[i].position) < 0.02f, juce::dontSendNotification);
        repaint (waveArea());
    }
}

void WaveDisplay::paint (juce::Graphics& g)
{
    auto area = waveArea().toFloat();
    chassis::drawScopeWell (g, area, 8, 4);

    const auto& wt = Wavetables::get();
    const int table = juce::jmax (0, lastTable);
    const float pos = juce::jlimit (0.0f, 1.0f, lastPos);
    const float alpha = lastOn ? 1.0f : 0.35f;
    constexpr int points = 128;

    // Stacked frames (depth), drawn back to front.
    const auto inner = area.reduced (8.0f, 10.0f);
    const float depthX = inner.getWidth() * 0.12f, depthY = inner.getHeight() * 0.16f;
    const auto front = inner.withTrimmedRight (depthX).withTrimmedTop (depthY);

    for (int f = Wavetables::kFrames - 1; f >= 0; --f)
    {
        const float k = (float) f / (Wavetables::kFrames - 1);
        const auto r = front.translated (depthX * k, -depthY * k);
        juce::Path path;
        for (int i = 0; i <= points; ++i)
        {
            const double phase = (double) i / points;
            const float v = wt.frame (table, f, 0)[(int) (phase * (Wavetables::frameSize (0) - 1))];
            const float x = r.getX() + r.getWidth() * (float) phase;
            const float y = r.getCentreY() - v * r.getHeight() * 0.42f;
            if (i == 0) path.startNewSubPath (x, y); else path.lineTo (x, y);
        }
        const bool nearCurrent = std::abs (k - pos) < 0.5f / (Wavetables::kFrames - 1);
        g.setColour ((nearCurrent ? accent : colours::textDim).withAlpha ((nearCurrent ? 0.35f : 0.12f) * alpha));
        g.strokePath (path, juce::PathStrokeType (1.0f));
    }

    // Current morphed shape in front, with a soft glow.
    juce::Path wave;
    for (int i = 0; i <= points * 2; ++i)
    {
        const double phase = std::fmod ((double) i / points, 1.0 - 1.0e-9);
        const float v = wt.read (table, pos, 0, 0.0f, phase);
        const float x = front.getX() + front.getWidth() * (float) i / (points * 2);
        const float y = front.getCentreY() - v * front.getHeight() * 0.42f;
        if (i == 0) wave.startNewSubPath (x, y); else wave.lineTo (x, y);
    }
    chassis::drawTrace (g, wave, accent.withAlpha (alpha));

    // Labels: table + frame (mono), position bar
    g.setFont (type::header (10.5f));
    g.setColour (colours::text.withAlpha (alpha));
    g.drawText (choices::tables()[table].toUpperCase(), area.reduced (6.0f, 3.0f).toNearestInt(), juce::Justification::topLeft);
    g.setFont (type::value (10.0f));
    g.setColour (colours::textDim.withAlpha (alpha));
    g.drawText (frameName (table, pos), area.reduced (6.0f, 3.0f).toNearestInt(), juce::Justification::topRight);
    const auto bar = area.removeFromBottom (3.0f).reduced (6.0f, 0.0f);
    g.setColour (colours::track);
    g.fillRect (bar);
    g.setColour (accent.withAlpha (alpha));
    g.fillRect (bar.withWidth (bar.getWidth() * pos));
}

void WaveDisplay::mouseDown (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu()) { showMenu(); return; }
    dragStartPos = current (ctx, posParam);
    if (auto* p = ctx.processor.getParam (posParam)) p->beginChangeGesture();
}

void WaveDisplay::mouseDrag (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu()) return;
    const float delta = (float) e.getDistanceFromDragStartX() / (float) juce::jmax (80, getWidth());
    if (auto* p = ctx.processor.getParam (posParam))
        p->setValueNotifyingHost (spec (posParam).normalise (juce::jlimit (0.0f, 1.0f, dragStartPos + delta)));
}

void WaveDisplay::mouseUp (const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu()) return;
    if (auto* p = ctx.processor.getParam (posParam)) p->endChangeGesture();
}

void WaveDisplay::mouseDoubleClick (const juce::MouseEvent&)
{
    setParamFromUi (ctx, posParam, spec (posParam).def);
}

void WaveDisplay::mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w)
{
    const int t = (int) current (ctx, tableParam);
    const int next = juce::jlimit (0, Wavetables::kNumTables - 1, t + (w.deltaY > 0 ? -1 : 1));
    if (next != t)
        setParamFromUi (ctx, tableParam, (float) next);
}

void WaveDisplay::showMenu()
{
    juce::PopupMenu m;
    const int currentTable = (int) current (ctx, tableParam);
    for (int t = 0; t < Wavetables::kNumTables; ++t)
    {
        juce::PopupMenu frames;
        for (int f = 0; f < Wavetables::kFrames; ++f)
            frames.addItem (1000 + t * 100 + f, frameName (t, (float) f / (Wavetables::kFrames - 1)));
        m.addSubMenu (choices::tables()[t], frames, true, nullptr, t == currentTable);
    }
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [this] (int r)
    {
        if (r < 1000) return;
        const int t = (r - 1000) / 100, f = (r - 1000) % 100;
        setParamFromUi (ctx, tableParam, (float) t);
        setParamFromUi (ctx, posParam, (float) f / (Wavetables::kFrames - 1));
        setParamFromUi (ctx, onParam, 1.0f);
    });
}

//==============================================================================
EnvelopeDisplay::EnvelopeDisplay (UiContext& c, P attack, P decay, P sustain, P release, juce::Colour ac,
                                  std::optional<std::array<P, 3>> curveParams)
    : ctx (c), a (attack), d (decay), s (sustain), r (release), accent (ac), curves (curveParams)
{
    setTooltip ("Drag the points: attack, decay / sustain, release");
    timerCallback();
    startTimerHz (20);
}

float EnvelopeDisplay::timeToWidth (float seconds) const
{
    // 0 .. 10 s mapped to 0 .. 1 (log-ish), then scaled to a quarter of the width per segment.
    return std::log1p (seconds * 20.0f) / std::log1p (200.0f);
}

float EnvelopeDisplay::widthToTime (float w) const
{
    return std::expm1 (juce::jlimit (0.0f, 1.0f, w) * std::log1p (200.0f)) / 20.0f;
}

std::array<juce::Point<float>, 4> EnvelopeDisplay::points() const
{
    const auto p = ctx.processor.getPatchFromParameters();
    const auto area = getLocalBounds().toFloat().reduced (8.0f, 8.0f);
    const float seg = area.getWidth() / 3.3f;
    const float x0 = area.getX();
    const float xA = x0 + seg * timeToWidth (p[a]);
    const float xD = xA + seg * timeToWidth (p[d]);
    const float yS = area.getBottom() - area.getHeight() * p[s];
    const float xSusEnd = xD + seg * 0.3f;
    const float xR = xSusEnd + seg * timeToWidth (p[r]);
    return { juce::Point<float> { xA, area.getY() }, { xD, yS }, { xSusEnd, yS }, { xR, area.getBottom() } };
}

std::array<float, 3> EnvelopeDisplay::curveValues() const
{
    if (! curves.has_value())
        return { 0.5f, 1.0f, 1.0f };
    const auto p = ctx.processor.getPatchFromParameters();
    return { p[(*curves)[0]], p[(*curves)[1]], p[(*curves)[2]] };
}

void EnvelopeDisplay::timerCallback()
{
    const auto p = ctx.processor.getPatchFromParameters();
    const auto c = curveValues();
    const std::array<float, 7> now { p[a], p[d], p[s], p[r], c[0], c[1], c[2] };
    if (now != last) { last = now; repaint(); }
}

void EnvelopeDisplay::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    chassis::drawScopeWell (g, bounds, 8, 4);
    const auto area = bounds.reduced (8.0f, 8.0f);
    const auto pts = points();

    // The engine's curves (Envelope.h): the attack aims at its overshoot target and stops at 1; decay and release
    // aim past their end by their undershoot (none: plain exponentials, drawn to -40 dB at the stage time).
    const auto c = curveValues();
    const float sustain = ctx.processor.getPatchFromParameters()[s];
    const float ac = juce::jlimit (0.0f, 1.0f, c[0]);
    const float target = std::abs (ac - 0.5f) < 1.0e-6f ? 1.3f : 1.0f + 0.3f * std::pow (100.0f, 0.5f - ac);
    const float k = std::log (target / (target - 1.0f));
    auto under = [] (float curve) { const float u = 1.0f - juce::jlimit (0.0f, 1.0f, curve); return u * u; };
    auto span = [] (float u) { return u <= 0.0f ? 4.6f : std::log ((1.0f + u) / (0.01f + u)); };
    const float ud = under (c[1]), ur = under (c[2]);
    auto yOf = [&area] (float level) { return area.getBottom() - area.getHeight() * juce::jlimit (0.0f, 1.0f, level); };
    juce::Path path;
    path.startNewSubPath (area.getX(), area.getBottom());
    constexpr int steps = 24;
    for (int i = 1; i <= steps; ++i)
    {
        const float u = (float) i / steps;
        path.lineTo (area.getX() + (pts[0].x - area.getX()) * u, yOf (target * (1.0f - std::exp (-k * u))));
    }
    const float decayTo = sustain - ud * (1.0f - sustain);
    for (int i = 1; i <= steps; ++i)
    {
        const float u = (float) i / steps;
        const float level = decayTo + (1.0f - decayTo) * std::exp (-span (ud) * u);
        path.lineTo (pts[0].x + (pts[1].x - pts[0].x) * u, yOf (std::max (level, sustain)));
    }
    path.lineTo (pts[2]);
    for (int i = 1; i <= steps; ++i)
    {
        const float u = (float) i / steps;
        const float level = -ur * sustain + (sustain + ur * sustain) * std::exp (-span (ur) * u);
        path.lineTo (pts[2].x + (pts[3].x - pts[2].x) * u, yOf (std::max (level, 0.0f)));
    }

    juce::Path fill (path);
    fill.lineTo (pts[3].x, area.getBottom());
    fill.closeSubPath();
    chassis::drawTrace (g, path, accent, 1.8f, &fill, area);

    for (int i = 0; i < 4; ++i)
        if (i != 2)
            chassis::drawHandle (g, pts[(size_t) i], accent, i == dragging);
}

void EnvelopeDisplay::mouseDown (const juce::MouseEvent& e)
{
    const auto pts = points();
    dragging = -1;
    float best = 14.0f;
    for (int i : { 0, 1, 3 })
    {
        const float dist = e.position.getDistanceFrom (pts[(size_t) i]);
        if (dist < best) { best = dist; dragging = i; }
    }
    if (dragging < 0) return;
    for (auto p : { a, d, s, r })
        if (auto* param = ctx.processor.getParam (p)) param->beginChangeGesture();
    repaint();
}

void EnvelopeDisplay::mouseDrag (const juce::MouseEvent& e)
{
    if (dragging < 0) return;
    const auto area = getLocalBounds().toFloat().reduced (8.0f, 8.0f);
    const float seg = area.getWidth() / 3.3f;
    const auto pts = points();
    auto set = [&] (P p, float v)
    {
        if (auto* param = ctx.processor.getParam (p))
            param->setValueNotifyingHost (spec (p).normalise (spec (p).clamp (v)));
    };

    if (dragging == 0)
        set (a, widthToTime ((e.position.x - area.getX()) / seg));
    else if (dragging == 1)
    {
        set (d, widthToTime ((e.position.x - pts[0].x) / seg));
        set (s, (area.getBottom() - e.position.y) / area.getHeight());
    }
    else if (dragging == 3)
        set (r, widthToTime ((e.position.x - pts[2].x) / seg));
}

void EnvelopeDisplay::mouseUp (const juce::MouseEvent&)
{
    if (dragging >= 0)
        for (auto p : { a, d, s, r })
            if (auto* param = ctx.processor.getParam (p)) param->endChangeGesture();
    dragging = -1;
    repaint();
}

//==============================================================================
LfoDisplay::LfoDisplay (UiContext& c, int w, P sh, P sy, P ra, P di, P ph, P sm, juce::Colour ac)
    : ctx (c), which (w), shape (sh), sync (sy), rate (ra), division (di), phase (ph), smooth (sm), accent (ac)
{
    setTooltip ("Click to change the LFO shape. The dot shows where the LFO is now.");
    timerCallback();
    startTimerHz (30);
}

void LfoDisplay::timerCallback()
{
    const auto p = ctx.processor.getPatchFromParameters();
    const std::array<float, 6> now { p[shape], p[sync], p[rate], p[division], p[phase], p[smooth] };
    const float cp = ctx.processor.lfoUiPhase (which), cv = ctx.processor.lfoUiValue (which);
    if (now != last || std::abs (cp - cursorPhase) > 1.0e-4f || std::abs (cv - cursorValue) > 1.0e-4f)
    {
        last = now;
        cursorPhase = cp;
        cursorValue = cv;
        repaint();
    }
}

std::vector<float> LfoDisplay::curve (LfoShape sh, float startPhase, float smoothAmount, int pointsPerCycle, int cycles)
{
    // As dsp/Lfo.h: the shape read at (t + start) mod 1, random shapes step where the read wraps, then the one-pole
    // smoothing (time constant smooth^2 x a quarter cycle), run a cycle ahead so the curve shown is the settled one.
    juce::Random rng (7);
    std::vector<float> randoms ((size_t) (cycles + 4));
    for (auto& v : randoms) v = rng.nextFloat() * 2.0f - 1.0f;
    const int total = pointsPerCycle * (cycles + 1);
    const double tau = (double) (smoothAmount * smoothAmount) * 0.25;
    const float k = tau > 0.0 ? (float) (1.0 - std::exp (-1.0 / (tau * pointsPerCycle))) : 1.0f;
    std::vector<float> out;
    float y = 0.0f;
    bool first = true;
    for (int i = 0; i <= total; ++i)
    {
        const double t = (double) i / pointsPerCycle - 1.0 + (double) startPhase;     // a cycle of pre-roll
        const double read = t - std::floor (t);
        const int cycle = (int) std::floor (t) + 2;
        const float ph = (float) read;
        float v = 0.0f;
        switch (sh)
        {
            case LfoShape::Sine:         v = std::sin (6.2831853f * ph); break;
            case LfoShape::Triangle:     v = ph < 0.5f ? 4.0f * ph - 1.0f : 3.0f - 4.0f * ph; break;
            case LfoShape::Saw:          v = 1.0f - 2.0f * ph; break;
            case LfoShape::Square:       v = ph < 0.5f ? 1.0f : -1.0f; break;
            case LfoShape::SampleHold:   v = randoms[(size_t) juce::jlimit (0, (int) randoms.size() - 1, cycle)]; break;
            case LfoShape::SmoothRandom:
            {
                const float s = 0.5f - 0.5f * std::cos (3.14159265f * ph);
                const int c0 = juce::jlimit (0, (int) randoms.size() - 2, cycle);
                v = randoms[(size_t) c0] + (randoms[(size_t) c0 + 1] - randoms[(size_t) c0]) * s;
                break;
            }
        }
        y = first ? v : y + (v - y) * k;
        first = false;
        if (i >= pointsPerCycle)
            out.push_back (y);
    }
    return out;
}

void LfoDisplay::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    chassis::drawScopeWell (g, bounds, 8, 4);
    auto area = bounds.reduced (8.0f, 14.0f);
    const auto p = ctx.processor.getPatchFromParameters();
    const auto sh = (LfoShape) p.choice (shape);
    const float start = p[phase] / 360.0f;

    constexpr int perCycle = 100;
    const auto values = curve (sh, start, p[smooth], perCycle, 2);               // two cycles
    juce::Path path;
    for (size_t i = 0; i < values.size(); ++i)
    {
        const float x = area.getX() + area.getWidth() * (float) i / (float) (values.size() - 1);
        const float y = area.getCentreY() - values[i] * area.getHeight() * 0.45f;
        if (i == 0) path.startNewSubPath (x, y); else path.lineTo (x, y);
    }
    chassis::drawTrace (g, path, accent);

    // The live cursor: where the LFO is in its cycle (counted from its start) and the value it gives now.
    if (cursorPhase >= 0.0f)
    {
        float t = cursorPhase - start;
        t -= std::floor (t);
        // The random shapes draw an example curve (their real values are not known ahead), so the dot rides on it.
        const bool randomShape = sh == LfoShape::SampleHold || sh == LfoShape::SmoothRandom;
        const float onCurve = values[(size_t) juce::jlimit (0, (int) values.size() - 1, (int) std::lround (t * (float) perCycle))];
        const juce::Point<float> dot (area.getX() + area.getWidth() * 0.5f * t,
                                      area.getCentreY() - juce::jlimit (-1.0f, 1.0f, randomShape ? onCurve : cursorValue) * area.getHeight() * 0.45f);
        g.setColour (accent);
        g.fillEllipse (juce::Rectangle<float> (sizes::lfoDotD, sizes::lfoDotD).withCentre (dot));
    }

    g.setFont (type::value (10.0f));
    g.setColour (colours::textDim);
    const auto label = p.on (sync) ? choices::syncDivisions()[p.choice (division)] : juce::String (p[rate], 2) + " Hz";
    g.drawText (spec (shape).choices[p.choice (shape)] + "  -  " + label, bounds.reduced (6.0f, 2.0f).toNearestInt(), juce::Justification::topLeft);
}

void LfoDisplay::mouseDown (const juce::MouseEvent&)
{
    juce::PopupMenu m;
    const int cur = (int) current (ctx, shape);
    for (int i = 0; i < spec (shape).choices.size(); ++i)
        m.addItem (i + 1, spec (shape).choices[i], true, i == cur);
    m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this), [this] (int r)
    {
        if (r > 0) setParamFromUi (ctx, shape, (float) (r - 1));
    });
}

} // namespace vf::ui

namespace vf::ui
{

//==============================================================================
FilterDisplay::FilterDisplay (UiContext& c, juce::Colour ac) : ctx (c), accent (ac)
{
    setTooltip ("Drag left/right for cutoff, up/down for resonance");
    setMouseCursor (juce::MouseCursor::CrosshairCursor);
    timerCallback();
    startTimerHz (20);
}

void FilterDisplay::timerCallback()
{
    const auto p = ctx.processor.getPatchFromParameters();
    const std::array<float, 10> now { p[P::FltType], p[P::FltCutoff], p[P::FltRes], p[P::FltDrive], p[P::Flt2On],
                                      p[P::Flt2Type], p[P::Flt2Cutoff], p[P::Flt2Res], p[P::FltRouting], 0.0f };
    if (now != last) { last = now; repaint(); }
}

float FilterDisplay::responseDb (FilterType type, float cutoff, float res, float freq, int engine, float morph)
{
    return (float) (20.0 * std::log10 (std::max (1.0e-6, std::abs (response (type, cutoff, res, freq, engine, morph)))));
}

float FilterDisplay::patchResponseDb (const Patch& p, float freq)
{
    auto h = response ((FilterType) p.choice (P::FltType), p[P::FltCutoff], p[P::FltRes], freq, engineVersion (p), p[P::FltMorph]);
    if (p.on (P::Flt2On))
    {
        const auto h2 = response ((FilterType) p.choice (P::Flt2Type), p[P::Flt2Cutoff], p[P::Flt2Res], freq, engineVersion (p));
        h = p.choice (P::FltRouting) == (int) FilterRouting::Parallel ? h + h2 : h * h2;
    }
    return (float) (20.0 * std::log10 (std::max (1.0e-6, std::abs (h))));
}

std::complex<double> FilterDisplay::response (FilterType type, float cutoff, float res, float freq, int engine, float morph)
{
    using C = std::complex<double>;
    const C s (0.0, freq / std::max (5.0f, cutoff));
    auto svf = [] (C sN, double k, int out) -> C
    {
        const C den = sN * sN + k * sN + 1.0;
        switch (out)
        {
            case 0: return 1.0 / den;                  // LP
            case 1: return (k * sN) / den;             // BP (normalised)
            case 2: return (sN * sN) / den;            // HP
            default: return (sN * sN + 1.0) / den;     // notch
        }
    };
    const double resComp = 1.0 / (1.0 + 1.6 * res * res);
    const bool engine3 = engine >= 3;
    const double mix = juce::jlimit (0.0, 1.0, (double) morph);
    C h;
    switch (type)
    {
        case FilterType::LP12:
        {
            // As Filter.h: the morph's LP -> BP -> HP crossfade; engine 3 adds the plain low-pass for the bass it keeps.
            const double k = 2.0 - 1.9 * res;
            const C lp = svf (s, k, 0), bp = svf (s, k, 1), hp = svf (s, k, 2);
            const C morphed = mix < 0.5 ? lp + 2.0 * mix * (bp - lp) : bp + (2.0 * mix - 1.0) * (hp - bp);
            h = engine3 ? resComp * morphed + (1.0 - resComp) * std::max (0.0, 1.0 - 2.0 * mix) * svf (s, 1.414, 0) : morphed * resComp;
            break;
        }
        case FilterType::LP24:
        {
            const C resonant = svf (s, 1.848, 0) * svf (s, 0.765 + (0.12 - 0.765) * res, 0);
            h = engine3 ? resComp * resonant + (1.0 - resComp) * svf (s, 1.848, 0) * svf (s, 0.765, 0) : resonant * resComp;
            break;
        }
        case FilterType::BP:    h = svf (s, 2.0 - 1.9 * res, 1); break;
        case FilterType::HP:    h = svf (s, 2.0 - 1.9 * res, 2) * resComp; break;
        case FilterType::Notch: h = svf (s, 2.0 - 1.9 * res, 3) * resComp; break;
        case FilterType::Ladder:
        {
            // Engine 3: the input enters the loop scaled by 1 + k (the bass keeps its level); before, the output was
            // lifted by 1 + 0.35 k.
            const double k = (engine3 ? 4.1 : 3.96) * res;
            h = (engine3 ? 1.0 + k : 1.0 + 0.35 * k) / (std::pow (1.0 + s, 4.0) + k);
            break;
        }
        case FilterType::Formant:
        {
            static constexpr float table[5][3] { { 300, 870, 2240 }, { 570, 840, 2410 }, { 730, 1090, 2440 },
                                                 { 530, 1840, 2480 }, { 270, 2290, 3010 } };
            const float m = juce::jlimit (0.0f, 1.0f, std::log2 (std::max (cutoff, 100.0f) / 100.0f) / std::log2 (80.0f));
            const float fp = m * 4.0f;
            const int i0 = (int) fp, i1 = std::min (4, i0 + 1);
            const float fr = fp - (float) i0;
            const double k = 0.35 - 0.27 * res;
            static constexpr double gains[3] { 1.0, 0.7, 0.45 };
            for (int f = 0; f < 3; ++f)
            {
                const double fc = table[i0][f] + fr * (table[i1][f] - table[i0][f]);
                h += gains[f] * svf (C (0.0, freq / fc), k, 1);
            }
            h *= 1.6;
            break;
        }
        case FilterType::Diode:
        {
            const double k = 4.2 * res;
            h = (1.0 + 0.5 * k) * (0.55 * (1.0 + s) + 0.45) / (std::pow (1.0 + s, 4.0) + k);
            break;
        }
        case FilterType::Scream:
            h = svf (s, 2.0 - 1.98 * res, 0) * (1.0 + 0.6 * res) * resComp;
            break;
        case FilterType::Comb:
        {
            constexpr double sr = 48000.0;
            const double fb = 0.3 + 0.68 * res;
            const double d = sr / std::clamp ((double) cutoff, 25.0, sr * 0.45);
            const C z = std::exp (C (0.0, -2.0 * juce::MathConstants<double>::pi * freq / sr * d));
            h = 1.2 * std::sqrt (1.0 - fb) * (1.0 - 0.5 * fb) / (1.0 - fb * z);
            break;
        }
    }
    return h;
}

void FilterDisplay::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    chassis::drawScopeWell (g, bounds, 6, 3);
    const auto area = bounds.reduced (6.0f, 6.0f);

    const auto p = ctx.processor.getPatchFromParameters();
    const auto type = (FilterType) p.choice (P::FltType);
    const float cutoff = p[P::FltCutoff];

    // Grid: octave lines at 100 Hz, 1 kHz, 10 kHz and the 0 dB line.
    auto xFor = [&] (float hz) { return area.getX() + area.getWidth() * std::log (hz / 20.0f) / std::log (1000.0f); };
    auto yFor = [&] (float db) { return area.getY() + area.getHeight() * (18.0f - db) / 54.0f; };   // +18 .. -36 dB
    g.setColour (colours::white.withAlpha (0.08f));        // decade lines + 0 dB, a little above the 5 % grid
    for (float hz : { 100.0f, 1000.0f, 10000.0f })
        g.drawVerticalLine ((int) xFor (hz), area.getY(), area.getBottom());
    g.drawHorizontalLine ((int) yFor (0.0f), area.getX(), area.getRight());

    juce::Path path;
    const bool dual = p.on (P::Flt2On);
    const int n = type == FilterType::Comb || (dual && p.choice (P::Flt2Type) == (int) FilterType::Comb) ? 480 : 160;
    for (int i = 0; i <= n; ++i)
    {
        const float hz = 20.0f * std::pow (1000.0f, (float) i / (float) n);
        const float db = juce::jlimit (-36.0f, 18.0f, patchResponseDb (p, hz));
        const float x = area.getX() + area.getWidth() * (float) i / (float) n, y = yFor (db);
        if (i == 0) path.startNewSubPath (x, y); else path.lineTo (x, y);
    }
    juce::Path fill (path);
    fill.lineTo (area.getRight(), area.getBottom());
    fill.lineTo (area.getX(), area.getBottom());
    fill.closeSubPath();
    chassis::drawTrace (g, path, accent, 1.8f, &fill, area);

    const float cx = juce::jlimit (area.getX(), area.getRight(), xFor (cutoff));
    chassis::drawHandle (g, { cx, yFor (juce::jlimit (-36.0f, 18.0f, patchResponseDb (p, cutoff))) }, accent, isMouseButtonDown());

    g.setFont (type::value (10.0f));
    g.setColour (colours::textDim);
    auto hzText = [] (float hz) { return hz >= 1000.0f ? juce::String (hz / 1000.0f, 1) + " kHz" : juce::String (juce::roundToInt (hz)) + " Hz"; };
    juce::String label = spec (P::FltType).choices[p.choice (P::FltType)] + "  " + hzText (cutoff);
    if (dual)
        label << (p.choice (P::FltRouting) == (int) FilterRouting::Parallel ? "  |  " : "  >  ")
              << spec (P::Flt2Type).choices[p.choice (P::Flt2Type)] << "  " << hzText (p[P::Flt2Cutoff]);
    g.drawText (label, bounds.reduced (6.0f, 2.0f).toNearestInt(), juce::Justification::topLeft);
}

void FilterDisplay::mouseDown (const juce::MouseEvent& e)
{
    for (auto p : { P::FltCutoff, P::FltRes })
        if (auto* param = ctx.processor.getParam (p)) param->beginChangeGesture();
    mouseDrag (e);
}

void FilterDisplay::mouseDrag (const juce::MouseEvent& e)
{
    const auto area = getLocalBounds().toFloat().reduced (6.0f, 6.0f);
    const float xNorm = juce::jlimit (0.0f, 1.0f, (e.position.x - area.getX()) / area.getWidth());
    const float hz = 20.0f * std::pow (1000.0f, xNorm);
    const float res = juce::jlimit (0.0f, 1.0f, 1.0f - (e.position.y - area.getY()) / area.getHeight());
    if (auto* c = ctx.processor.getParam (P::FltCutoff)) c->setValueNotifyingHost (spec (P::FltCutoff).normalise (hz));
    if (auto* r = ctx.processor.getParam (P::FltRes)) r->setValueNotifyingHost (spec (P::FltRes).normalise (res));
}

void FilterDisplay::mouseUp (const juce::MouseEvent&)
{
    for (auto p : { P::FltCutoff, P::FltRes })
        if (auto* param = ctx.processor.getParam (p)) param->endChangeGesture();
}

} // namespace vf::ui
