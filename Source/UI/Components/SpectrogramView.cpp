#include "SpectrogramView.h"

#include <juce_dsp/juce_dsp.h>

#include <cmath>

namespace fermata::ui
{

namespace
{
    int fftOrderFor (double sampleRate) noexcept
    {
        return sampleRate > 50000.0 ? 13 : 12;   // 8192 at 88.2/96 kHz, 4096 below: about 85 ms
    }

    constexpr int maxWindowsPerColumn = 4;
}

//==============================================================================
/** Computes one view at a time, column by column, newest request first. */
class SpectrogramView::Worker : public juce::Thread
{
public:
    struct Request
    {
        std::shared_ptr<const HeardAudio> audio;
        juce::int64 start = 0, end = 0;
        int width = 0, height = 0;
        juce::uint64 id = 0;
    };

    Worker() : juce::Thread ("Fermata spectrogram") { startThread (juce::Thread::Priority::low); }

    ~Worker() override
    {
        signalThreadShouldExit();
        wake.signal();
        stopThread (4000);
    }

    juce::uint64 post (Request r)
    {
        const juce::ScopedLock sl (lock);
        r.id = ++lastId;
        pending = std::move (r);
        hasPending = true;
        wake.signal();
        return lastId;
    }

    /** Columns finished for request `id` since `from`, as dB per row. */
    int collect (juce::uint64 id, int from, std::vector<float>& out, int& height) const
    {
        const juce::ScopedLock sl (lock);

        if (id != resultId)
            return from;

        height = resultHeight;
        out.assign (result.begin() + (std::ptrdiff_t) from * resultHeight,
                    result.begin() + (std::ptrdiff_t) columnsDone * resultHeight);
        return columnsDone;
    }

    bool busy() const noexcept { return working.load(); }

    std::vector<float> column (int x) const
    {
        const juce::ScopedLock sl (lock);

        if (! juce::isPositiveAndBelow (x, columnsDone))
            return {};

        return { result.begin() + (std::ptrdiff_t) x * resultHeight, result.begin() + (std::ptrdiff_t) (x + 1) * resultHeight };
    }

private:
    void run() override
    {
        while (! threadShouldExit())
        {
            Request r;

            {
                const juce::ScopedLock sl (lock);
                if (hasPending)
                {
                    r = std::move (pending);
                    pending = {};
                    hasPending = false;
                }
            }

            if (r.audio == nullptr || r.width <= 0 || r.height <= 0 || r.end <= r.start)
            {
                working = false;
                wake.wait (-1);
                continue;
            }

            working = true;
            compute (r);
            working = hasPendingNow();
        }
    }

    bool hasPendingNow() const
    {
        const juce::ScopedLock sl (lock);
        return hasPending;
    }

    bool superseded() const
    {
        return threadShouldExit() || hasPendingNow();
    }

    void compute (const Request& r)
    {
        const auto sampleRate = r.audio->getSampleRate();
        const auto order = fftOrderFor (sampleRate);
        const int size = 1 << order;

        if (fft == nullptr || fft->getSize() != size)
        {
            fft = std::make_unique<juce::dsp::FFT> (order);
            window.resize ((size_t) size);
            juce::dsp::WindowingFunction<float>::fillWindowingTables (window.data(), (size_t) size,
                                                                      juce::dsp::WindowingFunction<float>::hann, false);
            windowSum = 0.0f;
            for (auto w : window)
                windowSum += w;
        }

        {
            const juce::ScopedLock sl (lock);
            resultId = r.id;
            resultHeight = r.height;
            columnsDone = 0;
            result.assign ((size_t) r.width * (size_t) r.height, floorDb);
        }

        // Which bins each pixel row covers (row 0 is the top, the highest frequency).
        const auto binHz = sampleRate / size;
        std::vector<float> rowLow ((size_t) r.height), rowHigh ((size_t) r.height);

        for (int y = 0; y < r.height; ++y)
        {
            const auto hzTop = yToHz ((float) y, (float) r.height);
            const auto hzBottom = yToHz ((float) (y + 1), (float) r.height);
            rowLow[(size_t) y] = (float) (hzBottom / binHz);
            rowHigh[(size_t) y] = (float) (hzTop / binHz);
        }

        const auto samplesPerColumn = (double) (r.end - r.start) / r.width;
        const int windows = juce::jlimit (1, maxWindowsPerColumn, (int) std::ceil (samplesPerColumn / size));
        const auto toAmplitude = 2.0f / windowSum;

        std::vector<float> frame ((size_t) size * 2), power ((size_t) size / 2 + 1), column ((size_t) r.height);

        for (int x = 0; x < r.width; ++x)
        {
            if (superseded())
                return;

            std::fill (power.begin(), power.end(), 0.0f);

            for (int w = 0; w < windows; ++w)
            {
                const auto centre = (double) r.start + samplesPerColumn * (x + (w + 0.5) / windows);
                const auto first = (juce::int64) std::llround (centre) - size / 2;

                std::fill (frame.begin(), frame.end(), 0.0f);
                r.audio->read (frame.data(), first, size);

                for (int i = 0; i < size; ++i)
                    frame[(size_t) i] *= window[(size_t) i];

                fft->performFrequencyOnlyForwardTransform (frame.data(), true);

                for (size_t b = 0; b < power.size(); ++b)
                    power[b] = juce::jmax (power[b], frame[b]);
            }

            for (int y = 0; y < r.height; ++y)
            {
                const auto lo = rowLow[(size_t) y], hi = rowHigh[(size_t) y];
                float magnitude = 0.0f;

                if (hi - lo < 1.0f)
                {
                    // Narrower than a bin (low notes): interpolate at the row's centre.
                    const auto at = juce::jlimit (0.0f, (float) power.size() - 1.001f, 0.5f * (lo + hi));
                    const auto i = (size_t) at;
                    const auto f = at - (float) i;
                    magnitude = power[i] * (1.0f - f) + power[i + 1] * f;
                }
                else
                {
                    // Wider (high partials): the strongest bin, so partials stay sharp.
                    const auto from = (size_t) juce::jlimit (0, (int) power.size() - 1, (int) std::floor (lo));
                    const auto to = (size_t) juce::jlimit (0, (int) power.size() - 1, (int) std::ceil (hi));
                    for (auto b = from; b <= to; ++b)
                        magnitude = juce::jmax (magnitude, power[b]);
                }

                column[(size_t) y] = juce::Decibels::gainToDecibels (magnitude * toAmplitude, floorDb - 20.0f);
            }

            const juce::ScopedLock sl (lock);
            if (resultId != r.id)
                return;

            std::copy (column.begin(), column.end(), result.begin() + (std::ptrdiff_t) x * r.height);
            columnsDone = x + 1;
        }
    }

    juce::CriticalSection lock;
    juce::WaitableEvent wake;
    Request pending;
    bool hasPending = false;
    juce::uint64 lastId = 0;
    std::atomic<bool> working { false };

    juce::uint64 resultId = 0;
    int resultHeight = 0, columnsDone = 0;
    std::vector<float> result;

    std::unique_ptr<juce::dsp::FFT> fft;
    std::vector<float> window;
    float windowSum = 1.0f;
};

//==============================================================================
SpectrogramView::SpectrogramView()
    : worker (std::make_unique<Worker>())
{
    setOpaque (true);
    setInterceptsMouseClicks (false, false);

    // Colours from quiet to loud, through the theme's spectrum stops.
    const auto stops = (int) std::size (palette::spectrum);

    for (int i = 0; i < 256; ++i)
    {
        const auto t = std::pow ((float) i / 255.0f, 1.15f) * (float) (stops - 1);
        const auto k = juce::jmin (stops - 2, (int) t);
        const auto c = palette::spectrum[k].interpolatedWith (palette::spectrum[k + 1], t - (float) k);
        colours[(size_t) i] = c;
    }
}

SpectrogramView::~SpectrogramView()
{
    stopTimer();
    worker.reset();
}

float SpectrogramView::yToHz (float y, float height) noexcept
{
    const auto t = 1.0f - juce::jlimit (0.0f, 1.0f, y / juce::jmax (1.0f, height));
    return minHz * std::pow (maxHz / minHz, t);
}

float SpectrogramView::hzToY (float hz, float height) noexcept
{
    const auto t = std::log (juce::jlimit (minHz, maxHz, hz) / minHz) / std::log (maxHz / minHz);
    return (1.0f - t) * height;
}

void SpectrogramView::setAudio (std::shared_ptr<const HeardAudio> a)
{
    if (a == audio)
        return;

    audio = std::move (a);
    request();
}

void SpectrogramView::setVisibleRange (juce::int64 start, juce::int64 end)
{
    if (start == viewStart && end == viewEnd)
        return;

    viewStart = start;
    viewEnd = end;
    request();
}

bool SpectrogramView::isComputing() const noexcept
{
    return worker->busy() || (current.id != 0 && ! current.complete);
}

std::vector<float> SpectrogramView::getColumn (int x) const
{
    return worker->column (x);
}

void SpectrogramView::resized()
{
    request();
}

void SpectrogramView::request()
{
    const auto w = getWidth(), h = getHeight();

    if (audio == nullptr || w <= 0 || h <= 0 || viewEnd <= viewStart)
        return;

    if (current.id != 0 && current.columnsDrawn > 0)
        previous = current;   // drawn underneath until the new view covers it

    current = {};
    current.image = juce::Image (juce::Image::ARGB, w, h, true);
    current.start = viewStart;
    current.end = viewEnd;
    current.id = worker->post ({ audio, viewStart, viewEnd, w, h, 0 });

    startTimerHz (30);
}

void SpectrogramView::timerCallback()
{
    drainColumns();

    if (current.complete || current.id == 0)
        stopTimer();
}

void SpectrogramView::drainColumns()
{
    if (current.id == 0 || current.complete)
        return;

    std::vector<float> db;
    int height = 0;
    const auto from = current.columnsDrawn;
    const auto to = worker->collect (current.id, from, db, height);

    if (to > from && height == current.image.getHeight())
    {
        juce::Image::BitmapData pixels (current.image, juce::Image::BitmapData::writeOnly);

        for (int x = from; x < to; ++x)
            for (int y = 0; y < height; ++y)
            {
                const auto v = db[(size_t) ((x - from) * height + y)];
                const auto t = juce::jlimit (0.0f, 1.0f, (v - floorDb) / (ceilingDb - floorDb));
                pixels.setPixelColour (x, y, colours[(size_t) juce::roundToInt (t * 255.0f)]);
            }

        current.columnsDrawn = to;
        repaint();
    }

    if (current.columnsDrawn >= current.image.getWidth())
    {
        current.complete = true;
        previous = {};
    }
}

void SpectrogramView::paint (juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setGradientFill (juce::ColourGradient (palette::spectrumGroundTop, 0.0f, 0.0f,
                                             palette::spectrumGroundBottom, 0.0f, bounds.getHeight(), false));
    g.fillRect (bounds);

    if (viewEnd <= viewStart)
        return;

    const auto span = (double) (viewEnd - viewStart);
    auto xOf = [&] (juce::int64 t) { return (float) ((double) (t - viewStart) / span * bounds.getWidth()); };

    // The previous view where the new one hasn't reached yet, placed where its audio now is.
    if (previous.image.isValid() && ! current.complete)
    {
        const auto x0 = xOf (previous.start), x1 = xOf (previous.end);
        const auto newDrawnTo = (float) current.columnsDrawn;

        juce::Graphics::ScopedSaveState state (g);
        g.reduceClipRegion (juce::Rectangle<float> (newDrawnTo, 0.0f, bounds.getWidth() - newDrawnTo, bounds.getHeight()).toNearestInt());
        g.drawImage (previous.image, juce::Rectangle<float> (x0, 0.0f, x1 - x0, bounds.getHeight()),
                     juce::RectanglePlacement::stretchToFit);
    }

    if (current.image.isValid() && current.columnsDrawn > 0)
    {
        const auto x0 = xOf (current.start), x1 = xOf (current.end);
        g.drawImage (current.image, juce::Rectangle<float> (x0, 0.0f, x1 - x0, bounds.getHeight()),
                     juce::RectanglePlacement::stretchToFit);
    }
}

} // namespace fermata::ui
