#pragma once

#include "../Theme/FermataTheme.h"
#include "../Model/UiModel.h"

namespace fermata::ui
{

/** Draws audio the Fermata way: a translucent peak envelope with a solid RMS body inside it,
    so loudness reads at a glance while transients stay visible.

    Data comes from a WaveformSource (min, max and RMS per bin), one bin per pixel column,
    so drawing cost depends on the view width, not the file length.
*/
class WaveformView : public juce::Component
{
public:
    struct Style
    {
        juce::Colour peak = palette::wavePeak;
        juce::Colour rms  = palette::wave;
        juce::Colour background = juce::Colours::transparentBlack;

        static Style standard()  { return {}; }
        static Style live()      { return { palette::record.withAlpha (0.38f), juce::Colour (0xfff08a8d), {} }; }
        static Style dimmed()    { return { palette::wavePeak.withMultipliedAlpha (0.75f), palette::waveDim, {} }; }
        static Style lane (juce::Colour c) { return { c.withAlpha (0.28f), c, {} }; }
    };

    WaveformView();

    void setSource (const WaveformSource*);
    void setVisibleRange (juce::int64 startSample, juce::int64 endSample);   // default: whole source
    void setDrawnFraction (double fraction);   // live takes draw only the part recorded so far
    void setStyle (const Style&);
    void setSelection (juce::Range<double> fractionOfWidth);   // empty range = none
    void setPlayhead (double fractionOfWidth);                 // < 0 hides it

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void rebuild();

    const WaveformSource* source = nullptr;
    juce::int64 rangeStart = 0, rangeEnd = -1;
    double drawnFraction = 1.0, playhead = -1.0;
    juce::Range<double> selection;
    Style style;

    juce::Path peakPath, rmsPath;
    bool dirty = true;
    juce::uint32 builtVersion = 0;
    juce::int64 builtLength = -1;
    std::vector<WaveformSource::Bin> bins;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WaveformView)
};

} // namespace fermata::ui
