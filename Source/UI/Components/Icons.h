#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

/*  Line icons on a 24 x 24 grid, matching the design canvas. Every icon-only button that uses
    one must also have a tooltip or accessible title that says what it does.
*/
namespace fermata::ui::icons
{
    enum class Style { stroke, fill };

    struct Icon
    {
        juce::Path path;
        Style style = Style::stroke;
    };

    const Icon& goToStart();
    const Icon& stop();
    const Icon& play();
    const Icon& loop();
    const Icon& check();
    const Icon& selectTime();
    const Icon& spectralLasso();
    const Icon& boxSelect();      // a range of time and frequency
    const Icon& brush();
    const Icon& heal();
    const Icon& split();
    const Icon& fade();
    const Icon& zoom();

    /** Draws an icon fitted into `area` (keeping the 24 x 24 proportions). */
    void draw (juce::Graphics&, const Icon&, juce::Rectangle<float> area, juce::Colour, float strokeWidth = 1.8f);
}
