#include "LevelMeter.h"

namespace fermata::ui
{

LevelMeter::LevelMeter (Orientation o)
    : orientation (o),
      vblank (this, [this] (double t) { tick (t); })
{
    setOpaque (false);
    setInterceptsMouseClicks (false, false);
    setTitle ("Level meter");
}

void LevelMeter::setSource (MeterSource s)
{
    source = std::move (s);
}

void LevelMeter::setShowsTargetZone (bool b)
{
    showTargetZone = b;
    repaint();
}

void LevelMeter::resetClip()
{
    ballistics.resetClip();
    repaint();
}

void LevelMeter::pushReading (const MeterReading& r, double dt)
{
    const auto before = std::make_tuple (ballistics.getPeakDb(), ballistics.getRmsDb(), ballistics.getHoldDb(), ballistics.isClipLatched());
    ballistics.update (r.peakDb, r.rmsDb, r.clipped, dt);
    const auto after = std::make_tuple (ballistics.getPeakDb(), ballistics.getRmsDb(), ballistics.getHoldDb(), ballistics.isClipLatched());

    if (before != after)
    {
        repaint();

        if (onLevelsChanged)
            onLevelsChanged();
    }
}

void LevelMeter::tick (double timestamp)
{
    const auto dt = lastTimestamp > 0.0 ? juce::jlimit (0.0, 0.1, timestamp - lastTimestamp) : 1.0 / 60.0;
    lastTimestamp = timestamp;

    poll (dt);
}

void LevelMeter::poll (double dt)
{
    if (source)
        pushReading (source(), dt);
}

void LevelMeter::pollAllIn (juce::Component& root, double dt)
{
    if (auto* m = dynamic_cast<LevelMeter*> (&root))
        m->poll (dt);

    for (auto* child : root.getChildren())
        pollAllIn (*child, dt);
}

void LevelMeter::paint (juce::Graphics& g)
{
    auto area = getLocalBounds().toFloat();

    if (orientation == Orientation::horizontal)
        paintHorizontal (g, area);
    else
        paintVertical (g, area);
}

void LevelMeter::paintHorizontal (juce::Graphics& g, juce::Rectangle<float> area)
{
    const auto corner = 4.0f;
    const auto x = [&] (float db) { return area.getX() + InputMeterLaw::proportion (db) * area.getWidth(); };

    juce::Path clip;
    clip.addRoundedRectangle (area, corner);
    g.saveState();
    g.reduceClipRegion (clip);

    juce::ColourGradient grad (palette::signalLow, area.getX(), 0.0f, palette::record, area.getRight(), 0.0f, false);
    grad.addColour (0.68, palette::signal);
    grad.addColour (0.86, palette::caution);
    g.setGradientFill (grad);
    g.fillRect (area);

    // Cover the part above the current peak
    g.setColour (palette::control);
    g.fillRect (area.withLeft (x (ballistics.getPeakDb())));

    // RMS edge: a darker notch inside the lit part
    if (ballistics.getRmsDb() > InputMeterLaw::floorDb)
    {
        g.setColour (palette::ground.withAlpha (0.55f));
        g.fillRect (juce::Rectangle<float> (x (ballistics.getRmsDb()), area.getY(), 2.0f, area.getHeight()));
    }

    // Peak hold
    if (ballistics.getHoldDb() > InputMeterLaw::floorDb)
    {
        g.setColour (palette::text);
        g.fillRect (juce::Rectangle<float> (x (ballistics.getHoldDb()) - 1.0f, area.getY(), 2.0f, area.getHeight()));
    }

    if (showTargetZone)
    {
        const auto x1 = x (GainTarget::lowDb), x2 = x (GainTarget::highDb);
        const float dashes[] = { 2.0f, 2.0f };
        g.setColour (palette::brass.withAlpha (0.6f));
        g.drawDashedLine ({ x1, area.getY(), x1, area.getBottom() }, dashes, 2, 1.0f);
        g.drawDashedLine ({ x2, area.getY(), x2, area.getBottom() }, dashes, 2, 1.0f);
    }

    if (ballistics.isClipLatched())
    {
        g.setColour (palette::record);
        g.fillRect (area.withLeft (area.getRight() - 5.0f));
    }

    g.restoreState();
}

void LevelMeter::paintVertical (juce::Graphics& g, juce::Rectangle<float> area)
{
    const auto corner = 2.0f;
    const auto y = [&] (float db) { return area.getY() + FaderLaw::positionFromTop (db) * area.getHeight(); };

    g.setColour (palette::raised.darker (0.1f));
    g.fillRoundedRectangle (area, corner);

    juce::Path clip;
    clip.addRoundedRectangle (area, corner);
    g.saveState();
    g.reduceClipRegion (clip);

    juce::ColourGradient grad (palette::signalLow, 0.0f, area.getBottom(), palette::record, 0.0f, area.getY(), false);
    grad.addColour (1.0 - FaderLaw::positionFromTop (-18.0f), palette::signal);
    grad.addColour (1.0 - FaderLaw::positionFromTop (-6.0f), palette::caution);
    g.setGradientFill (grad);
    g.fillRect (area.withTop (y (ballistics.getPeakDb())));

    if (ballistics.getHoldDb() > FaderLaw::minDb)
    {
        g.setColour (palette::text.withAlpha (0.9f));
        g.fillRect (juce::Rectangle<float> (area.getX(), y (ballistics.getHoldDb()) - 1.0f, area.getWidth(), 1.5f));
    }

    if (ballistics.isClipLatched())
    {
        g.setColour (palette::record);
        g.fillRect (area.withHeight (4.0f));
    }

    g.restoreState();
}

//==============================================================================
StereoMeter::StereoMeter()
{
    addAndMakeVisible (left);
    addAndMakeVisible (right);
    setInterceptsMouseClicks (false, false);
}

void StereoMeter::setSources (MeterSource l, MeterSource r)
{
    left.setSource (std::move (l));
    right.setSource (std::move (r));
}

void StereoMeter::pushReadings (const MeterReading& l, const MeterReading& r, double dt)
{
    left.pushReading (l, dt);
    right.pushReading (r, dt);
}

void StereoMeter::resized()
{
    auto r = getLocalBounds();
    const auto gap = 3;
    const auto w = (r.getWidth() - gap) / 2;
    left.setBounds (r.removeFromLeft (w));
    r.removeFromLeft (gap);
    right.setBounds (r);
}

} // namespace fermata::ui
