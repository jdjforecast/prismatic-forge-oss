#pragma once

#include "Theme.h"

namespace vf::ui::chassis
{

// "Hardware edition" surfaces (SPEC 8.3), drawn only from the theme tokens. Static surfaces are meant
// to be rendered once per size into an image (see CachedLayer); only live elements repaint.

// Window background: chassis radial gradient (lighter at the top centre) with 1 % grain.
void drawBackground (juce::Graphics&, juce::Rectangle<int> area);

// Card (module panel): milled bg.panel gradient, hairline border, faint top highlight.
void drawCard (juce::Graphics&, juce::Rectangle<float> r, float corner = sizes::corner);

// Soft shadow under a card (drawn by the card's parent, outside the card).
void drawCardShadow (juce::Graphics&, juce::Rectangle<float> r, float corner = sizes::corner);

// Inset well (fields, scopes, wells): bg.inset, dark top shadow, faint light bottom edge.
void drawInset (juce::Graphics&, juce::Rectangle<float> r, float corner = sizes::corner);

// Glass HUD panel (scopes, analysers): translucent bg.panel over what is behind, with a 1 px
// amber -> magenta -> violet gradient border.
void drawGlass (juce::Graphics&, juce::Rectangle<float> r, float corner = sizes::corner);

// Tactile button face. selected: cyan outline + cyan text on bg.raised (selection / focus rule).
void drawTactile (juce::Graphics&, juce::Rectangle<float> r, bool selected, bool highlighted, bool down,
                  float corner = sizes::corner);

// The one filled gradient button (Generate): amber -> magenta.
void drawPrimary (juce::Graphics&, juce::Rectangle<float> r, bool highlighted, bool down, float corner = sizes::corner);

// Glow tiers for active or moving elements only (SPEC 8.1): 0 = 4 px, 1 = 12 px, 2 = 24 px.
void drawGlow (juce::Graphics&, const juce::Path&, juce::Colour, int tier, float strokeWidth = 1.5f);
void drawGlowDot (juce::Graphics&, juce::Point<float> centre, float radius, juce::Colour, int tier);

// Scope / curve display well (SPEC 8.4): inset well with a 5 % white grid (columns x rows cells).
void drawScopeWell (juce::Graphics&, juce::Rectangle<float> r, int columns = 8, int rows = 4);

// An anti-aliased trace in its role colour with a soft glow; fill (optional) shades under it.
void drawTrace (juce::Graphics&, const juce::Path& trace, juce::Colour, float width = 1.8f,
                const juce::Path* fill = nullptr, juce::Rectangle<float> fillArea = {});

// A draggable point on a curve display (hover / drag = larger, glowing).
void drawHandle (juce::Graphics&, juce::Point<float>, juce::Colour, bool active);

// Tab shape with a 45 degree chamfer on the top-right corner.
juce::Path tabShape (juce::Rectangle<float> r, float chamfer = 6.0f);

// Prismatic Forge emblem (prism diamond, forge base, spark) fitted into r.
void drawEmblem (juce::Graphics&, juce::Rectangle<float> r);

// An image of static drawing, rebuilt only when the size or the key changes.
class CachedLayer
{
public:
    // Draws the cached image at `area`, re-rendering it with `render` when needed.
    template <typename Render>
    void draw (juce::Graphics& g, juce::Rectangle<int> area, uint64_t key, Render&& render)
    {
        const float scale = juce::jmax (1.0f, g.getInternalContext().getPhysicalPixelScaleFactor());
        if (! image.isValid() || area.getWidth() != size.x || area.getHeight() != size.y || key != cachedKey
            || std::abs (scale - cachedScale) > 0.01f)
        {
            size = { area.getWidth(), area.getHeight() };
            cachedKey = key;
            cachedScale = scale;
            image = juce::Image (juce::Image::ARGB, juce::jmax (1, juce::roundToInt ((float) size.x * scale)),
                                 juce::jmax (1, juce::roundToInt ((float) size.y * scale)), true);
            juce::Graphics ig (image);
            ig.addTransform (juce::AffineTransform::scale (scale));
            render (ig, juce::Rectangle<int> (size.x, size.y));
        }
        g.drawImage (image, area.toFloat());
    }

    void invalidate() noexcept { image = {}; }

private:
    juce::Image image;
    juce::Point<int> size;
    uint64_t cachedKey = 0;
    float cachedScale = 1.0f;
};

} // namespace vf::ui::chassis
