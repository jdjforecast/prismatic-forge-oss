#include "Chassis.h"

namespace vf::ui::chassis
{

namespace
{
    // 1 % grain: a small tile of faint light / dark specks, generated once (message thread).
    const juce::Image& grainTile()
    {
        static const juce::Image tile = []
        {
            constexpr int n = 96;
            juce::Image img (juce::Image::ARGB, n, n, true);
            juce::Random rng (0x5eed);
            for (int y = 0; y < n; ++y)
                for (int x = 0; x < n; ++x)
                {
                    const float v = rng.nextFloat();
                    if (v < 0.5f)
                        img.setPixelAt (x, y, tokens::white.withAlpha (v * 0.02f));
                    else
                        img.setPixelAt (x, y, tokens::bgChassis.withAlpha ((v - 0.5f) * 0.05f));
                }
            return img;
        }();
        return tile;
    }

    juce::Path rounded (juce::Rectangle<float> r, float corner)
    {
        juce::Path p;
        p.addRoundedRectangle (r, corner);
        return p;
    }
}

void drawBackground (juce::Graphics& g, juce::Rectangle<int> area)
{
    const auto r = area.toFloat();
    // Lighter at the top centre, falling to the chassis colour (then a touch darker at the far corners).
    juce::ColourGradient grad (tokens::bgChassis.interpolatedWith (tokens::bgRaised, 0.35f), r.getCentreX(), r.getY(),
                               tokens::bgChassis.darker (0.25f), r.getX(), r.getBottom(), true);
    grad.addColour (0.8, tokens::bgChassis);
    g.setGradientFill (grad);
    g.fillRect (r);

    g.setTiledImageFill (grainTile(), 0, 0, 1.0f);
    g.fillRect (r);
}

void drawCard (juce::Graphics& g, juce::Rectangle<float> r, float corner)
{
    const auto path = rounded (r, corner);
    g.setGradientFill (juce::ColourGradient (tokens::bgPanel.interpolatedWith (tokens::bgRaised, 0.4f), 0.0f, r.getY(),
                                             tokens::bgPanel.darker (0.1f), 0.0f, r.getBottom(), false));
    g.fillPath (path);

    // Milled edge: a faint light line along the top, the hairline border all round.
    {
        juce::Graphics::ScopedSaveState s (g);
        g.reduceClipRegion (path);
        g.setColour (tokens::white.withAlpha (0.07f));
        g.drawHorizontalLine (juce::roundToInt (r.getY()) + 1, r.getX() + corner, r.getRight() - corner);
    }
    g.setColour (tokens::lineHairline);
    g.strokePath (path, juce::PathStrokeType (1.0f));
}

void drawCardShadow (juce::Graphics& g, juce::Rectangle<float> r, float corner)
{
    const juce::DropShadow wide (tokens::bgChassis.darker (0.6f).withAlpha (0.55f), 18, { 0, 6 });
    wide.drawForPath (g, rounded (r, corner));
    const juce::DropShadow tight (tokens::bgChassis.darker (0.6f).withAlpha (0.45f), 4, { 0, 1 });
    tight.drawForPath (g, rounded (r, corner));
}

void drawInset (juce::Graphics& g, juce::Rectangle<float> r, float corner)
{
    const auto path = rounded (r, corner);
    g.setColour (tokens::bgInset);
    g.fillPath (path);
    {
        juce::Graphics::ScopedSaveState s (g);
        g.reduceClipRegion (path);
        // Dark top shadow (the well is recessed)...
        g.setGradientFill (juce::ColourGradient (tokens::bgChassis.darker (0.6f).withAlpha (0.7f), 0.0f, r.getY(),
                                                 tokens::bgChassis.withAlpha (0.0f), 0.0f, r.getY() + 5.0f, false));
        g.fillRect (r.withHeight (5.0f));
    }
    g.setColour (tokens::bgChassis.darker (0.4f));
    g.strokePath (path, juce::PathStrokeType (1.0f));
    // ...and a faint light bottom edge.
    g.setColour (tokens::white.withAlpha (0.04f));
    g.drawHorizontalLine (juce::roundToInt (r.getBottom()), r.getX() + corner, r.getRight() - corner);
}

void drawGlass (juce::Graphics& g, juce::Rectangle<float> r, float corner)
{
    const auto path = rounded (r, corner);
    g.setColour (tokens::bgPanel.withAlpha (0.65f));
    g.fillPath (path);
    juce::ColourGradient border (tokens::accentAmber, r.getX(), r.getY(), tokens::accentViolet, r.getRight(), r.getBottom(), false);
    border.addColour (0.5, tokens::accentMagenta);
    g.setGradientFill (border);
    g.strokePath (rounded (r.reduced (0.5f), corner), juce::PathStrokeType (1.0f));
}

void drawTactile (juce::Graphics& g, juce::Rectangle<float> r, bool selected, bool highlighted, bool down, float corner)
{
    const auto path = rounded (r, corner);
    if (selected)
        g.setColour (tokens::bgRaised);
    else
        g.setGradientFill (juce::ColourGradient (tokens::bgRaised.interpolatedWith (tokens::lineField, down ? 0.0f : 0.35f), 0.0f, r.getY(),
                                                 tokens::bgPanel, 0.0f, r.getBottom(), false));
    g.fillPath (path);
    if (highlighted && ! down)
    {
        g.setColour (tokens::white.withAlpha (0.05f));
        g.fillPath (path);
    }
    if (! down)
    {
        juce::Graphics::ScopedSaveState s (g);
        g.reduceClipRegion (path);
        g.setColour (tokens::white.withAlpha (0.09f));
        g.drawHorizontalLine (juce::roundToInt (r.getY()) + 1, r.getX() + 1.0f, r.getRight() - 1.0f);
    }
    g.setColour (selected ? tokens::accentCyan : tokens::bgChassis.darker (0.3f));
    g.strokePath (path, juce::PathStrokeType (1.0f));
}

void drawPrimary (juce::Graphics& g, juce::Rectangle<float> r, bool highlighted, bool down, float corner)
{
    const auto path = rounded (r, corner);
    if (highlighted || down)
        drawGlow (g, path, tokens::accentMagenta, 1, 1.0f);
    g.setGradientFill (juce::ColourGradient (tokens::accentAmber, r.getX(), r.getCentreY(),
                                             tokens::accentMagenta, r.getRight(), r.getCentreY(), false));
    g.fillPath (path);
    if (down)
    {
        g.setColour (tokens::bgChassis.withAlpha (0.2f));
        g.fillPath (path);
    }
    else
    {
        juce::Graphics::ScopedSaveState s (g);
        g.reduceClipRegion (path);
        g.setColour (tokens::white.withAlpha (highlighted ? 0.35f : 0.22f));
        g.drawHorizontalLine (juce::roundToInt (r.getY()) + 1, r.getX() + 1.0f, r.getRight() - 1.0f);
    }
}

void drawGlow (juce::Graphics& g, const juce::Path& path, juce::Colour c, int tier, float strokeWidth)
{
    static constexpr float radius[] { 4.0f, 12.0f, 24.0f };
    const float rad = radius[juce::jlimit (0, 2, tier)];
    constexpr int layers = 4;
    for (int i = layers; i >= 1; --i)
    {
        const float t = (float) i / (float) layers;
        g.setColour (c.withAlpha (0.16f * (1.0f - t) + 0.03f));
        g.strokePath (path, juce::PathStrokeType (strokeWidth + rad * t, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
}

void drawGlowDot (juce::Graphics& g, juce::Point<float> centre, float radius, juce::Colour c, int tier)
{
    static constexpr float extra[] { 4.0f, 12.0f, 24.0f };
    const float e = extra[juce::jlimit (0, 2, tier)];
    g.setGradientFill (juce::ColourGradient (c.withAlpha (0.45f), centre.x, centre.y, c.withAlpha (0.0f),
                                             centre.x + radius + e, centre.y, true));
    g.fillEllipse (juce::Rectangle<float> (2.0f * (radius + e), 2.0f * (radius + e)).withCentre (centre));
    g.setColour (c);
    g.fillEllipse (juce::Rectangle<float> (2.0f * radius, 2.0f * radius).withCentre (centre));
}

void drawScopeWell (juce::Graphics& g, juce::Rectangle<float> r, int columns, int rows)
{
    drawInset (g, r);
    g.setColour (tokens::white.withAlpha (0.05f));
    for (int c = 1; c < columns; ++c)
        g.drawVerticalLine (juce::roundToInt (r.getX() + r.getWidth() * (float) c / (float) columns), r.getY() + 1.0f, r.getBottom() - 1.0f);
    for (int w = 1; w < rows; ++w)
        g.drawHorizontalLine (juce::roundToInt (r.getY() + r.getHeight() * (float) w / (float) rows), r.getX() + 1.0f, r.getRight() - 1.0f);
}

void drawTrace (juce::Graphics& g, const juce::Path& trace, juce::Colour c, float width, const juce::Path* fill,
                juce::Rectangle<float> fillArea)
{
    if (fill != nullptr)
    {
        g.setGradientFill (juce::ColourGradient (c.withAlpha (0.22f), 0.0f, fillArea.getY(), c.withAlpha (0.0f), 0.0f, fillArea.getBottom(), false));
        g.fillPath (*fill);
    }
    g.setColour (c.withAlpha (0.18f));                  // soft glow
    g.strokePath (trace, juce::PathStrokeType (width + 4.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    g.setColour (c);
    g.strokePath (trace, juce::PathStrokeType (width, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

void drawHandle (juce::Graphics& g, juce::Point<float> p, juce::Colour c, bool active)
{
    if (active)
        drawGlowDot (g, p, 5.0f, c, 0);
    const float r = active ? 5.0f : 4.0f;
    g.setColour (tokens::bgInset);
    g.fillEllipse (juce::Rectangle<float> (2.0f * r, 2.0f * r).withCentre (p));
    g.setColour (c);
    g.drawEllipse (juce::Rectangle<float> (2.0f * r, 2.0f * r).withCentre (p), 1.8f);
}

juce::Path tabShape (juce::Rectangle<float> r, float chamfer)
{
    juce::Path p;
    p.startNewSubPath (r.getX(), r.getY());
    p.lineTo (r.getRight() - chamfer, r.getY());
    p.lineTo (r.getRight(), r.getY() + chamfer);
    p.lineTo (r.getRight(), r.getBottom());
    p.lineTo (r.getX(), r.getBottom());
    p.closeSubPath();
    return p;
}

void drawEmblem (juce::Graphics& g, juce::Rectangle<float> r)
{
    // Drawn in a 36 x 32 box (x 12..48, y 8..40 of the brand mark), fitted into r.
    const auto t = juce::RectanglePlacement (juce::RectanglePlacement::centred)
                       .getTransformToFit ({ 12.0f, 8.0f, 36.0f, 32.0f }, r);
    juce::ColourGradient prism (tokens::accentAmber, 12.0f, 8.0f, tokens::accentCyan, 48.0f, 40.0f, false);
    prism.addColour (0.5, tokens::accentMagenta);
    prism.point1 = prism.point1.transformedBy (t);
    prism.point2 = prism.point2.transformedBy (t);

    juce::Path base;                                   // the forge base
    base.startNewSubPath (12, 36); base.lineTo (22, 12); base.lineTo (34, 12); base.lineTo (44, 36); base.lineTo (36, 36);
    base.lineTo (32, 26); base.lineTo (24, 26); base.lineTo (20, 36); base.closeSubPath();
    base.applyTransform (t);
    g.setGradientFill (prism);
    g.setOpacity (0.3f);
    g.fillPath (base);
    g.setOpacity (1.0f);

    juce::Path diamond;                                // the prism
    diamond.startNewSubPath (28, 8); diamond.lineTo (40, 24); diamond.lineTo (28, 40); diamond.lineTo (16, 24); diamond.closeSubPath();
    diamond.applyTransform (t);
    const float stroke = 2.5f * std::sqrt (std::abs (t.getDeterminant()));   // uniform scale, no rotation
    drawGlow (g, diamond, tokens::accentMagenta, 0, stroke);
    g.setGradientFill (prism);
    g.strokePath (diamond, juce::PathStrokeType (stroke, juce::PathStrokeType::mitered));

    g.setColour (tokens::accentAmber);                 // the core
    g.fillEllipse (juce::Rectangle<float> (7.0f, 7.0f).withCentre ({ 28.0f, 24.0f }).transformedBy (t));

    juce::Path spark;                                  // the spark
    spark.startNewSubPath (42, 12); spark.lineTo (44, 16); spark.lineTo (48, 18); spark.lineTo (44, 20); spark.lineTo (42, 24);
    spark.lineTo (40, 20); spark.lineTo (36, 18); spark.lineTo (40, 16); spark.closeSubPath();
    spark.applyTransform (t);
    g.setColour (tokens::accentMagenta);
    g.fillPath (spark);
}

} // namespace vf::ui::chassis
