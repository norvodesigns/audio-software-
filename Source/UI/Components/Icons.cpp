#include "Icons.h"

namespace fermata::ui::icons
{

namespace
{
    Icon make (const char* svg, Style style)
    {
        return { juce::Drawable::parseSVGPath (svg), style };
    }
}

const Icon& goToStart()     { static const Icon i = make ("M6 5v14M18 6l-9 6 9 6z", Style::stroke); return i; }
const Icon& stop()          { static const Icon i = make ("M7 5h10a2 2 0 0 1 2 2v10a2 2 0 0 1-2 2H7a2 2 0 0 1-2-2V7a2 2 0 0 1 2-2z", Style::fill); return i; }
const Icon& play()          { static const Icon i = make ("M8 5l11 7-11 7z", Style::fill); return i; }
const Icon& loop()          { static const Icon i = make ("M17 2l4 4-4 4M3 11V9a3 3 0 0 1 3-3h15M7 22l-4-4 4-4M21 13v2a3 3 0 0 1-3 3H3", Style::stroke); return i; }
const Icon& check()         { static const Icon i = make ("M12 3a9 9 0 1 0 0 18a9 9 0 1 0 0-18zM8 12l3 3 5-6", Style::stroke); return i; }
const Icon& selectTime()    { static const Icon i = make ("M12 4v16M8 4h8M8 20h8", Style::stroke); return i; }
const Icon& spectralLasso() { static const Icon i = make ("M5 9c0-3 3-5 7-5s7 2 7 5-3 5-7 5c-2 0-3 1-3 2.5S10 20 8 20", Style::stroke); return i; }
const Icon& boxSelect()     { static const Icon i = make ("M4 8V4h4M16 4h4v4M20 16v4h-4M8 20H4v-4M8 10h8M8 14h5", Style::stroke); return i; }
const Icon& brush()         { static const Icon i = make ("M15 4l5 5-9 9H6v-5zM13 6l5 5", Style::stroke); return i; }
const Icon& heal()          { static const Icon i = make ("M4 20L14 10M15 3v3M18 6h3M15 9l2 2M20 3l-2 2", Style::stroke); return i; }
const Icon& split()         { static const Icon i = make ("M6 3v18M14 7l6-4v18l-6-4z", Style::stroke); return i; }
const Icon& fade()          { static const Icon i = make ("M3 19L21 5M3 19h18", Style::stroke); return i; }
const Icon& zoom()          { static const Icon i = make ("M11 4a7 7 0 1 0 0 14a7 7 0 1 0 0-14zM21 21l-5-5", Style::stroke); return i; }

void draw (juce::Graphics& g, const Icon& icon, juce::Rectangle<float> area, juce::Colour colour, float strokeWidth)
{
    const auto side = juce::jmin (area.getWidth(), area.getHeight());
    const auto target = area.withSizeKeepingCentre (side, side);
    const auto scale = side / 24.0f;
    const auto transform = juce::AffineTransform::scale (scale).translated (target.getX(), target.getY());

    g.setColour (colour);

    if (icon.style == Style::fill)
    {
        g.fillPath (icon.path, transform);
    }
    else
    {
        g.strokePath (icon.path,
                      juce::PathStrokeType (strokeWidth * scale, juce::PathStrokeType::curved, juce::PathStrokeType::rounded),
                      transform);
    }
}

} // namespace fermata::ui::icons
