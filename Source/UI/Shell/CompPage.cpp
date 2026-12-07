#include "CompPage.h"
#include "MainShell.h"

namespace fermata::ui
{

namespace
{
    constexpr int headerWidth = 170;
    constexpr int rulerHeight = 30;
    constexpr int compHeight = 112;
    constexpr int minRowHeight = 52;
    constexpr int maxRowHeight = 150;
    constexpr int editGrabPixels = 6;
    constexpr double listenSeconds = 2.0;   // pre- and post-roll when listening across an edit

    const juce::String dot (juce::CharPointer_UTF8 (" \xc2\xb7 "));

    juce::Colour colourForTake (int take)
    {
        return take > 0 ? palette::takeColour (take - 1) : palette::textMuted;
    }

    /** "2:14.300" (decimals 3), "2:14.3" (1), "2:14" (0). */
    juce::String timeText (juce::int64 samples, double rate, int decimals)
    {
        const auto scale = (juce::int64) std::llround (std::pow (10.0, decimals));
        const auto total = (juce::int64) std::llround ((double) juce::jmax<juce::int64> (0, samples) / juce::jmax (1.0, rate) * (double) scale);
        const auto minutes = total / (60 * scale);
        const auto rest = total % (60 * scale);
        auto text = juce::String (minutes) + ":" + juce::String (rest / scale).paddedLeft ('0', 2);

        if (decimals > 0)
            text << "." << juce::String (rest % scale).paddedLeft ('0', decimals);

        return text;
    }

    juce::String msText (juce::int64 samples, double rate)
    {
        return juce::String (juce::roundToInt ((double) samples * 1000.0 / juce::jmax (1.0, rate))) + " ms";
    }

    /** Gain of the incoming take across a crossfade, x from 0 to 1; the outgoing take gets the complement. */
    float fadeInGain (CompFadeShape shape, float x)
    {
        x = juce::jlimit (0.0f, 1.0f, x);

        switch (shape)
        {
            case CompFadeShape::linear:     return x;
            case CompFadeShape::sCurve:     return 0.5f - 0.5f * std::cos (x * juce::MathConstants<float>::pi);
            case CompFadeShape::equalPower: break;
        }

        return std::sin (x * juce::MathConstants<float>::halfPi);
    }

    float fadeOutGain (CompFadeShape shape, float x)
    {
        return shape == CompFadeShape::equalPower ? std::cos (juce::jlimit (0.0f, 1.0f, x) * juce::MathConstants<float>::halfPi)
                                                  : 1.0f - fadeInGain (shape, x);
    }

    void paintDiamond (juce::Graphics& g, juce::Point<float> c)
    {
        juce::Path d;
        d.addRectangle (-4.0f, -4.0f, 8.0f, 8.0f);
        g.setColour (palette::brass);
        g.fillPath (d, juce::AffineTransform::rotation (juce::MathConstants<float>::pi * 0.25f).translated (c));
    }
}

//==============================================================================
/** The card: ruler, the comp lane and one row per take in view, with all the mouse work. */
class CompPage::Timeline : public juce::Component
{
public:
    explicit Timeline (CompPage& p) : page (p)
    {
        // Clicks here keep the keyboard with the shell, so Space and the number keys always work.
        setMouseClickGrabsKeyboardFocus (false);

        compWave.setStyle ({ juce::Colour (0x38cfc6b6), palette::wave, {} });
        addAndMakeVisible (compWave);
    }

    //==============================================================================
    void reload()
    {
        compWave.setSource (page.comp != nullptr ? page.comp->getCompWaveform() : nullptr);
        rows = page.visibleTakes();

        while (rowWaves.size() > (int) rows.size()) rowWaves.removeLast();
        while (rowWaves.size() < (int) rows.size()) addAndMakeVisible (rowWaves.add (new WaveformView()));

        for (int i = 0; i < (int) rows.size(); ++i)
        {
            const auto& info = page.takes[(size_t) rows[(size_t) i]];
            rowWaves[i]->setSource (page.comp->getCompTakeWaveform (rows[(size_t) i]));
            rowWaves[i]->setStyle ({ colourForTake (info.take).withAlpha (0.22f), colourForTake (info.take).withMultipliedBrightness (0.85f), {} });
        }

        firstRow = juce::jlimit (0, juce::jmax (0, (int) rows.size() - 1), firstRow);
        resized();
        repaint();
    }

    void setView (juce::int64 start, juce::int64 end)
    {
        compWave.setVisibleRange (start, end);

        for (auto* w : rowWaves)
            w->setVisibleRange (start, end);

        repaint();
    }

    /** Moves the playhead, repainting only around the old and new positions. */
    void setPlayhead (juce::int64 position)
    {
        if (position == playhead)
            return;

        const auto oldX = xForTime (playhead), newX = xForTime (position);
        playhead = position;
        const auto lanes = getLanesBounds();

        for (auto x : { oldX, newX })
            if (x >= (float) lanes.getX() - 10.0f && x <= (float) lanes.getRight() + 10.0f)
                repaint (juce::Rectangle<float> (x - 10.0f, 0.0f, 20.0f, (float) getHeight()).getSmallestIntegerContainer());
    }

    /** Waveforms whose data changed (peaks finished building) are redrawn. */
    void checkWaveforms()
    {
        auto check = [] (WaveformView& w, const WaveformSource* s, juce::uint32& seen)
        {
            const auto v = s != nullptr ? s->getVersion() : 0u;
            if (v != seen) { seen = v; w.repaint(); }
        };

        check (compWave, page.comp != nullptr ? page.comp->getCompWaveform() : nullptr, compWaveVersion);
        rowWaveVersions.resize ((size_t) rowWaves.size());

        for (int i = 0; i < rowWaves.size() && i < (int) rows.size(); ++i)
            check (*rowWaves[i], page.comp->getCompTakeWaveform (rows[(size_t) i]), rowWaveVersions[(size_t) i]);
    }

    bool isDragging() const noexcept { return drag != Drag::none; }

    //==============================================================================
    void paint (juce::Graphics& g) override
    {
        paintCard (g, getLocalBounds().toFloat());

        if (page.comp == nullptr)
            return;

        paintRuler (g);

        const auto compArea = getCompBounds();
        g.setColour (palette::raised);
        g.fillRect (compArea);
        g.setColour (palette::lineStrong);
        g.fillRect (compArea.getX(), compArea.getBottom(), compArea.getWidth(), 1);
        paintCompHeader (g, compArea.withWidth (headerWidth));
        paintSegments (g, compArea.withTrimmedLeft (headerWidth));

        for (int i = 0; i < (int) rows.size(); ++i)
        {
            const auto r = getRowBounds (i);
            if (! r.isEmpty())
                paintRowHeader (g, i, r);
        }

        if (rows.empty() && page.segments.empty())
        {
            auto empty = getLocalBounds().withTrimmedTop (compArea.getBottom()).withSizeKeepingCentre (juce::jmin (getWidth() - 40, 440), 70);
            g.setColour (palette::text);
            g.setFont (Typography::display (24.0f));
            g.drawText ("Nothing to comp yet", empty.removeFromTop (32), juce::Justification::centred, false);
            g.setColour (palette::textSubtle);
            g.setFont (Typography::ui (13.0f));
            g.drawFittedText ("Record a few takes of a passage, then come back here to choose the best moments from each.",
                              empty, juce::Justification::centred, 2, 1.0f);
        }
        else if (rows.empty())
        {
            auto empty = getLocalBounds().withTrimmedTop (compArea.getBottom() + 1).withTrimmedLeft (headerWidth).withSizeKeepingCentre (400, 40);
            g.setColour (palette::textSubtle);
            g.setFont (Typography::ui (13.0f));
            g.drawFittedText ("No takes in this part of the session. Zoom out or scroll to find them.", empty, juce::Justification::centred, 2, 1.0f);
        }
    }

    void paintOverChildren (juce::Graphics& g) override
    {
        if (page.comp == nullptr)
            return;

        const auto lanes = getLanesBounds();
        g.saveState();
        g.reduceClipRegion (lanes);

        // The parts of each take that the comp uses
        for (int i = 0; i < (int) rows.size(); ++i)
        {
            const auto row = getRowBounds (i);
            if (row.isEmpty())
                continue;

            const auto take = page.takes[(size_t) rows[(size_t) i]].take;
            const auto colour = colourForTake (take);

            for (const auto& s : page.segments)
            {
                const auto from = s.start - s.sourceShift, to = s.end - s.sourceShift;   // where that audio is in the take

                if (s.take != take || to <= page.viewStart || from >= page.viewEnd)
                    continue;

                const auto r = juce::Rectangle<float>::leftTopRightBottom (xForTime (from), (float) row.getY() + 4.0f,
                                                                           xForTime (to), (float) row.getBottom() - 5.0f);
                g.setColour (colour.withAlpha (0.12f));
                g.fillRoundedRectangle (r, radius::small);
                g.setColour (colour);
                g.drawRoundedRectangle (r.reduced (0.75f), radius::small, 1.5f);
            }

            // Swipe or source selection being dragged on this row
            if ((drag == Drag::swipe || drag == Drag::source) && dragRow == i && dragged)
                paintRange (g, row, dragRange, drag == Drag::source ? "Source" : juce::String());

            // The marked source
            if (page.mode == Mode::sourceDest && drag != Drag::source)
            {
                const auto sd = page.comp->getSourceDest();
                if (sd.hasSource() && sd.sourceTake == take)
                    paintRange (g, row, { sd.sourceIn, sd.sourceOut }, "Source");
            }
        }

        // Destination points on the comp
        if (page.mode == Mode::sourceDest)
        {
            const auto comp = getCompBounds();
            auto sd = page.comp->getSourceDest();

            if (drag == Drag::dest && dragged)
            {
                sd.destIn = dragRange.getStart();
                sd.destOut = dragRange.getEnd();
            }

            if (sd.hasDestRange())
            {
                g.setColour (palette::brass.withAlpha (0.10f));
                g.fillRect (juce::Rectangle<float>::leftTopRightBottom (xForTime (sd.destIn), (float) comp.getY(), xForTime (sd.destOut), (float) comp.getBottom()));
            }

            if (sd.hasDestIn())
                paintFlag (g, comp, sd.destIn, "In");
            if (sd.hasDestRange())
                paintFlag (g, comp, sd.destOut, "Out");
        }

        // Playhead across the comp and the takes
        const auto x = xForTime (playhead);
        if (x >= (float) lanes.getX() && x <= (float) lanes.getRight())
        {
            const auto top = (float) getCompBounds().getY(), h = (float) (lanes.getBottom()) - top;

            for (int i = 3; i >= 1; --i)
            {
                g.setColour (palette::text.withAlpha (0.06f * (float) (4 - i)));
                g.fillRect (juce::Rectangle<float> (x - 1.0f - (float) i * 2.0f, top, 2.0f + (float) i * 4.0f, h));
            }

            g.setColour (palette::text);
            g.fillRect (juce::Rectangle<float> (x - 1.0f, top, 2.0f, h));
        }

        g.restoreState();
    }

    void resized() override
    {
        const auto compArea = getCompBounds();
        compWave.setBounds (compArea.withTrimmedLeft (headerWidth).withTrimmedTop (22).withTrimmedBottom (8));

        for (int i = 0; i < rowWaves.size(); ++i)
        {
            const auto r = getRowBounds (i);
            rowWaves[i]->setVisible (! r.isEmpty());
            rowWaves[i]->setBounds (r.withTrimmedLeft (headerWidth).reduced (0, 6).withTrimmedBottom (1));
        }
    }

    //==============================================================================
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (page.comp == nullptr)
            return;

        drag = Drag::none;
        dragged = false;
        const auto p = e.getPosition();

        if (auto* shell = findParentComponentOfClass<MainShell>())
            shell->grabKeyboardFocus();
        const auto t = timeForX ((float) p.x);
        const auto compArea = getCompBounds();

        // Headers: listen to that take, or back to the comp
        if (p.x < headerWidth)
        {
            if (compArea.contains (p))
                page.auditionRow (0);
            else if (const auto row = rowAt (p.y); row >= 0)
                page.auditionRow (row + 1);
            return;
        }

        if (p.y < compArea.getY())
        {
            drag = Drag::seek;
            seek (t);
        }
        else if (compArea.contains (p))
        {
            if (page.mode == Mode::sourceDest)
            {
                drag = Drag::dest;
                anchor = t;
                dragRange = { t, t };
            }
            else if (const auto edit = editAt ((float) p.x); edit >= 0)
            {
                page.selectEdit (edit);

                if (e.mods.isAltDown())
                {
                    drag = Drag::slide;
                    slideStart = page.edits[(size_t) edit].position;
                    page.model.beginGesture ("Slide Edit");
                }
            }
            else
            {
                page.selectEdit (-1);
                drag = Drag::seek;
                seek (t);
            }
        }
        else if (const auto row = rowAt (p.y); row >= 0)
        {
            drag = page.mode == Mode::sourceDest ? Drag::source : Drag::swipe;
            dragRow = row;
            anchor = t;
            dragRange = { t, t };
        }

        repaint();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (page.comp == nullptr || drag == Drag::none)
            return;

        dragged = dragged || e.getDistanceFromDragStart() > 3;
        const auto t = timeForX ((float) e.x);

        switch (drag)
        {
            case Drag::seek:
                seek (t);
                break;

            case Drag::swipe:
            case Drag::source:
            case Drag::dest:
                dragRange = { juce::jmin (anchor, t), juce::jmax (anchor, t) };
                repaint();
                break;

            case Drag::slide:
            {
                if (! juce::isPositiveAndBelow (page.selectedEdit, (int) page.edits.size()))
                    break;

                const auto wanted = slideStart + (juce::int64) std::llround ((double) e.getDistanceFromDragStartX() * samplesPerPixel());
                const auto now = page.edits[(size_t) page.selectedEdit].position;

                if (wanted != now && page.comp->slideEdit (page.selectedEdit, wanted - now))
                {
                    page.reload();
                    page.selectEditNear (wanted);
                }
                break;
            }

            case Drag::none:
                break;
        }
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (page.comp == nullptr)
            return;

        const auto finished = drag;
        drag = Drag::none;
        const auto t = timeForX ((float) e.x);

        switch (finished)
        {
            case Drag::swipe:
                if (dragged && juce::isPositiveAndBelow (dragRow, (int) rows.size()))
                {
                    page.comp->useTake (page.takes[(size_t) rows[(size_t) dragRow]].take, dragRange.getStart(), dragRange.getEnd());
                    page.reload();
                }
                else
                {
                    seek (t);
                }
                break;

            case Drag::source:
                if (dragged && juce::isPositiveAndBelow (dragRow, (int) rows.size()))
                {
                    auto sd = page.comp->getSourceDest();
                    sd.sourceTake = page.takes[(size_t) rows[(size_t) dragRow]].take;
                    sd.sourceIn = dragRange.getStart();
                    sd.sourceOut = dragRange.getEnd();
                    page.comp->setSourceDest (sd);
                }
                else
                {
                    seek (t);
                }
                break;

            case Drag::dest:
            {
                auto sd = page.comp->getSourceDest();
                sd.destIn = dragged ? dragRange.getStart() : t;
                sd.destOut = dragged ? dragRange.getEnd() : -1;
                page.comp->setSourceDest (sd);
                break;
            }

            case Drag::slide:
                page.model.endGesture();
                break;

            case Drag::seek:
            case Drag::none:
                break;
        }

        dragged = false;
        page.refresh();
        repaint();
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const auto p = e.getPosition();
        auto shape = juce::MouseCursor::NormalCursor;

        if (p.x < headerWidth)
            shape = (getCompBounds().contains (p) || rowAt (p.y) >= 0) ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor;
        else if (getCompBounds().contains (p))
            shape = page.mode == Mode::swipe && editAt ((float) p.x) >= 0
                       ? (e.mods.isAltDown() ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::PointingHandCursor)
                       : juce::MouseCursor::IBeamCursor;
        else if (rowAt (p.y) >= 0 || p.y < getCompBounds().getY())
            shape = juce::MouseCursor::IBeamCursor;

        setMouseCursor (shape);

        const auto hover = getCompBounds().contains (p) && page.mode == Mode::swipe ? editAt ((float) p.x) : -1;
        if (hover != hoveredEdit)
        {
            hoveredEdit = hover;
            repaint (getCompBounds());
        }
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        if (hoveredEdit >= 0)
        {
            hoveredEdit = -1;
            repaint (getCompBounds());
        }
    }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        if (page.comp == nullptr)
            return;

        if (e.mods.isCommandDown() || e.mods.isCtrlDown())
        {
            page.zoomBy (std::exp (-wheel.deltaY * 2.5), timeForX ((float) e.x));
            return;
        }

        if (e.x < headerWidth && rowsOverflow() && ! juce::approximatelyEqual (wheel.deltaY, 0.0f))
        {
            firstRow = juce::jlimit (0, (int) rows.size() - visibleRowCount(), firstRow + (wheel.deltaY < 0 ? 1 : -1));
            resized();
            repaint();
            return;
        }

        const auto delta = ! juce::approximatelyEqual (wheel.deltaX, 0.0f) ? -wheel.deltaX : -wheel.deltaY;
        const auto shift = (juce::int64) std::llround ((double) delta * (double) (page.viewEnd - page.viewStart) * 0.5);
        page.setVisibleRange (page.viewStart + shift, page.viewEnd + shift);
    }

    void mouseMagnify (const juce::MouseEvent& e, float scale) override
    {
        if (scale > 0.0f)
            page.zoomBy (1.0 / scale, timeForX ((float) e.x));
    }

    //==============================================================================
    juce::Rectangle<int> getCompBounds() const
    {
        return getLocalBounds().reduced (1).withTrimmedTop (rulerHeight).withHeight (compHeight);
    }

    juce::Rectangle<int> getLanesBounds() const
    {
        return getLocalBounds().reduced (1).withTrimmedTop (rulerHeight).withTrimmedLeft (headerWidth);
    }

    float xForTime (juce::int64 t) const
    {
        const auto lanes = getLanesBounds();
        const auto span = (double) juce::jmax<juce::int64> (1, page.viewEnd - page.viewStart);
        return (float) lanes.getX() + (float) ((double) (t - page.viewStart) / span * (double) lanes.getWidth());
    }

    juce::int64 timeForX (float x) const
    {
        const auto lanes = getLanesBounds();
        const auto t = (double) page.viewStart + (double) (x - (float) lanes.getX()) * samplesPerPixel();
        return juce::jmax<juce::int64> (0, (juce::int64) std::llround (t));
    }

private:
    enum class Drag { none, seek, swipe, source, dest, slide };

    double samplesPerPixel() const
    {
        return (double) juce::jmax<juce::int64> (1, page.viewEnd - page.viewStart) / (double) juce::jmax (1, getLanesBounds().getWidth());
    }

    juce::Rectangle<int> getRowsArea() const
    {
        return getLocalBounds().reduced (1).withTrimmedTop (rulerHeight + compHeight + 1);
    }

    int rowHeight() const
    {
        if (rows.empty())
            return minRowHeight;

        return juce::jlimit (minRowHeight, maxRowHeight, getRowsArea().getHeight() / (int) rows.size());
    }

    int visibleRowCount() const { return juce::jmax (1, getRowsArea().getHeight() / rowHeight()); }
    bool rowsOverflow() const   { return (int) rows.size() > visibleRowCount(); }

    juce::Rectangle<int> getRowBounds (int i) const
    {
        const auto area = getRowsArea();
        const auto shown = i - (rowsOverflow() ? firstRow : 0);

        if (shown < 0 || shown >= visibleRowCount())
            return {};

        const auto h = rowHeight();
        auto r = area.withY (area.getY() + shown * h).withHeight (h);
        return r.getIntersection (area);
    }

    int rowAt (int y) const
    {
        for (int i = 0; i < (int) rows.size(); ++i)
            if (const auto r = getRowBounds (i); ! r.isEmpty() && y >= r.getY() && y < r.getBottom())
                return i;

        return -1;
    }

    int editAt (float x) const
    {
        int best = -1;
        auto bestDistance = (float) editGrabPixels + 1.0f;

        for (int i = 0; i < (int) page.edits.size(); ++i)
        {
            const auto d = std::abs (xForTime (page.edits[(size_t) i].position) - x);
            if (d < bestDistance)
            {
                bestDistance = d;
                best = i;
            }
        }

        return best;
    }

    void seek (juce::int64 t)
    {
        page.model.setPlayheadPosition (t);
        setPlayhead (t);
    }

    //==============================================================================
    void paintRuler (juce::Graphics& g)
    {
        auto ruler = getLocalBounds().reduced (1).withHeight (rulerHeight).withTrimmedLeft (headerWidth);
        g.setColour (palette::hairline);
        g.fillRect (getLocalBounds().reduced (1).withTop (rulerHeight).withHeight (1).withTrimmedLeft (0));

        const auto rate = page.comp->getCompSampleRate();
        const auto span = (double) (page.viewEnd - page.viewStart) / rate;

        if (span <= 0.0 || ruler.getWidth() <= 0)
            return;

        // The smallest step that leaves room for a label
        const double steps[] = { 0.01, 0.02, 0.05, 0.1, 0.25, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600 };
        double step = 600.0;
        for (auto s : steps)
            if (s / span * ruler.getWidth() >= 84.0) { step = s; break; }

        const auto decimals = step < 0.1 ? 2 : (step < 1.0 ? 1 : 0);
        const auto first = std::ceil ((double) page.viewStart / rate / step) * step;

        g.saveState();
        g.reduceClipRegion (ruler);
        g.setFont (Typography::numeric (11.0f));

        for (auto t = first; t * rate < (double) page.viewEnd; t += step)
        {
            const auto x = juce::roundToInt (xForTime ((juce::int64) std::llround (t * rate)));
            g.setColour (palette::line);
            g.fillRect (x, ruler.getY() + 8, 1, 14);
            g.setColour (palette::textSubtle);
            g.drawText (timeText ((juce::int64) std::llround (t * rate), rate, decimals), x + 4, ruler.getY() + 8, 70, 14,
                        juce::Justification::centredLeft, false);
        }

        // Markers (movements and bars to revisit)
        const auto timelineSeconds = page.model.getTimelineLengthSeconds();
        for (const auto& m : page.model.getMarkers())
        {
            const auto at = (juce::int64) std::llround (m.position * timelineSeconds * rate);
            if (at < page.viewStart || at > page.viewEnd)
                continue;

            const auto x = xForTime (at);
            paintDiamond (g, { x, (float) ruler.getBottom() - 1.0f });
            g.setFont (Typography::ui (11.0f));
            const auto w = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), m.label) + 8;
            juce::Rectangle<float> label (x + 6.0f, (float) ruler.getY() + 7.0f, (float) w, 16.0f);
            g.setColour (palette::panel);
            g.fillRect (label);
            g.setColour (palette::brass);
            g.drawText (m.label, label, juce::Justification::centred, false);
        }

        g.restoreState();
    }

    void paintCompHeader (juce::Graphics& g, juce::Rectangle<int> r)
    {
        g.setColour (palette::line);
        g.fillRect (r.removeFromRight (1));

        const auto auditioned = page.comp->getAuditionedTake();
        auto text = r.reduced (16, 0).withSizeKeepingCentre (r.getWidth() - 32, 48);
        g.setColour (auditioned > 0 ? palette::textMuted : palette::brass);
        g.setFont (Typography::display (22.0f));
        g.drawText ("Comp", text.removeFromTop (26), juce::Justification::centredLeft, false);
        g.setFont (Typography::ui (12.0f));

        if (auditioned > 0)
        {
            g.setColour (colourForTake (auditioned));
            g.drawText ("Hearing Take " + juce::String (auditioned), text.removeFromTop (16), juce::Justification::centredLeft, true);
            g.setColour (palette::textSubtle);
            g.drawText ("Click or press 0 for the comp", text, juce::Justification::centredLeft, true);
        }
        else
        {
            g.setColour (palette::textSubtle);
            g.drawText ("What you will hear", text, juce::Justification::centredLeft, true);
        }
    }

    void paintSegments (juce::Graphics& g, juce::Rectangle<int> area)
    {
        g.saveState();
        g.reduceClipRegion (area);
        const auto rate = page.comp->getCompSampleRate();

        for (const auto& s : page.segments)
        {
            if (s.end <= page.viewStart || s.start >= page.viewEnd)
                continue;

            const auto x1 = xForTime (s.start), x2 = xForTime (s.end);
            const auto colour = colourForTake (s.take);
            g.setColour (colour.withAlpha (0.06f));
            g.fillRect (juce::Rectangle<float>::leftTopRightBottom (x1, (float) area.getY(), x2, (float) area.getBottom()));

            const auto visibleX = juce::jmax (x1, (float) area.getX());
            const auto width = x2 - visibleX;
            const auto label = s.take > 0 ? (width > 70.0f ? s.label : "T" + juce::String (s.take)) : s.label;

            if (width > 26.0f)
            {
                g.setColour (colour);
                g.setFont (Typography::ui (11.0f, Weight::semibold));
                g.drawText (label, juce::Rectangle<float> (visibleX + 6.0f, (float) area.getY() + 5.0f, width - 10.0f, 13.0f),
                            juce::Justification::centredLeft, true);
            }
        }

        for (int i = 0; i < (int) page.edits.size(); ++i)
        {
            const auto& e = page.edits[(size_t) i];
            if (e.position < page.viewStart - e.fadeLength || e.position > page.viewEnd + e.fadeLength)
                continue;

            const auto x = xForTime (e.position);
            const auto selected = i == page.selectedEdit;

            if (selected)
            {
                const auto half = (float) e.fadeLength * 0.5f / (float) samplesPerPixel();
                const auto w = juce::jmax (2.0f, half * 2.0f);
                g.setColour (palette::brass.withAlpha (0.14f));
                g.fillRect (juce::Rectangle<float> (x - w * 0.5f, (float) area.getY(), w, (float) area.getHeight()));
                g.setColour (palette::brass);
                g.fillRect (juce::Rectangle<float> (x - 1.0f, (float) area.getY(), 2.0f, (float) area.getHeight()));
                g.fillRoundedRectangle (juce::Rectangle<float> (x - 5.0f, (float) area.getY() + 2.0f, 10.0f, 14.0f), 3.0f);
                g.fillRoundedRectangle (juce::Rectangle<float> (x - 5.0f, (float) area.getBottom() - 16.0f, 10.0f, 14.0f), 3.0f);
            }
            else
            {
                g.setColour (palette::text.withAlpha (i == hoveredEdit ? 0.6f : 0.25f));
                g.fillRect (juce::Rectangle<float> (x - 0.5f, (float) area.getY() + 4.0f, 1.0f, (float) area.getHeight() - 8.0f));

                if (i == hoveredEdit)
                    g.fillRoundedRectangle (juce::Rectangle<float> (x - 4.0f, (float) area.getY() + 3.0f, 8.0f, 12.0f), 3.0f);
            }
        }

        juce::ignoreUnused (rate);
        g.restoreState();
    }

    void paintRowHeader (juce::Graphics& g, int i, juce::Rectangle<int> r)
    {
        const auto& info = page.takes[(size_t) rows[(size_t) i]];
        const auto auditioning = page.comp->getAuditionedTake() == info.take;
        auto head = r.removeFromLeft (headerWidth);

        g.setColour (auditioning ? palette::raised : palette::panel);
        g.fillRect (head);

        if (auditioning)
        {
            g.setColour (palette::brass);
            g.fillRect (head.withWidth (2));
        }

        g.setColour (palette::hairline);
        g.fillRect (head.getRight() - 1, head.getY(), 1, head.getHeight());
        g.setColour (palette::control);
        g.fillRect (r.getX() - headerWidth, r.getBottom() - 1, r.getWidth() + headerWidth, 1);

        auto content = head.reduced (14, 0);

        // Key badge: 1 to 9 play this take instead of the comp
        if (i < 9)
        {
            auto badge = content.removeFromRight (26).withSizeKeepingCentre (26, 26).toFloat();
            g.setColour (auditioning ? palette::brass : palette::control);
            g.fillRoundedRectangle (badge, radius::small);
            g.setColour (auditioning ? palette::brass : palette::line);
            g.drawRoundedRectangle (badge.reduced (0.5f), radius::small, 1.0f);
            g.setColour (auditioning ? palette::brassInk : palette::textMuted);
            g.setFont (Typography::numeric (11.0f, Weight::medium));
            g.drawText (juce::String (i + 1), badge, juce::Justification::centred, false);
            content.removeFromRight (8);
        }

        auto swatch = content.removeFromLeft (10).withSizeKeepingCentre (10, 10).toFloat();
        g.setColour (colourForTake (info.take));
        g.fillRoundedRectangle (swatch, 3.0f);
        content.removeFromLeft (10);

        const auto compact = r.getHeight() < 46;
        auto text = content.withSizeKeepingCentre (content.getWidth(), compact ? 18 : 36);
        g.setColour (auditioning ? palette::brass : palette::text);
        g.setFont (Typography::ui (13.0f, Weight::medium));
        g.drawText (info.title, text.removeFromTop (18), juce::Justification::centredLeft, true);

        if (! compact)
        {
            g.setColour (palette::textSubtle);
            g.setFont (Typography::numeric (12.0f));
            g.drawText (info.detail, text, juce::Justification::centredLeft, true);
        }
    }

    void paintRange (juce::Graphics& g, juce::Rectangle<int> row, juce::Range<juce::int64> range, const juce::String& label)
    {
        const auto r = juce::Rectangle<float>::leftTopRightBottom (xForTime (range.getStart()), (float) row.getY() + 2.0f,
                                                                   xForTime (range.getEnd()), (float) row.getBottom() - 3.0f);
        g.setColour (palette::brass.withAlpha (0.16f));
        g.fillRoundedRectangle (r, radius::small);
        g.setColour (palette::brass);
        g.drawRoundedRectangle (r.reduced (0.75f), radius::small, 1.5f);

        if (label.isNotEmpty() && r.getWidth() > 50.0f)
        {
            g.setFont (Typography::ui (11.0f, Weight::semibold));
            g.drawText (label, r.reduced (6.0f, 3.0f).withHeight (13.0f), juce::Justification::centredLeft, true);
        }
    }

    void paintFlag (juce::Graphics& g, juce::Rectangle<int> comp, juce::int64 at, const juce::String& label)
    {
        const auto x = xForTime (at);
        g.setColour (palette::brass);
        g.fillRect (juce::Rectangle<float> (x - 1.0f, (float) comp.getY(), 2.0f, (float) comp.getHeight()));
        g.setFont (Typography::ui (11.0f, Weight::semibold));
        const auto w = (float) juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), label) + 10.0f;
        const juce::Rectangle<float> flag (x + 1.0f, (float) comp.getY() + 3.0f, w, 16.0f);
        g.fillRoundedRectangle (flag, 3.0f);
        g.setColour (palette::brassInk);
        g.drawText (label, flag, juce::Justification::centred, false);
    }

    CompPage& page;
    WaveformView compWave;
    juce::OwnedArray<WaveformView> rowWaves;
    std::vector<int> rows;              // indices into page.takes
    std::vector<juce::uint32> rowWaveVersions;
    juce::uint32 compWaveVersion = 0;
    int firstRow = 0;
    juce::int64 playhead = 0;

    Drag drag = Drag::none;
    bool dragged = false;
    int dragRow = -1, hoveredEdit = -1;
    juce::int64 anchor = 0, slideStart = 0;
    juce::Range<juce::int64> dragRange;
};

//==============================================================================
/** The right-hand panel: the selected edit's crossfade, the crossfade for new edits, the
    source-to-destination points and what the comp is made from. */
class CompPage::Inspector : public juce::Component
{
public:
    explicit Inspector (CompPage& p) : page (p)
    {
        fadeLength.setSliderStyle (juce::Slider::LinearHorizontal);
        fadeLength.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        fadeLength.setRange (0.0, 250.0, 1.0);
        fadeLength.setSkewFactorFromMidPoint (40.0);
        fadeLength.setTitle ("Crossfade length");
        fadeLength.setColour (juce::Slider::thumbColourId, palette::brass);
        fadeLength.setColour (juce::Slider::trackColourId, palette::brass);
        fadeLength.setColour (juce::Slider::backgroundColourId, palette::control);
        fadeLength.onDragStart = [this] { if (editSelected()) page.model.beginGesture ("Crossfade"); };
        fadeLength.onDragEnd = [this] { if (editSelected()) page.model.endGesture(); };
        fadeLength.onValueChange = [this] { applyFade(); };
        addAndMakeVisible (fadeLength);

        shape.setItems ({ "Linear", "Equal power", "S-curve" });
        shape.setItemTooltip (0, "Keeps the level steady across the edit for two takes of the same passage from the same mics");
        shape.setItemTooltip (1, "Keeps the loudness steady when the two sides sound less alike");
        shape.setItemTooltip (2, "Starts and ends gently; good for longer crossfades");
        shape.onChange = [this] (int) { applyFade(); };
        addAndMakeVisible (shape);

        nudgeLeft.setTooltip ("Moves the edit 1 ms earlier; both takes stay where they are");
        nudgeRight.setTooltip ("Moves the edit 1 ms later; both takes stay where they are");
        nudgeLeft.onClick = [this] { nudge (-1.0); };
        nudgeRight.onClick = [this] { nudge (1.0); };
        addAndMakeVisible (nudgeLeft);
        addAndMakeVisible (nudgeRight);

        setVariant (listen, ButtonVariant::primary);
        listen.setTooltip ("Plays two seconds either side of the edit (Space)");
        listen.onClick = [this] { page.handlePlayStop(); };
        addAndMakeVisible (listen);

        setVariant (overwrite, ButtonVariant::primary);
        overwrite.setTooltip ("Places the source at the destination in point, over what is there");
        insert.setTooltip ("Places the source at the destination in point and moves what follows later");
        replace.setTooltip ("Replaces the destination range with the source; what follows moves by the difference");
        overwrite.onClick = [this] { sourceDestEdit (CompEditMode::overwrite); };
        insert.onClick = [this] { sourceDestEdit (CompEditMode::insert); };
        replace.onClick = [this] { sourceDestEdit (CompEditMode::replace); };
        setVariant (clearPoints, ButtonVariant::quiet);
        clearPoints.onClick = [this] { page.comp->setSourceDest ({}); page.refresh(); };

        for (auto* b : { &overwrite, &insert, &replace, &clearPoints })
            addAndMakeVisible (b);
    }

    void update()
    {
        if (page.comp == nullptr)
            return;

        const auto rate = page.comp->getCompSampleRate();
        const auto* edit = editSelected() ? &page.edits[(size_t) page.selectedEdit] : nullptr;
        const auto ms = edit != nullptr ? (double) edit->fadeLength * 1000.0 / rate : page.comp->getDefaultCrossfadeMs();
        const auto currentShape = edit != nullptr ? edit->shape : page.comp->getDefaultFadeShape();

        updating = true;
        if (! fadeLength.isMouseButtonDown())
            fadeLength.setValue (std::round (ms), juce::dontSendNotification);
        shape.setSelectedIndex ((int) currentShape, juce::dontSendNotification);
        updating = false;

        const auto sd = page.comp->getSourceDest();
        replace.setEnabled (sd.hasSource() && sd.hasDestRange());
        overwrite.setEnabled (sd.hasSource() && sd.hasDestIn());
        insert.setEnabled (sd.hasSource() && sd.hasDestIn());
        clearPoints.setEnabled (sd.sourceTake > 0 || sd.hasDestIn());

        // Texts, then layout only when it changes shape
        juce::String newCaps, newTitle;

        if (page.mode == Mode::sourceDest)
        {
            newCaps = "Source to destination";
            newTitle = sd.hasSource() ? "Take " + juce::String (sd.sourceTake) + " into the comp" : juce::String ("Mark a source");
        }
        else if (edit != nullptr)
        {
            newCaps = "Selected edit" + dot + timeText (edit->position, rate, 3);
            newTitle = edit->fromLabel + " into " + edit->toLabel;
        }
        else
        {
            newCaps = "New edits";
            newTitle = "Swipe to comp";
        }

        const auto signature = newCaps + "|" + newTitle + "|" + juce::String (fadeLength.getValue()) + "|" + juce::String ((int) currentShape)
                             + "|" + juce::String (sd.sourceTake) + ":" + juce::String (sd.sourceIn) + ":" + juce::String (sd.sourceOut)
                             + ":" + juce::String (sd.destIn) + ":" + juce::String (sd.destOut) + "|" + juce::String (page.compVersion);
        const auto layoutKey = (int) page.mode * 2 + (edit != nullptr ? 1 : 0);
        caps = newCaps;
        title = newTitle;

        if (layoutKey != lastLayout || titleLines() != lastTitleLines)
        {
            lastLayout = layoutKey;
            resized();
        }

        if (signature != lastSignature)
        {
            lastSignature = signature;
            repaint();
        }
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (palette::chrome);
        g.setColour (palette::hairline);
        g.fillRect (getLocalBounds().removeFromLeft (1));

        if (page.comp == nullptr)
            return;

        const auto rate = page.comp->getCompSampleRate();
        const auto* edit = editSelected() ? &page.edits[(size_t) page.selectedEdit] : nullptr;

        g.setColour (palette::text);
        g.setFont (Typography::display (30.0f));
        g.drawFittedText (title, titleArea, juce::Justification::topLeft, 2, 1.0f);
        drawCapsLabel (g, caps, capsArea);

        if (! body.isEmpty() && bodyText.isNotEmpty())
        {
            g.setColour (palette::textMuted);
            g.setFont (Typography::ui (13.0f));
            g.drawFittedText (bodyText, body, juce::Justification::topLeft, 4, 1.0f);
        }

        if (! diagram.isEmpty() && edit != nullptr)
            paintDiagram (g, diagram, *edit);

        if (! pointsCard.isEmpty())
            paintPoints (g, pointsCard, rate);

        // Crossfade length and shape labels
        g.setFont (Typography::ui (13.0f));
        g.setColour (palette::textMuted);
        g.drawText (edit != nullptr ? "Crossfade length" : "Crossfade for new edits", lengthLabel, juce::Justification::centredLeft, false);
        g.setColour (palette::text);
        g.setFont (Typography::numeric (13.0f));
        g.drawText (juce::String ((int) fadeLength.getValue()) + " ms", lengthLabel, juce::Justification::centredRight, false);
        g.setFont (Typography::ui (13.0f));
        g.setColour (palette::textMuted);
        g.drawText ("Shape", shapeLabel, juce::Justification::centredLeft, false);

        if (! sourceHelp.isEmpty())
        {
            g.setColour (palette::textSubtle);
            g.setFont (Typography::ui (12.0f));
            g.drawFittedText ("Overwrite covers what is there. Insert moves the music after the in point later. Replace swaps the destination range for the source.",
                              sourceHelp, juce::Justification::topLeft, 3, 1.0f);
        }

        // What the comp is made from
        if (! madeFrom.isEmpty())
        {
            auto r = madeFrom;
            g.setColour (palette::hairline);
            g.fillRect (r.removeFromTop (1));
            r.removeFromTop (16);
            drawCapsLabel (g, "Comp made from", r.removeFromTop (16));
            r.removeFromTop (6);
            segmentRows.clear();

            if (page.segments.empty())
            {
                g.setColour (palette::textSubtle);
                g.setFont (Typography::ui (13.0f));
                g.drawText ("Nothing yet", r.removeFromTop (26), juce::Justification::centredLeft, false);
            }

            for (const auto& s : page.segments)
            {
                if (r.getHeight() < 26)
                    break;

                auto row = r.removeFromTop (26);
                segmentRows.push_back ({ row, s.start });
                const auto colour = colourForTake (s.take);
                g.setColour (colour);
                g.fillRoundedRectangle (row.removeFromLeft (8).withSizeKeepingCentre (8, 8).toFloat(), 2.0f);
                row.removeFromLeft (10);
                g.setColour (palette::textMuted);
                g.setFont (Typography::numeric (12.0f));
                g.drawText (timeText (s.start, rate, 1) + " to " + timeText (s.end, rate, 1), row, juce::Justification::centredLeft, true);
                g.setColour (colour);
                g.setFont (Typography::ui (12.0f, Weight::medium));
                g.drawText (s.label, row, juce::Justification::centredRight, true);
            }
        }
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (20).withTrimmedLeft (1);
        const auto* edit = editSelected() ? &page.edits[(size_t) page.selectedEdit] : nullptr;

        diagram = pointsCard = body = sourceHelp = {};
        bodyText = {};

        capsArea = r.removeFromTop (16);
        r.removeFromTop (6);
        lastTitleLines = titleLines();
        titleArea = r.removeFromTop (lastTitleLines > 1 ? 68 : 36);
        r.removeFromTop (16);

        const auto showEditControls = page.mode == Mode::swipe && edit != nullptr;
        nudgeLeft.setVisible (showEditControls);
        nudgeRight.setVisible (showEditControls);
        listen.setVisible (showEditControls);

        for (auto* b : { &overwrite, &insert, &replace, &clearPoints })
            b->setVisible (page.mode == Mode::sourceDest);

        if (page.mode == Mode::sourceDest)
        {
            pointsCard = r.removeFromTop (100);
            r.removeFromTop (14);
            auto buttons = r.removeFromTop (36);
            const auto w = (buttons.getWidth() - 16) / 3;
            overwrite.setBounds (buttons.removeFromLeft (w));
            buttons.removeFromLeft (8);
            insert.setBounds (buttons.removeFromLeft (w));
            buttons.removeFromLeft (8);
            replace.setBounds (buttons);
            r.removeFromTop (10);
            sourceHelp = r.removeFromTop (48);
            clearPoints.setBounds (r.removeFromTop (30).removeFromLeft (110));
            r.removeFromTop (18);
        }
        else if (edit != nullptr)
        {
            diagram = r.removeFromTop (130);
            r.removeFromTop (18);
        }
        else
        {
            bodyText = "Drag across any take to use that stretch in the comp. Click an edit in the comp to fine-tune its crossfade; Alt-drag it to slide it.";
            body = r.removeFromTop (60);
            r.removeFromTop (14);
        }

        lengthLabel = r.removeFromTop (20);
        r.removeFromTop (6);
        fadeLength.setBounds (r.removeFromTop (24));
        r.removeFromTop (14);
        shapeLabel = r.removeFromTop (20);
        r.removeFromTop (6);
        shape.setBounds (r.removeFromTop (34));
        r.removeFromTop (18);

        if (showEditControls)
        {
            auto row = r.removeFromTop (36);
            nudgeLeft.setBounds (row.removeFromLeft ((row.getWidth() - 8) / 2));
            row.removeFromLeft (8);
            nudgeRight.setBounds (row);
            r.removeFromTop (10);
            listen.setBounds (r.removeFromTop (40));
            r.removeFromTop (20);
        }

        madeFrom = r;
        repaint();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        // Click a line of "Comp made from" to go there
        for (const auto& [area, start] : segmentRows)
            if (area.contains (e.getPosition()))
            {
                page.model.setPlayheadPosition (start);
                page.refresh();
                return;
            }
    }

private:
    int titleLines() const
    {
        const auto width = getWidth() - 41;
        return width > 0 && juce::GlyphArrangement::getStringWidthInt (Typography::display (30.0f), title) > width ? 2 : 1;
    }

    bool editSelected() const
    {
        return page.mode == Mode::swipe && juce::isPositiveAndBelow (page.selectedEdit, (int) page.edits.size());
    }

    void applyFade()
    {
        if (updating || page.comp == nullptr)
            return;

        const auto s = static_cast<CompFadeShape> (juce::jlimit (0, 2, shape.getSelectedIndex()));
        const auto ms = fadeLength.getValue();

        if (editSelected())
        {
            const auto samples = (juce::int64) std::llround (ms * page.comp->getCompSampleRate() / 1000.0);
            page.comp->setEditFade (page.selectedEdit, samples, s);
            page.reload();
        }
        else
        {
            page.comp->setDefaultCrossfade (ms, s);
        }

        repaint();
    }

    void nudge (double ms)
    {
        if (! editSelected())
            return;

        const auto delta = (juce::int64) std::llround (ms * page.comp->getCompSampleRate() / 1000.0);
        const auto target = page.edits[(size_t) page.selectedEdit].position + delta;

        if (page.comp->slideEdit (page.selectedEdit, delta))
        {
            page.reload();
            page.selectEditNear (target);
        }
    }

    void sourceDestEdit (CompEditMode mode)
    {
        if (page.comp != nullptr && page.comp->performSourceDestEdit (mode))
            page.reload();
    }

    void paintDiagram (juce::Graphics& g, juce::Rectangle<int> area, const CompEdit& edit)
    {
        paintCard (g, area.toFloat(), palette::raised, palette::line, radius::inner);
        auto r = area.reduced (12).toFloat();

        const auto from = colourForTake (edit.fromTake), to = colourForTake (edit.toTake);
        g.setFont (Typography::ui (11.0f, Weight::medium));
        auto labels = r.removeFromTop (14.0f);
        g.setColour (from);
        g.drawText (edit.fromLabel, labels, juce::Justification::centredLeft, true);
        g.setColour (to);
        g.drawText (edit.toLabel, labels, juce::Justification::centredRight, true);

        auto footer = r.removeFromBottom (14.0f);
        r.removeFromBottom (4.0f);
        r.removeFromTop (6.0f);

        // A fixed visual width for the fade, so the shape reads at any length
        const auto cx = r.getCentreX();
        const auto half = edit.fadeLength > 0 ? r.getWidth() * 0.3f : 0.0f;
        const auto top = r.getY(), bottom = r.getBottom();

        juce::Path out, in;
        out.startNewSubPath (r.getX(), top);
        in.startNewSubPath (r.getX(), bottom);

        for (int i = 0; i <= 48; ++i)
        {
            const auto x = (float) i / 48.0f;
            const auto px = cx - half + x * 2.0f * half;
            out.lineTo (px, bottom - fadeOutGain (edit.shape, x) * (bottom - top));
            in.lineTo (px, bottom - fadeInGain (edit.shape, x) * (bottom - top));
        }

        out.lineTo (r.getRight(), bottom);
        in.lineTo (r.getRight(), top);

        juce::Path centre, dashed;
        centre.startNewSubPath (cx, top - 4.0f);
        centre.lineTo (cx, bottom);
        const float dashes[] = { 3.0f, 4.0f };
        juce::PathStrokeType (1.0f).createDashedStroke (dashed, centre, dashes, 2);
        g.setColour (palette::lineStrong);
        g.fillPath (dashed);

        g.setColour (from);
        g.strokePath (out, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
        g.setColour (to);
        g.strokePath (in, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

        g.setColour (palette::textSubtle);
        g.setFont (Typography::numeric (11.0f));
        g.drawText (edit.fadeLength > 0 ? msText (edit.fadeLength, page.comp->getCompSampleRate()) + " crossfade" : juce::String ("Straight cut, no crossfade"),
                    footer, juce::Justification::centred, false);
    }

    void paintPoints (juce::Graphics& g, juce::Rectangle<int> area, double rate)
    {
        paintCard (g, area.toFloat(), palette::raised, palette::line, radius::inner);
        const auto sd = page.comp->getSourceDest();
        auto r = area.reduced (14, 10);

        auto line = [&] (const juce::String& label, const juce::String& value, const juce::String& hint, bool set, juce::Rectangle<int> row)
        {
            g.setColour (palette::textSubtle);
            g.setFont (Typography::capsLabel());
            g.drawText (label.toUpperCase(), row.removeFromTop (16), juce::Justification::centredLeft, false);
            g.setColour (set ? palette::text : palette::textSubtle);
            g.setFont (set ? Typography::numeric (13.0f) : Typography::ui (12.0f));
            g.drawFittedText (set ? value : hint, row, juce::Justification::topLeft, 2, 1.0f);
        };

        const auto half = r.getHeight() / 2;
        line ("Source",
              "Take " + juce::String (sd.sourceTake) + dot + timeText (sd.sourceIn, rate, 3) + " to " + timeText (sd.sourceOut, rate, 3),
              "Drag across a take", sd.hasSource(), r.removeFromTop (half));

        juce::String dest;
        if (sd.hasDestIn())
            dest = "In " + timeText (sd.destIn, rate, 3) + (sd.hasDestRange() ? dot + "Out " + timeText (sd.destOut, rate, 3) : juce::String());

        line ("Destination", dest, "Click the comp for an in point, or drag for a range", sd.hasDestIn(), r);
    }

    CompPage& page;
    juce::Slider fadeLength;
    SegmentedControl shape;
    juce::TextButton nudgeLeft { juce::String (juce::CharPointer_UTF8 ("Nudge \xe2\x88\x92" "1 ms")) }, nudgeRight { "Nudge +1 ms" };
    juce::TextButton listen { "Listen across this edit" };
    juce::TextButton overwrite { "Overwrite" }, insert { "Insert" }, replace { "Replace" }, clearPoints { "Clear points" };

    juce::String caps, title, bodyText;
    juce::Rectangle<int> capsArea, titleArea, body, diagram, pointsCard, lengthLabel, shapeLabel, sourceHelp, madeFrom;
    std::vector<std::pair<juce::Rectangle<int>, juce::int64>> segmentRows;
    juce::String lastSignature;
    int lastLayout = -1, lastTitleLines = 1;
    bool updating = false;
};

//==============================================================================
CompPage::CompPage (ShellModel& m)
    : model (m), comp (m.getComp())
{
    setOpaque (true);

    modeSwitch.setItems ({ "Swipe to comp", "Source to destination" });
    modeSwitch.setItemTooltip (0, "Drag across any take to use it in the comp");
    modeSwitch.setItemTooltip (1, "Classical 3- and 4-point editing: mark a source on a take and a destination on the comp");
    modeSwitch.onChange = [this] (int i) { setMode (i == 1 ? Mode::sourceDest : Mode::swipe); };
    addAndMakeVisible (modeSwitch);

    zoomOut.setTooltip ("Zoom out (Cmd + scroll)");
    zoomIn.setTooltip ("Zoom in (Cmd + scroll)");
    zoomFit.setTooltip ("Show the whole session");
    zoomOut.onClick = [this] { zoomBy (2.0, (viewStart + viewEnd) / 2); };
    zoomIn.onClick = [this] { zoomBy (0.5, (viewStart + viewEnd) / 2); };
    zoomFit.onClick = [this] { zoomToFit(); };

    for (auto* b : { &zoomOut, &zoomFit, &zoomIn })
    {
        setVariant (*b, ButtonVariant::secondary);
        addAndMakeVisible (b);
    }

    timeline = std::make_unique<Timeline> (*this);
    addAndMakeVisible (*timeline);
    inspector = std::make_unique<Inspector> (*this);
    addAndMakeVisible (*inspector);

    transport.onCommand = [this] (TransportCommand c) { model.perform (c); refresh(); };
    addAndMakeVisible (transport);

    if (comp != nullptr)
    {
        compLength = comp->getCompLength();
        viewEnd = compLength;
    }

    reload();
}

CompPage::~CompPage() = default;

void CompPage::visibilityChanged()
{
    if (isVisible())
    {
        startTimerHz (20);
        refresh();
    }
    else
    {
        stopTimer();

        // Leaving the page returns to the comp, so other pages play what they show.
        if (comp != nullptr && comp->getAuditionedTake() != 0)
            comp->auditionTake (0);
    }
}

std::vector<int> CompPage::visibleTakes() const
{
    std::vector<int> result;

    for (int i = 0; i < (int) takes.size(); ++i)
        if (fitting || (takes[(size_t) i].end > viewStart && takes[(size_t) i].start < viewEnd))
            result.push_back (i);

    return result;
}

void CompPage::reload()
{
    if (comp == nullptr)
        return;

    compVersion = comp->getCompVersion();
    takes.clear();

    for (int i = 0; i < comp->getNumCompTakes(); ++i)
        takes.push_back (comp->getCompTake (i));

    segments = comp->getCompSegments();
    edits = comp->getCompEdits();

    if (selectedEditPosition >= 0)
        selectEditNear (selectedEditPosition);
    else
        selectedEdit = -1;

    timeline->reload();
    inspector->update();
    repaint();
}

void CompPage::selectEdit (int index)
{
    selectedEdit = juce::isPositiveAndBelow (index, (int) edits.size()) ? index : -1;
    selectedEditPosition = selectedEdit >= 0 ? edits[(size_t) selectedEdit].position : -1;
    inspector->update();
    timeline->repaint();
}

void CompPage::selectEditNear (juce::int64 position)
{
    // Edits move a little when crossfades change; keep the selection on the same join.
    const auto tolerance = (juce::int64) ((comp != nullptr ? comp->getCompSampleRate() : 48000.0) * 0.25);
    int best = -1;
    juce::int64 bestDistance = tolerance + 1;

    for (int i = 0; i < (int) edits.size(); ++i)
    {
        const auto d = std::abs (edits[(size_t) i].position - position);
        if (d < bestDistance)
        {
            bestDistance = d;
            best = i;
        }
    }

    selectedEdit = best;
    selectedEditPosition = best >= 0 ? edits[(size_t) best].position : -1;
    inspector->update();
    timeline->repaint();
}

void CompPage::setMode (Mode m)
{
    mode = m;

    if (mode == Mode::sourceDest)
        selectEdit (-1);

    modeSwitch.setSelectedIndex (mode == Mode::sourceDest ? 1 : 0, juce::dontSendNotification);
    inspector->update();
    inspector->resized();
    timeline->repaint();
    repaint();
}

//==============================================================================
void CompPage::setVisibleRange (juce::int64 start, juce::int64 end)
{
    const auto rate = comp != nullptr ? comp->getCompSampleRate() : 48000.0;
    const auto limit = juce::jmax (compLength, (juce::int64) (rate * 10.0));
    auto span = juce::jlimit ((juce::int64) (rate * 0.05), limit, end - start);
    start = juce::jlimit ((juce::int64) 0, juce::jmax ((juce::int64) 0, limit - span), start);

    const auto wasFitting = fitting;
    fitting = start == 0 && span >= limit;

    if (start == viewStart && start + span == viewEnd && wasFitting == fitting)
        return;

    viewStart = start;
    viewEnd = start + span;
    timeline->setView (viewStart, viewEnd);

    if (timeline->isDragging())
        return;

    // Which takes are in view may have changed
    timeline->reload();
    repaint();
}

void CompPage::zoomBy (double factor, juce::int64 around)
{
    const auto span = (double) (viewEnd - viewStart);
    const auto newSpan = span * factor;
    const auto fraction = span > 0.0 ? (double) (around - viewStart) / span : 0.5;
    const auto start = (juce::int64) std::llround ((double) around - fraction * newSpan);
    setVisibleRange (start, start + (juce::int64) std::llround (newSpan));
}

void CompPage::zoomToFit()
{
    setVisibleRange (0, juce::jmax (compLength, (juce::int64) ((comp != nullptr ? comp->getCompSampleRate() : 48000.0) * 10.0)));
}

//==============================================================================
void CompPage::auditionRow (int row)
{
    if (comp == nullptr)
        return;

    if (row <= 0)
    {
        if (comp->getAuditionedTake() == 0)
            selectEdit (-1);   // a second press (or Escape) lets go of the selected edit

        comp->auditionTake (0);
    }
    else
    {
        const auto visible = visibleTakes();
        if (row > (int) visible.size())
            return;

        const auto take = takes[(size_t) visible[(size_t) row - 1]].take;

        if (comp->getAuditionedTake() == take)
        {
            comp->auditionTake (0);
        }
        else
        {
            comp->auditionTake (take);

            if (! model.getTransportState().playing)
                model.perform (TransportCommand::play);
        }
    }

    timeline->repaint();
    refresh();
}

bool CompPage::handlePlayStop()
{
    if (comp == nullptr || mode != Mode::swipe || ! juce::isPositiveAndBelow (selectedEdit, (int) edits.size()))
        return false;

    if (model.getTransportState().playing || model.getTransportState().recording)
        return false;

    listenAcross (edits[(size_t) selectedEdit].position);
    return true;
}

void CompPage::listenAcross (juce::int64 position)
{
    const auto roll = (juce::int64) (comp->getCompSampleRate() * listenSeconds);
    comp->auditionTake (0);
    listenReturnTo = juce::jmax ((juce::int64) 0, position - roll);
    listenStopAt = position + roll;
    model.setPlayheadPosition (listenReturnTo);
    model.perform (TransportCommand::play);
    refresh();
}

//==============================================================================
void CompPage::refresh()
{
    if (comp == nullptr)
        return;

    transportState = model.getTransportState();
    transport.setState (transportState);

    if (comp->getCompVersion() != compVersion)
        reload();

    if (const auto length = comp->getCompLength(); length != compLength)
    {
        compLength = length;

        if (fitting || viewStart >= compLength)
            zoomToFit();
    }

    // Take details (verdicts) can change on the Record page without changing the comp.
    for (size_t i = 0; i < takes.size(); ++i)
        if (const auto fresh = comp->getCompTake ((int) i); fresh.detail != takes[i].detail)
        {
            takes[i] = fresh;
            timeline->repaint();
        }

    const auto position = transportState.positionSamples;

    // Listening across an edit stops after the post-roll and returns for another listen.
    if (listenStopAt >= 0)
    {
        if (! transportState.playing)
        {
            listenStopAt = -1;
        }
        else if (position >= listenStopAt)
        {
            listenStopAt = -1;
            model.perform (TransportCommand::stop);
            model.setPlayheadPosition (listenReturnTo);
            transportState = model.getTransportState();
            transport.setState (transportState);
        }
    }

    // Follow the playhead a page at a time while playing.
    if (transportState.playing && ! fitting && ! timeline->isDragging()
         && (transportState.positionSamples > viewEnd || transportState.positionSamples < viewStart))
    {
        const auto span = viewEnd - viewStart;
        const auto start = transportState.positionSamples - span / 10;
        setVisibleRange (start, start + span);
    }

    timeline->setPlayhead (transportState.positionSamples);
    timeline->checkWaveforms();
    inspector->update();
}

//==============================================================================
void CompPage::paint (juce::Graphics& g)
{
    g.fillAll (palette::ground);

    if (comp == nullptr)
        return;

    // Title: the passage in view, or the span shown
    auto r = getLocalBounds().withTrimmedRight (metrics::inspectorWidth).reduced (20, 0).withTrimmedTop (20);
    auto titleRow = r.removeFromTop (52).withTrimmedRight (modeSwitch.getWidth() + 3 * 40 + 24);
    const auto rate = comp->getCompSampleRate();
    auto passage = comp->getPassageName ((viewStart + viewEnd) / 2);

    if (passage.isEmpty())
        passage = fitting ? juce::String ("The whole session") : timeText (viewStart, rate, 0) + " to " + timeText (viewEnd, rate, 0);

    const auto inView = visibleTakes().size();
    juce::String subtitle = inView == 0 ? juce::String ("No takes here")
                                        : juce::String ((int) inView) + (inView == 1 ? " take" : " takes") + (fitting ? juce::String() : juce::String (" here"));
    subtitle << dot << (mode == Mode::swipe ? "drag across any take to use it in the comp"
                                            : "mark a source on a take and a destination on the comp");

    g.setColour (palette::text);
    g.setFont (Typography::display (30.0f));
    g.drawText (passage, titleRow.removeFromTop (32), juce::Justification::centredLeft, true);
    g.setColour (palette::textSubtle);
    g.setFont (Typography::ui (13.0f));
    g.drawText (subtitle, titleRow, juce::Justification::centredLeft, true);

    // Key hints under the card
    auto hints = timeline->getBounds().withY (timeline->getBottom() + 10).withHeight (18);
    const std::vector<std::pair<juce::String, juce::String>> items = mode == Mode::swipe
        ? std::vector<std::pair<juce::String, juce::String>> {
              { "1 to 9", " hear that take at the playhead" },
              { "Drag across a take", " to use it" },
              { "Alt-drag an edit", " to slide it" },
              { "Space", " listen across the selected edit" } }
        : std::vector<std::pair<juce::String, juce::String>> {
              { "Drag across a take", " to mark the source" },
              { "Click or drag the comp", " to mark the destination" },
              { "1 to 9", " hear that take" } };

    g.setFont (Typography::ui (12.0f));
    for (const auto& [key, rest] : items)
    {
        const auto kw = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), key);
        const auto rw = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), rest);

        if (kw + rw > hints.getWidth())
            break;

        g.setColour (palette::text);
        g.drawText (key, hints.removeFromLeft (kw), juce::Justification::centredLeft, false);
        g.setColour (palette::textSubtle);
        g.drawText (rest, hints.removeFromLeft (rw), juce::Justification::centredLeft, false);
        hints.removeFromLeft (22);
    }
}

void CompPage::resized()
{
    auto r = getLocalBounds();
    inspector->setBounds (r.removeFromRight (metrics::inspectorWidth));
    r = r.reduced (20, 0).withTrimmedTop (20);

    auto titleRow = r.removeFromTop (52);
    modeSwitch.setBounds (titleRow.removeFromRight (modeSwitch.getIdealWidth()).withSizeKeepingCentre (modeSwitch.getIdealWidth(), 36));
    titleRow.removeFromRight (16);
    zoomIn.setBounds (titleRow.removeFromRight (40).withSizeKeepingCentre (40, 32));
    titleRow.removeFromRight (4);
    zoomFit.setBounds (titleRow.removeFromRight (48).withSizeKeepingCentre (48, 32));
    titleRow.removeFromRight (4);
    zoomOut.setBounds (titleRow.removeFromRight (40).withSizeKeepingCentre (40, 32));

    r.removeFromTop (14);
    transport.setBounds (r.removeFromBottom (metrics::transportHeight));
    r.removeFromBottom (12);
    r.removeFromBottom (28);   // key hints
    timeline->setBounds (r);
    timeline->setView (viewStart, viewEnd);
}

} // namespace fermata::ui
