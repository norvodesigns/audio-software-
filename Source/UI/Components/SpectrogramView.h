#pragma once

#include "../Theme/FermataTheme.h"
#include "../Model/EditModel.h"

#include <atomic>
#include <memory>

namespace fermata::ui
{

/** The comp's spectrum over time, frequency on a log scale from 40 Hz to 20 kHz, in the warm
    spectrum colours.

    Computed on a background thread from a HeardAudio snapshot, column by column, at one column
    per pixel. While a new view is computed, the previous one is drawn where it still applies,
    so scrolling and zooming never flash. When a column covers more audio than one analysis
    window, it shows the loudest of several windows, so a short click stays visible however far
    out the view is zoomed.
*/
class SpectrogramView : public juce::Component,
                        private juce::Timer
{
public:
    SpectrogramView();
    ~SpectrogramView() override;

    static constexpr float minHz = 40.0f, maxHz = 20000.0f;

    /** Frequency at a height (0 at the top) and back. */
    static float yToHz (float y, float height) noexcept;
    static float hzToY (float hz, float height) noexcept;

    void setAudio (std::shared_ptr<const HeardAudio>);
    void setVisibleRange (juce::int64 start, juce::int64 end);

    /** True while columns are still being computed. */
    bool isComputing() const noexcept;

    /** dB per pixel row (0 at the top) for column x of the last view computed, for tests. */
    std::vector<float> getColumn (int x) const;

    void paint (juce::Graphics&) override;
    void resized() override;

    /** dBFS shown as the quietest and loudest colours. */
    static constexpr float floorDb = -100.0f, ceilingDb = -20.0f;

private:
    class Worker;

    void timerCallback() override;
    void request();
    void drainColumns();

    std::unique_ptr<Worker> worker;
    std::shared_ptr<const HeardAudio> audio;
    juce::int64 viewStart = 0, viewEnd = 0;

    struct Picture
    {
        juce::Image image;
        juce::int64 start = 0, end = 0;   // the range it shows
        juce::uint64 id = 0;
        int columnsDrawn = 0;
        bool complete = false;
    };

    Picture current, previous;
    std::array<juce::Colour, 256> colours;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SpectrogramView)
};

} // namespace fermata::ui
