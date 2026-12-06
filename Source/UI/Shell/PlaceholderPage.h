#pragma once

#include "../Theme/FermataTheme.h"

namespace fermata::ui
{

/** Stands in for a workspace that is designed but not built yet. */
class PlaceholderPage : public juce::Component
{
public:
    PlaceholderPage (juce::String pageTitle, juce::String pageDescription)
        : title (std::move (pageTitle)), description (std::move (pageDescription))
    {
        setTitle (title);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (palette::ground);
        auto card = getLocalBounds().withSizeKeepingCentre (juce::jmin (620, getWidth() - 40), 220);
        paintCard (g, card.toFloat());

        auto r = card.reduced (32, 28);
        drawCapsLabel (g, "Designed, being built next", r.removeFromTop (16));
        r.removeFromTop (8);
        g.setColour (palette::text);
        g.setFont (Typography::display (40.0f));
        g.drawText (title, r.removeFromTop (48), juce::Justification::centredLeft, true);
        r.removeFromTop (10);
        g.setColour (palette::textMuted);
        g.setFont (Typography::ui (15.0f));
        g.drawFittedText (description, r, juce::Justification::topLeft, 4, 1.0f);
    }

private:
    juce::String title, description;
};

} // namespace fermata::ui
