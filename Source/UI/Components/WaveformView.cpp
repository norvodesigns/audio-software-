#include "WaveformView.h"

namespace fermata::ui
{

WaveformView::WaveformView()
{
    setInterceptsMouseClicks (false, false);
    setOpaque (false);
}

void WaveformView::setSource (const WaveformSource* s)
{
    if (s != source)
    {
        source = s;
        dirty = true;
        repaint();
    }
}

void WaveformView::setVisibleRange (juce::int64 start, juce::int64 end)
{
    if (start != rangeStart || end != rangeEnd)
    {
        rangeStart = start;
        rangeEnd = end;
        dirty = true;
        repaint();
    }
}

void WaveformView::setDrawnFraction (double f)
{
    f = juce::jlimit (0.0, 1.0, f);

    if (! juce::approximatelyEqual (f, drawnFraction))
    {
        drawnFraction = f;
        dirty = true;
        repaint();
    }
}

void WaveformView::setStyle (const Style& s)
{
    style = s;
    repaint();
}

void WaveformView::setSelection (juce::Range<double> r)
{
    if (r != selection)
    {
        selection = r;
        repaint();
    }
}

void WaveformView::setPlayhead (double f)
{
    if (! juce::approximatelyEqual (f, playhead))
    {
        playhead = f;
        repaint();
    }
}

void WaveformView::resized()
{
    dirty = true;
}

void WaveformView::rebuild()
{
    dirty = false;
    peakPath.clear();
    rmsPath.clear();

    if (source == nullptr || getWidth() <= 0 || getHeight() <= 0)
        return;

    builtVersion = source->getVersion();
    builtLength = source->getLengthInSamples();

    const auto end = rangeEnd > rangeStart ? rangeEnd : source->getLengthInSamples();
    const auto width = getWidth();
    const auto numBins = juce::jmax (0, juce::roundToInt (width * drawnFraction));

    if (end <= rangeStart || numBins < 2)
        return;

    const auto samplesPerBin = (double) (end - rangeStart) / (double) width;
    bins.clear();
    source->getBins (0, rangeStart, numBins, samplesPerBin, bins);

    if ((int) bins.size() < 2)
        return;

    const auto mid = (float) getHeight() * 0.5f;
    const auto scale = mid * 0.94f;

    auto envelope = [&] (juce::Path& p, auto top, auto bottom)
    {
        p.startNewSubPath (0.0f, mid - top (bins[0]) * scale);

        for (size_t i = 1; i < bins.size(); ++i)
            p.lineTo ((float) i, mid - top (bins[i]) * scale);

        for (size_t i = bins.size(); i-- > 0;)
            p.lineTo ((float) i, mid - bottom (bins[i]) * scale);

        p.closeSubPath();
    };

    envelope (peakPath, [] (const auto& b) { return b.max; }, [] (const auto& b) { return b.min; });
    envelope (rmsPath,  [] (const auto& b) { return b.rms; }, [] (const auto& b) { return -b.rms; });
}

void WaveformView::paint (juce::Graphics& g)
{
    if (! style.background.isTransparent())
        g.fillAll (style.background);

    if (! selection.isEmpty())
    {
        const auto x1 = (float) (selection.getStart() * getWidth()), x2 = (float) (selection.getEnd() * getWidth());
        g.setColour (palette::brass.withAlpha (0.14f));
        g.fillRect (juce::Rectangle<float> (x1, 0.0f, x2 - x1, (float) getHeight()));
        g.setColour (palette::brass);
        g.fillRect (juce::Rectangle<float> (x1, 0.0f, 1.0f, (float) getHeight()));
        g.fillRect (juce::Rectangle<float> (x2 - 1.0f, 0.0f, 1.0f, (float) getHeight()));
    }

    if (source != nullptr && (source->getVersion() != builtVersion || source->getLengthInSamples() != builtLength))
        dirty = true;

    if (dirty)
        rebuild();

    g.setColour (style.peak);
    g.fillPath (peakPath);
    g.setColour (style.rms);
    g.fillPath (rmsPath);

    if (playhead >= 0.0)
    {
        const auto x = (float) (playhead * getWidth());
        g.setColour (palette::text);
        g.fillRect (juce::Rectangle<float> (x - 1.0f, 0.0f, 2.0f, (float) getHeight()));
    }
}

} // namespace fermata::ui
