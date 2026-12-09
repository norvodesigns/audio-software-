#include "EditPage.h"
#include "../Model/AudioMath.h"

#include <algorithm>

namespace fermata::ui
{

namespace
{
    constexpr int railWidth = 60;
    constexpr int overviewHeight = 36;
    constexpr int rulerHeight = 28;
    constexpr int scaleWidth = 56;
    constexpr int handleGrab = 7;
    constexpr int edgeGrab = 5;
    constexpr int snapPixels = 6;
    constexpr float waveShare = 0.34f;   // of the lanes, for the waveform; the spectrum has the rest

    const juce::String dot (juce::CharPointer_UTF8 (" \xc2\xb7 "));
    const juce::String minus (juce::CharPointer_UTF8 ("\xe2\x88\x92"));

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

    juce::String lengthText (juce::int64 samples, double rate)
    {
        const auto seconds = (double) samples / juce::jmax (1.0, rate);

        if (seconds < 1.0)
            return juce::String (juce::roundToInt (seconds * 1000.0)) + " ms";

        if (seconds < 60.0)
            return juce::String (seconds, seconds < 10.0 ? 2 : 1) + " s";

        return timeText (samples, rate, 1);
    }

    juce::String hzText (float hz)
    {
        if (hz >= 1000.0f)
            return juce::String (hz / 1000.0f, hz >= 10000.0f ? 0 : 1) + " kHz";

        return juce::String (juce::roundToInt (hz)) + " Hz";
    }

    juce::String dbText (float db, bool signedZero = false)
    {
        if (db <= -99.0f)
            return juce::String (juce::CharPointer_UTF8 ("\xe2\x88\x92\xe2\x88\x9e dB"));

        const auto rounded = std::round (db * 10.0f) / 10.0f;

        if (std::abs (rounded) < 0.05f)
            return signedZero ? "0.0 dB" : "0 dB";

        return (rounded > 0.0f ? "+" : minus) + juce::String (std::abs (rounded), 1) + " dB";
    }

    juce::String noiseName (NoiseKind k)
    {
        switch (k)
        {
            case NoiseKind::bowClick:   return "Bow click";
            case NoiseKind::pageTurn:   return "Page turn";
            case NoiseKind::chairCreak: return "Chair creak";
            case NoiseKind::breath:     return "Breath";
            case NoiseKind::cough:      return "Cough";
            case NoiseKind::rumble:     return "Rumble";
            case NoiseKind::other:      break;
        }

        return "Noise";
    }

    juce::Colour noiseColour (NoiseKind k)
    {
        switch (k)
        {
            case NoiseKind::bowClick:   return palette::noiseClick;
            case NoiseKind::pageTurn:
            case NoiseKind::chairCreak: return palette::noiseMechanical;
            case NoiseKind::breath:
            case NoiseKind::cough:
            case NoiseKind::rumble:
            case NoiseKind::other:      break;
        }

        return palette::noiseRoom;
    }

    float fadeShapeGain (EditFadeShape shape, float x)
    {
        x = juce::jlimit (0.0f, 1.0f, x);

        switch (shape)
        {
            case EditFadeShape::linear:  return x;
            case EditFadeShape::natural: return (std::pow (1000.0f, x) - 1.0f) / 999.0f;
            case EditFadeShape::smooth:  break;
        }

        return 0.5f - 0.5f * std::cos (x * juce::MathConstants<float>::pi);
    }

    void fillRoundedPill (juce::Graphics& g, juce::Rectangle<float> r, juce::Colour fill, juce::Colour edge)
    {
        g.setColour (fill);
        g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
        g.setColour (edge);
        g.drawRoundedRectangle (r.reduced (0.5f), r.getHeight() * 0.5f, 1.0f);
    }
}

//==============================================================================
/** The tools, as in the design: a column of icon buttons left of the lanes. */
class EditPage::ToolRail : public juce::Component
{
public:
    explicit ToolRail (EditPage& p) : page (p) {}

    struct Item { Tool tool; juce::String label; juce::String key; const icons::Icon* icon; };

    void setItems (std::vector<Item> newItems)
    {
        items = std::move (newItems);
        buttons.clear();

        for (const auto& item : items)
        {
            auto* b = buttons.add (new ToolButton (item));
            b->onClick = [this, t = item.tool] { page.setTool (t); };
            addAndMakeVisible (b);
        }

        update();
        resized();
    }

    void update()
    {
        for (int i = 0; i < buttons.size(); ++i)
            buttons[i]->setToggleState (items[(size_t) i].tool == page.tool, juce::dontSendNotification);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (palette::chrome);
        g.setColour (palette::hairline);
        g.fillRect (getLocalBounds().removeFromRight (1));
    }

    void resized() override
    {
        auto r = getLocalBounds().withTrimmedTop (16);

        for (auto* b : buttons)
        {
            b->setBounds (r.removeFromTop (40).withSizeKeepingCentre (40, 40));
            r.removeFromTop (6);
        }
    }

private:
    class ToolButton : public juce::Button
    {
    public:
        explicit ToolButton (const Item& i) : juce::Button (i.label), icon (*i.icon)
        {
            setTooltip (i.label + " (" + i.key + ")");
            setTitle (i.label);
            setWantsKeyboardFocus (false);
        }

        void paintButton (juce::Graphics& g, bool highlighted, bool down) override
        {
            const auto r = getLocalBounds().toFloat().reduced (0.5f);
            const auto on = getToggleState();

            if (on || highlighted)
            {
                g.setColour (on ? palette::brassWash : palette::raised);
                g.fillRoundedRectangle (r, radius::inner);
                g.setColour (on ? palette::brassBorder : palette::line);
                g.drawRoundedRectangle (r, radius::inner, 1.0f);
            }

            const auto colour = on ? palette::brass : (highlighted || down ? palette::text : palette::textMuted);
            icons::draw (g, icon, r.withSizeKeepingCentre (18.0f, 18.0f), colour, 1.7f);
        }

    private:
        const icons::Icon& icon;
    };

    EditPage& page;
    std::vector<Item> items;
    juce::OwnedArray<ToolButton> buttons;
};

//==============================================================================
/** The whole comp in a strip, with the part in view boxed; click or drag to move the view. */
class EditPage::Overview : public juce::Component,
                           public juce::SettableTooltipClient
{
public:
    explicit Overview (EditPage& p) : page (p)
    {
        setTooltip ("The whole comp: click or drag to move the view");
        setMouseCursor (juce::MouseCursor::PointingHandCursor);
    }

    void paint (juce::Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        g.setColour (palette::panel);
        g.fillRoundedRectangle (r, radius::control);

        if (page.edit != nullptr && page.editLength > 0)
        {
            rebuildIfNeeded();
            g.setColour (palette::wavePeak.withAlpha (0.35f));
            g.fillPath (path);

            // The selection, then the view
            if (page.hasSelection())
            {
                const auto x0 = xFor (page.selStart), x1 = juce::jmax (x0 + 1.5f, xFor (page.selEnd));
                g.setColour (palette::brass.withAlpha (0.55f));
                g.fillRect (juce::Rectangle<float> (x0, 3.0f, x1 - x0, r.getHeight() - 6.0f));
            }

            const auto x0 = xFor (page.viewStart), x1 = xFor (page.viewEnd);
            auto box = juce::Rectangle<float> (x0, 2.0f, juce::jmax (6.0f, x1 - x0), r.getHeight() - 4.0f);
            g.setColour (palette::brass.withAlpha (0.12f));
            g.fillRoundedRectangle (box, 4.0f);
            g.setColour (palette::brass);
            g.drawRoundedRectangle (box.reduced (0.75f), 4.0f, 1.5f);

            juce::int64 heardEnd = 0;
            for (const auto& p : page.pieces)
                heardEnd = juce::jmax (heardEnd, p.end);

            const auto total = timeText (heardEnd, page.edit->getEditSampleRate(), 0) + " total";
            g.setFont (Typography::numeric (11.0f));
            const auto w = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), total) + 12;
            auto label = getLocalBounds().removeFromRight (w + 8).withSizeKeepingCentre (w, 18);
            g.setColour (palette::panel.withAlpha (0.85f));
            g.fillRoundedRectangle (label.toFloat(), 4.0f);
            g.setColour (palette::textSubtle);
            g.drawText (total, label, juce::Justification::centred, false);
        }

        g.setColour (palette::hairline);
        g.drawRoundedRectangle (r.reduced (0.5f), radius::control, 1.0f);
    }

    void mouseDown (const juce::MouseEvent& e) override { centreAt ((float) e.x); }
    void mouseDrag (const juce::MouseEvent& e) override { centreAt ((float) e.x); }

private:
    float xFor (juce::int64 t) const
    {
        return (float) ((double) t / (double) juce::jmax<juce::int64> (1, page.editLength) * getWidth());
    }

    void centreAt (float x)
    {
        if (page.editLength <= 0)
            return;

        const auto span = page.viewEnd - page.viewStart;
        const auto centre = (juce::int64) ((double) x / juce::jmax (1, getWidth()) * (double) page.editLength);
        page.setVisibleRange (centre - span / 2, centre - span / 2 + span);
    }

    void rebuildIfNeeded()
    {
        const auto* source = page.edit->getEditWaveform();
        const auto version = source != nullptr ? source->getVersion() : 0u;

        if (source == builtFrom && version == builtVersion && getWidth() == builtWidth && page.editLength == builtLength)
            return;

        builtFrom = source;
        builtVersion = version;
        builtWidth = getWidth();
        builtLength = page.editLength;
        path.clear();

        if (source == nullptr || getWidth() <= 0)
            return;

        const auto n = getWidth();
        std::vector<WaveformSource::Bin> bins;
        source->getBins (0, 0, n, (double) page.editLength / n, bins);

        const auto mid = (float) getHeight() * 0.5f, half = (float) getHeight() * 0.5f - 3.0f;
        path.startNewSubPath (0.0f, mid);

        for (int i = 0; i < n; ++i)
            path.lineTo ((float) i, mid - juce::jlimit (0.0f, 1.0f, bins[(size_t) i].max) * half);

        for (int i = n; --i >= 0;)
            path.lineTo ((float) i, mid - juce::jlimit (-1.0f, 0.0f, bins[(size_t) i].min) * half);

        path.closeSubPath();
    }

    EditPage& page;
    juce::Path path;
    const WaveformSource* builtFrom = nullptr;
    juce::uint32 builtVersion = 0;
    int builtWidth = 0;
    juce::int64 builtLength = 0;
};

//==============================================================================
/** Heal, Reduce and A/B for a box on the spectrum (a found noise, or one drawn). */
class EditPage::RepairPopover : public juce::Component
{
public:
    explicit RepairPopover (EditPage& p) : page (p)
    {
        setVariant (heal, ButtonVariant::primary);
        heal.setTooltip ("Fills the box from the audio around it, keeping the room tone");
        heal.onClick = [this] { apply (0.0f); };
        reduce.setTooltip ("Lowers everything inside the box by 18 dB");
        reduce.onClick = [this] { apply (18.0f); };
        compare.setTooltip ("Compare with the original: plays the audio without any repairs while on");
        compare.setClickingTogglesState (true);
        compare.onClick = [this] { if (page.repair != nullptr) page.repair->setCompareOriginal (compare.getToggleState()); };
        setVariant (keep, ButtonVariant::quiet);
        keep.setColour (juce::TextButton::textColourOffId, palette::brass);
        keep.setTooltip ("Marks this sound as part of the performance, so it leaves the list");
        keep.onClick = [this]
        {
            if (page.repair != nullptr && page.selectedNoise >= 0)
            {
                page.repair->keepNoise (page.selectedNoise, keepMarks);

                if (keepMarks)
                    page.selectNoise (-1);
                else
                    page.refresh();
            }
        };

        for (auto* b : { &heal, &reduce, &compare, &keep })
        {
            b->setWantsKeyboardFocus (false);
            addAndMakeVisible (b);
        }
    }

    void update()
    {
        const NoiseEvent* noise = nullptr;
        for (const auto& n : page.noises)
            if (n.id == page.selectedNoise)
                noise = &n;

        title = noise != nullptr ? noiseName (noise->kind) : juce::String ("Selection");
        status = noise != nullptr ? (noise->state == NoiseState::healed ? juce::String ("Healed")
                                     : noise->state == NoiseState::kept ? juce::String ("Kept") : juce::String ("Detected"))
                                  : juce::String();
        dotColour = noise != nullptr ? noiseColour (noise->kind) : palette::brass;

        const auto rate = page.edit != nullptr ? page.edit->getEditSampleRate() : 48000.0;
        detail = timeText (page.selStart, rate, 3) + " to " + timeText (page.selEnd, rate, 3) + dot
               + hzText (page.boxLowHz) + " to " + hzText (page.boxHighHz);

        // A healed noise offers to take the repair back; a kept one, to look at it again.
        healed = noise != nullptr && noise->state == NoiseState::healed;
        keepMarks = noise == nullptr || noise->state == NoiseState::review;
        heal.setButtonText (healed ? "Remove repair" : "Heal");
        heal.setTooltip (healed ? "Takes the repair back, so this sound is heard as recorded"
                                : "Fills the box from the audio around it, keeping the room tone");
        setVariant (heal, healed ? ButtonVariant::secondary : ButtonVariant::primary);
        reduce.setVisible (! healed);
        keep.setButtonText (keepMarks ? "Keep as played" : "Review again");
        keep.setVisible (noise != nullptr && ! healed);
        resized();
        compare.setToggleState (page.repair != nullptr && page.repair->isComparingOriginal(), juce::dontSendNotification);
        repaint();
    }

    int getIdealHeight() const { return keep.isVisible() ? 140 : 112; }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();

        // Shadow, then the card
        for (int i = 6; i > 0; --i)
        {
            g.setColour (juce::Colours::black.withAlpha (0.05f));
            g.fillRoundedRectangle (r.reduced (6.0f - (float) i).translated (0.0f, (float) i), 12.0f);
        }

        r = r.reduced (6.0f);
        g.setColour (palette::popover);
        g.fillRoundedRectangle (r, 12.0f);
        g.setColour (palette::lineStrong);
        g.drawRoundedRectangle (r.reduced (0.5f), 12.0f, 1.0f);

        auto content = getLocalBounds().reduced (6 + 14);
        auto top = content.removeFromTop (18);
        g.setColour (dotColour);
        g.fillEllipse (top.removeFromLeft (8).withSizeKeepingCentre (8, 8).toFloat());
        top.removeFromLeft (8);
        g.setFont (Typography::ui (13.0f, Weight::medium));
        g.setColour (palette::text);
        g.drawText (title, top, juce::Justification::centredLeft, true);
        g.setFont (Typography::ui (12.0f));
        g.setColour (palette::textSubtle);
        g.drawText (status, top, juce::Justification::centredRight, true);

        content.removeFromTop (6);
        g.setFont (Typography::numeric (12.0f));
        g.setColour (palette::textMuted);
        g.drawText (detail, content.removeFromTop (16), juce::Justification::centredLeft, true);
    }

    void resized() override
    {
        auto content = getLocalBounds().reduced (6 + 14);
        content.removeFromTop (18 + 6 + 16 + 10);
        auto row = content.removeFromTop (32);
        compare.setBounds (row.removeFromRight (44));
        row.removeFromRight (6);
        if (reduce.isVisible())
        {
            const auto w = (row.getWidth() - 6) / 2;
            heal.setBounds (row.removeFromLeft (w));
            row.removeFromLeft (6);
            reduce.setBounds (row);
        }
        else
        {
            heal.setBounds (row);
        }
        content.removeFromTop (4);
        keep.setBounds (content.removeFromTop (24).withWidth (130));
    }

private:
    void apply (float reduceDb)
    {
        if (page.repair == nullptr || ! page.hasSelection())
            return;

        if (page.selectedNoise >= 0 && healed)
            page.repair->unhealNoise (page.selectedNoise);
        else if (page.selectedNoise >= 0 && reduceDb <= 0.0f)
            page.repair->healNoises ({ page.selectedNoise });
        else
            page.repair->repairRegion (page.selStart, page.selEnd, page.boxLowHz, page.boxHighHz, reduceDb);

        page.refresh();
    }

    EditPage& page;
    juce::TextButton heal { "Heal" }, reduce { "Reduce 18 dB" }, compare { "A/B" }, keep { "Keep as played" };
    juce::String title, status, detail;
    juce::Colour dotColour { palette::brass };
    bool healed = false, keepMarks = true;
};

//==============================================================================
/** The card: ruler, waveform over spectrum, and all the mouse work. */
class EditPage::Card : public juce::Component
{
public:
    explicit Card (EditPage& p) : page (p), popover (p)
    {
        setOpaque (false);
        waveform.setStyle (WaveformView::Style::standard());
        addAndMakeVisible (waveform);
        addAndMakeVisible (spectrum);
        addChildComponent (popover);
    }

    SpectrogramView& getSpectrum() noexcept   { return spectrum; }
    RepairPopover& getPopover() noexcept      { return popover; }

    void setView()
    {
        waveform.setVisibleRange (page.viewStart, page.viewEnd);
        spectrum.setVisibleRange (page.viewStart, page.viewEnd);
        placePopover();
        repaint();
    }

    void reload()
    {
        waveform.setSource (page.edit != nullptr ? page.edit->getEditWaveform() : nullptr);
        waveform.repaint();
        spectrum.setAudio (page.edit != nullptr ? page.edit->getHeardAudio() : nullptr);
        repaint();
    }

    void setPlayhead (juce::int64 t)
    {
        if (t == playhead)
            return;

        const auto oldX = xForTime (playhead), newX = xForTime (t);
        playhead = t;
        repaint (juce::Rectangle<float> (juce::jmin (oldX, newX) - 8.0f, 0.0f, std::abs (newX - oldX) + 16.0f, (float) getHeight()).toNearestInt());
    }

    void placePopover()
    {
        const auto show = page.boxSelection && page.hasSelection() && page.repair != nullptr && ! dragging;
        popover.setVisible (show);

        if (! show)
            return;

        popover.update();
        const auto lane = getSpectrumBounds();
        const auto right = xForTime (page.selEnd);
        const auto top = juce::jmax ((float) lane.getY() + 8.0f, yForHz (page.boxHighHz));
        const int w = 280 + 12, h = popover.getIdealHeight();
        auto x = juce::roundToInt (right) + 12;

        if (x + w > lane.getRight())
            x = juce::roundToInt (xForTime (page.selStart)) - 12 - w;

        popover.setBounds (juce::jlimit (lane.getX(), juce::jmax (lane.getX(), lane.getRight() - w), x),
                           juce::jlimit (lane.getY(), juce::jmax (lane.getY(), lane.getBottom() - h), juce::roundToInt (top) - 6),
                           w, h);
    }

    //==============================================================================
    juce::Rectangle<int> getLanesBounds() const    { return getLocalBounds().reduced (1).withTrimmedTop (rulerHeight).withTrimmedLeft (scaleWidth); }
    juce::Rectangle<int> getRulerBounds() const    { return getLocalBounds().reduced (1).withHeight (rulerHeight).withTrimmedLeft (scaleWidth); }

    juce::Rectangle<int> getWaveBounds() const
    {
        auto lanes = getLanesBounds();
        return lanes.removeFromTop (juce::roundToInt ((float) lanes.getHeight() * waveShare));
    }

    juce::Rectangle<int> getSpectrumBounds() const
    {
        auto lanes = getLanesBounds();
        lanes.removeFromTop (juce::roundToInt ((float) lanes.getHeight() * waveShare) + 1);
        return lanes;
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
        const auto span = (double) (page.viewEnd - page.viewStart);
        return page.viewStart + (juce::int64) std::llround ((double) (x - (float) lanes.getX()) / juce::jmax (1, lanes.getWidth()) * span);
    }

    float yForHz (float hz) const
    {
        const auto lane = getSpectrumBounds();
        return (float) lane.getY() + SpectrogramView::hzToY (hz, (float) lane.getHeight());
    }

    float hzForY (float y) const
    {
        const auto lane = getSpectrumBounds();
        return SpectrogramView::yToHz (y - (float) lane.getY(), (float) lane.getHeight());
    }

    void resized() override
    {
        waveform.setBounds (getWaveBounds().reduced (0, 8));
        spectrum.setBounds (getSpectrumBounds());
        placePopover();
    }

    //==============================================================================
    void paint (juce::Graphics& g) override
    {
        const auto r = getLocalBounds().toFloat();
        g.setColour (palette::panel);
        g.fillRoundedRectangle (r, radius::card);

        paintRuler (g);

        // Scale columns
        const auto wave = getWaveBounds();
        const auto spec = getSpectrumBounds();
        g.setColour (palette::hairline);
        g.fillRect (scaleWidth, rulerHeight + 1, 1, getHeight() - rulerHeight - 2);
        g.fillRect (1, rulerHeight, getWidth() - 2, 1);
        g.setColour (palette::line);
        g.fillRect (1, wave.getBottom(), getWidth() - 2, 1);

        g.setFont (Typography::numeric (11.0f));
        g.setColour (palette::textSubtle);
        const auto inner = wave.reduced (0, 8);
        const auto mid = (float) inner.getCentreY(), half = (float) inner.getHeight() * 0.5f;
        auto label = [&] (const juce::String& text, float y)
        {
            g.drawText (text, juce::Rectangle<float> (0.0f, y - 7.0f, (float) scaleWidth - 8.0f, 14.0f), juce::Justification::centredRight, false);
        };

        label ("0", (float) inner.getY() + 6.0f);
        label (minus + "6", mid - half * 0.5f);
        label (juce::String (juce::CharPointer_UTF8 ("\xe2\x88\x92\xe2\x88\x9e")), mid);
        label (minus + "6", mid + half * 0.5f);
        label ("0", (float) inner.getBottom() - 6.0f);

        for (auto [hz, text] : { std::pair<float, const char*> { 100.0f, "100" }, { 200.0f, "200" }, { 500.0f, "500" },
                                 { 1000.0f, "1k" }, { 2000.0f, "2k" }, { 5000.0f, "5k" }, { 10000.0f, "10k" } })
        {
            const auto y = yForHz (hz);
            if (y > (float) spec.getY() + 6.0f && y < (float) spec.getBottom() - 6.0f)
                label (text, y);
        }
    }

    void paintOverChildren (juce::Graphics& g) override
    {
        const auto wave = getWaveBounds();
        const auto spec = getSpectrumBounds();
        const auto lanes = getLanesBounds();
        const auto rate = page.edit != nullptr ? page.edit->getEditSampleRate() : 48000.0;

        g.saveState();
        g.reduceClipRegion (lanes);

        // The popover is a child, so everything drawn here would land on top of it.
        if (popover.isVisible())
            g.excludeClipRegion (popover.getBounds().reduced (4));

        if (page.pieces.empty())
            paintEmpty (g, lanes);

        paintNoises (g, spec);
        paintPieces (g, wave, rate);
        paintSelection (g, wave, spec);

        // The split tool's line, and the range being zoomed to
        if (page.tool == Tool::split && hoverX >= (float) lanes.getX())
        {
            g.setColour (palette::brass);
            g.fillRect (juce::Rectangle<float> (hoverX - 0.5f, (float) lanes.getY(), 1.0f, (float) lanes.getHeight()));
        }

        if (zoomDrag.getLength() > 0)
        {
            const auto x0 = xForTime (zoomDrag.getStart()), x1 = xForTime (zoomDrag.getEnd());
            g.setColour (palette::text.withAlpha (0.08f));
            g.fillRect (juce::Rectangle<float> (x0, (float) lanes.getY(), x1 - x0, (float) lanes.getHeight()));
            g.setColour (palette::textMuted);
            g.drawRect (juce::Rectangle<float> (x0, (float) lanes.getY(), x1 - x0, (float) lanes.getHeight()), 1.0f);
        }

        g.restoreState();

        // Playhead, from the ruler down (under the popover)
        if (playhead >= page.viewStart && playhead <= page.viewEnd)
        {
            juce::Graphics::ScopedSaveState state (g);

            if (popover.isVisible())
                g.excludeClipRegion (popover.getBounds().reduced (4));

            const auto x = xForTime (playhead);
            g.setColour (palette::text.withAlpha (0.9f));
            g.fillRect (juce::Rectangle<float> (x - 1.0f, (float) rulerHeight, 2.0f, (float) getHeight() - rulerHeight - 1.0f));
            juce::Path tri;
            tri.addTriangle (x - 5.0f, (float) rulerHeight - 7.0f, x + 5.0f, (float) rulerHeight - 7.0f, x, (float) rulerHeight);
            g.fillPath (tri);
        }

        g.setColour (palette::hairline);
        g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), radius::card, 1.0f);
    }

    //==============================================================================
    void mouseMove (const juce::MouseEvent& e) override
    {
        hoverX = page.tool == Tool::split && getLanesBounds().contains (e.getPosition()) ? (float) e.x : -1.0f;

        if (page.tool == Tool::split)
            repaint();

        setMouseCursor (cursorFor (e));
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        if (hoverX >= 0.0f)
        {
            hoverX = -1.0f;
            repaint();
        }
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (page.edit == nullptr)
            return;

        page.grabKeyboardFocus();
        dragging = true;
        drag = {};
        drag.downTime = timeForX ((float) e.x);
        const auto pos = e.getPosition();

        if (getRulerBounds().contains (pos))
        {
            drag.kind = DragKind::scrub;
            seek (drag.downTime);
            return;
        }

        if (! getLanesBounds().contains (pos))
        {
            drag.kind = DragKind::none;
            return;
        }

        switch (page.tool)
        {
            case Tool::split:
                drag.kind = DragKind::none;
                if (page.edit->splitAt (snapTime (drag.downTime, (float) e.x)))
                    page.refresh();
                return;

            case Tool::zoom:
                drag.kind = DragKind::zoom;
                return;

            case Tool::box:
                if (getSpectrumBounds().contains (pos))
                {
                    if (const auto id = noiseAt (pos); id >= 0)
                    {
                        page.selectNoise (id);
                        drag.kind = DragKind::none;
                        return;
                    }

                    drag.kind = DragKind::box;
                    drag.anchorHz = hzForY ((float) e.y);
                    return;
                }
                break;

            case Tool::select:
                break;
        }

        // Fade handles at the edges of the audio
        if (const auto h = handleAt (pos); h.piece >= 0)
        {
            drag.kind = DragKind::fade;
            drag.piece = h.piece;
            drag.fadeIn = h.fadeIn;
            page.model.beginGesture (h.fadeIn ? "Fade in" : "Fade out");
            return;
        }

        // A found noise on the spectrum
        if (page.repair != nullptr && getSpectrumBounds().contains (pos))
            if (const auto id = noiseAt (pos); id >= 0)
            {
                page.selectNoise (id);
                drag.kind = DragKind::none;
                return;
            }

        // The selection's edges
        if (page.hasSelection() && ! page.boxSelection)
        {
            if (std::abs ((float) e.x - xForTime (page.selStart)) <= edgeGrab)
            {
                drag.kind = DragKind::edge;
                drag.anchor = page.selEnd;
                return;
            }

            if (std::abs ((float) e.x - xForTime (page.selEnd)) <= edgeGrab)
            {
                drag.kind = DragKind::edge;
                drag.anchor = page.selStart;
                return;
            }
        }

        drag.kind = DragKind::range;
        drag.anchor = e.mods.isShiftDown() && page.hasSelection()
                          ? (std::abs (drag.downTime - page.selStart) > std::abs (drag.downTime - page.selEnd) ? page.selStart : page.selEnd)
                          : snapTime (drag.downTime, (float) e.x);

        if (e.mods.isShiftDown() && page.hasSelection())
            extendTo (snapTime (drag.downTime, (float) e.x));
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (page.edit == nullptr)
            return;

        const auto t = juce::jlimit<juce::int64> (0, juce::jmax<juce::int64> (0, page.editLength), timeForX ((float) e.x));
        drag.moved = drag.moved || e.getDistanceFromDragStart() > 3;

        switch (drag.kind)
        {
            case DragKind::scrub:
                seek (t);
                break;

            case DragKind::range:
            case DragKind::edge:
                if (drag.moved || drag.kind == DragKind::edge)
                    extendTo (snapTime (t, (float) e.x));
                break;

            case DragKind::box:
                if (drag.moved)
                {
                    const auto hz = hzForY ((float) juce::jlimit (getSpectrumBounds().getY(), getSpectrumBounds().getBottom(), e.y));
                    page.setBoxSelection (juce::jmin (drag.downTime, t), juce::jmax (drag.downTime, t),
                                          juce::jmin (drag.anchorHz, hz), juce::jmax (drag.anchorHz, hz));
                }
                break;

            case DragKind::zoom:
                zoomDrag = { juce::jmin (drag.downTime, t), juce::jmax (drag.downTime, t) };
                repaint();
                break;

            case DragKind::fade:
            {
                if (! juce::isPositiveAndBelow (drag.piece, (int) page.pieces.size()))
                    break;

                const auto& p = page.pieces[(size_t) drag.piece];
                const auto length = drag.fadeIn ? t - p.start : p.end - t;
                page.edit->setPieceFade (drag.piece, drag.fadeIn, juce::jmax<juce::int64> (0, length));
                page.refresh();
                break;
            }

            case DragKind::none:
                break;
        }
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        dragging = false;

        switch (drag.kind)
        {
            case DragKind::range:
                if (! drag.moved && ! e.mods.isShiftDown())
                {
                    page.clearSelection();
                    seek (drag.downTime);
                }
                break;

            case DragKind::box:
                if (! drag.moved)
                {
                    page.clearSelection();
                    seek (drag.downTime);
                }
                break;

            case DragKind::zoom:
                if (zoomDrag.getLength() > 0 && drag.moved)
                    page.setVisibleRange (zoomDrag.getStart(), zoomDrag.getEnd());
                else
                    page.zoomBy (e.mods.isAltDown() ? 2.0 : 0.5, drag.downTime);

                zoomDrag = {};
                break;

            case DragKind::fade:
                page.model.endGesture();
                break;

            case DragKind::scrub:
            case DragKind::edge:
            case DragKind::none:
                break;
        }

        drag.kind = DragKind::none;
        placePopover();
        repaint();
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (page.tool != Tool::select || ! getLanesBounds().contains (e.getPosition()))
            return;

        // The piece under the pointer, between its edits
        const auto t = timeForX ((float) e.x);
        for (const auto& p : page.pieces)
            if (p.start <= t && t < p.end)
            {
                page.setSelection (p.start, p.end);
                return;
            }
    }

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        if (e.mods.isCommandDown() || e.mods.isCtrlDown())
        {
            page.zoomBy (std::exp (-wheel.deltaY * 2.5), timeForX ((float) e.x));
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

private:
    enum class DragKind { none, scrub, range, edge, box, zoom, fade };

    struct Drag
    {
        DragKind kind = DragKind::none;
        juce::int64 downTime = 0, anchor = 0;
        float anchorHz = 0.0f;
        int piece = -1;
        bool fadeIn = true, moved = false;
    };

    struct Handle { int piece = -1; bool fadeIn = true; };

    void seek (juce::int64 t)
    {
        page.model.setPlayheadPosition (juce::jmax<juce::int64> (0, t));
        setPlayhead (juce::jmax<juce::int64> (0, t));
    }

    void extendTo (juce::int64 t)
    {
        page.setSelection (juce::jmin (drag.anchor, t), juce::jmax (drag.anchor, t));
    }

    /** Snaps to the edges of pieces and the playhead when within a few pixels. */
    juce::int64 snapTime (juce::int64 t, float x) const
    {
        auto best = t;
        auto bestDistance = (float) snapPixels + 1.0f;

        auto consider = [&] (juce::int64 candidate)
        {
            const auto d = std::abs (xForTime (candidate) - x);
            if (d < bestDistance)
            {
                bestDistance = d;
                best = candidate;
            }
        };

        for (const auto& p : page.pieces)
        {
            consider (p.start);
            consider (p.end);
        }

        consider (playhead);
        return best;
    }

    /** The positions of a piece's fade handles: where its fades into and out of silence end. */
    juce::Point<float> handlePosition (const EditPiece& p, bool in) const
    {
        const auto wave = getWaveBounds();
        const auto x = in ? xForTime (p.start + p.fadeIn) : xForTime (p.end - p.fadeOut);
        return { x, (float) wave.getY() + 6.0f };
    }

    bool showsHandles (const EditPiece& p) const
    {
        return xForTime (p.end) - xForTime (p.start) >= 28.0f;
    }

    Handle handleAt (juce::Point<int> pos) const
    {
        for (int i = 0; i < (int) page.pieces.size(); ++i)
        {
            const auto& p = page.pieces[(size_t) i];
            if (! showsHandles (p))
                continue;

            for (auto in : { true, false })
            {
                if (in ? p.joinedBefore : p.joinedAfter)
                    continue;

                if (handlePosition (p, in).getDistanceFrom (pos.toFloat()) <= (float) handleGrab)
                    return { i, in };
            }
        }

        return {};
    }

    juce::Rectangle<float> noiseBox (const NoiseEvent& n) const
    {
        const auto x0 = xForTime (n.start), x1 = juce::jmax (x0 + 4.0f, xForTime (n.end));
        const auto y0 = yForHz (n.highHz), y1 = juce::jmax (y0 + 4.0f, yForHz (n.lowHz));
        return { x0 - 2.0f, y0, x1 - x0 + 4.0f, y1 - y0 };
    }

    int noiseAt (juce::Point<int> pos) const
    {
        for (const auto& n : page.noises)
            if (noiseBox (n).expanded (3.0f).contains (pos.toFloat()))
                return n.id;

        return -1;
    }

    juce::MouseCursor cursorFor (const juce::MouseEvent& e) const
    {
        const auto pos = e.getPosition();

        if (! getLanesBounds().contains (pos))
            return getRulerBounds().contains (pos) ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor;

        switch (page.tool)
        {
            case Tool::split: return juce::MouseCursor::IBeamCursor;
            case Tool::zoom:  return juce::MouseCursor::CrosshairCursor;
            case Tool::box:   return getSpectrumBounds().contains (pos) ? juce::MouseCursor::CrosshairCursor : juce::MouseCursor::IBeamCursor;
            case Tool::select: break;
        }

        if (handleAt (pos).piece >= 0)
            return juce::MouseCursor::LeftRightResizeCursor;

        if (page.hasSelection() && ! page.boxSelection
             && (std::abs ((float) e.x - xForTime (page.selStart)) <= edgeGrab || std::abs ((float) e.x - xForTime (page.selEnd)) <= edgeGrab))
            return juce::MouseCursor::LeftRightResizeCursor;

        if (page.repair != nullptr && getSpectrumBounds().contains (pos) && noiseAt (pos) >= 0)
            return juce::MouseCursor::PointingHandCursor;

        return juce::MouseCursor::IBeamCursor;
    }

    //==============================================================================
    void paintRuler (juce::Graphics& g)
    {
        const auto ruler = getRulerBounds();
        const auto rate = page.edit != nullptr ? page.edit->getEditSampleRate() : 48000.0;
        const auto span = (double) (page.viewEnd - page.viewStart) / rate;

        if (span <= 0.0 || ruler.getWidth() <= 0)
            return;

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
            g.setColour (palette::tick);
            g.fillRect (x, ruler.getY() + 7, 1, 14);
            g.setColour (palette::textSubtle);
            g.drawText (timeText ((juce::int64) std::llround (t * rate), rate, decimals), x + 4, ruler.getY() + 7, 70, 14,
                        juce::Justification::centredLeft, false);
        }

        g.restoreState();
    }

    void paintEmpty (juce::Graphics& g, juce::Rectangle<int> lanes)
    {
        auto r = lanes.withSizeKeepingCentre (juce::jmin (lanes.getWidth() - 40, 460), 80);
        g.setColour (palette::text);
        g.setFont (Typography::display (26.0f));
        g.drawText ("Nothing to edit yet", r.removeFromTop (34), juce::Justification::centred, true);
        g.setColour (palette::textSubtle);
        g.setFont (Typography::ui (13.0f));
        g.drawFittedText ("Record or import audio and it appears here as you hear it, ready to trim, fade and repair.",
                          r, juce::Justification::centredTop, 2);
    }

    void paintPieces (juce::Graphics& g, juce::Rectangle<int> wave, double rate)
    {
        const auto top = (float) wave.getY(), bottom = (float) wave.getBottom();
        const auto inner = wave.reduced (0, 8).toFloat();

        for (size_t i = 0; i < page.pieces.size(); ++i)
        {
            const auto& p = page.pieces[i];
            const auto x0 = xForTime (p.start), x1 = xForTime (p.end);

            if (x1 < (float) wave.getX() || x0 > (float) wave.getRight())
                continue;

            // Joins: a quiet line where one piece hands over to the next
            if (p.joinedAfter)
            {
                g.setColour (palette::lineStrong);
                g.fillRect (juce::Rectangle<float> (x1 - 0.5f, top, 1.0f, bottom - top));
                juce::Path notch;
                notch.addTriangle (x1 - 4.0f, top, x1 + 4.0f, top, x1, top + 5.0f);
                g.fillPath (notch);
            }

            // Fades into and out of silence: the faded part dimmed, the curve in brass
            for (auto in : { true, false })
            {
                const auto length = in ? p.fadeIn : p.fadeOut;
                if (length <= 0 || (in ? p.joinedBefore : p.joinedAfter))
                    continue;

                const auto a = in ? x0 : xForTime (p.end - length);
                const auto b = in ? xForTime (p.start + length) : x1;
                const auto shape = in ? p.fadeInShape : p.fadeOutShape;
                juce::Path curve, shade;
                const int steps = juce::jlimit (8, 64, juce::roundToInt (b - a));

                for (int k = 0; k <= steps; ++k)
                {
                    const auto x = a + (b - a) * (float) k / (float) steps;
                    const auto frac = (float) k / (float) steps;
                    const auto gain = fadeShapeGain (shape, in ? frac : 1.0f - frac);
                    const auto y = inner.getBottom() - gain * inner.getHeight();

                    if (k == 0) curve.startNewSubPath (x, y); else curve.lineTo (x, y);
                }

                shade = curve;
                shade.lineTo (b, top);
                shade.lineTo (a, top);
                shade.closeSubPath();
                g.setColour (palette::panel.withAlpha (0.6f));
                g.fillPath (shade);
                g.setColour (palette::brass.withAlpha (0.9f));
                g.strokePath (curve, juce::PathStrokeType (1.5f));
            }

            if (showsHandles (p))
                for (auto in : { true, false })
                {
                    if (in ? p.joinedBefore : p.joinedAfter)
                        continue;

                    const auto c = handlePosition (p, in);
                    auto box = juce::Rectangle<float> (8.0f, 8.0f).withCentre (c);
                    g.setColour (palette::brass);
                    g.fillRoundedRectangle (box, 2.0f);
                    g.setColour (palette::brassInk);
                    g.drawRoundedRectangle (box, 2.0f, 1.0f);
                }

            // Gain other than 0 dB, in a small pill at the start of the piece
            if (std::abs (p.gainDb) >= 0.05f && x1 - x0 > 70.0f)
            {
                const auto text = dbText (p.gainDb);
                g.setFont (Typography::numeric (11.0f, Weight::medium));
                const auto w = (float) juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), text) + 14.0f;
                auto pill = juce::Rectangle<float> (juce::jmax (x0, (float) wave.getX()) + 8.0f, bottom - 26.0f, w, 18.0f);
                fillRoundedPill (g, pill, palette::chrome.withAlpha (0.9f), palette::brassBorder);
                g.setColour (palette::brass);
                g.drawText (text, pill, juce::Justification::centred, false);
            }

            juce::ignoreUnused (rate);
        }
    }

    void paintSelection (juce::Graphics& g, juce::Rectangle<int> wave, juce::Rectangle<int> spec)
    {
        if (! page.hasSelection())
            return;

        const auto x0 = xForTime (page.selStart), x1 = juce::jmax (x0 + 1.0f, xForTime (page.selEnd));

        if (page.boxSelection)
        {
            // The box on the spectrum; its time range, faintly, on the waveform
            g.setColour (palette::selectionWash);
            g.fillRect (juce::Rectangle<float> (x0, (float) wave.getY(), x1 - x0, (float) wave.getHeight()));

            const auto y0 = yForHz (page.boxHighHz), y1 = yForHz (page.boxLowHz);
            const auto box = juce::Rectangle<float> (x0, y0, x1 - x0, juce::jmax (2.0f, y1 - y0));
            g.setColour (palette::brass.withAlpha (0.06f));
            g.fillRoundedRectangle (box, 6.0f);

            juce::Path outline, dashed;
            outline.addRoundedRectangle (box.reduced (0.75f), 6.0f);
            const float dashes[] = { 5.0f, 4.0f };
            juce::PathStrokeType (1.5f).createDashedStroke (dashed, outline, dashes, 2);
            g.setColour (palette::brass);
            g.fillPath (dashed);
            juce::ignoreUnused (spec);
            return;
        }

        const auto area = juce::Rectangle<float> (x0, (float) wave.getY(), x1 - x0, (float) (spec.getBottom() - wave.getY()));
        g.setColour (palette::selectionWash);
        g.fillRect (area);
        g.setColour (palette::brass);
        g.fillRect (juce::Rectangle<float> (x0 - 0.5f, area.getY(), 1.0f, area.getHeight()));
        g.fillRect (juce::Rectangle<float> (x1 - 0.5f, area.getY(), 1.0f, area.getHeight()));
    }

    void paintNoises (juce::Graphics& g, juce::Rectangle<int> spec)
    {
        if (page.repair == nullptr)
            return;

        for (const auto& n : page.noises)
        {
            if (n.id == page.selectedNoise && page.boxSelection)
                continue;   // drawn as the selection

            const auto box = noiseBox (n);
            if (! box.intersects (spec.toFloat()))
                continue;

            const auto colour = noiseColour (n.kind);
            const auto alpha = n.state == NoiseState::review ? 0.85f : 0.3f;

            juce::Path outline, dashed;
            outline.addRoundedRectangle (box, 4.0f);
            const float dashes[] = { 3.0f, 3.0f };
            juce::PathStrokeType (1.2f).createDashedStroke (dashed, outline, dashes, 2);
            g.setColour (colour.withAlpha (alpha));
            g.fillPath (dashed);

            if (n.state == NoiseState::healed)
            {
                g.setColour (palette::signalText.withAlpha (0.7f));
                icons::draw (g, icons::check(), juce::Rectangle<float> (12.0f, 12.0f).withCentre ({ box.getCentreX(), box.getY() - 9.0f }),
                             palette::signalText, 1.6f);
            }
        }
    }

    EditPage& page;
    WaveformView waveform;
    SpectrogramView spectrum;
    RepairPopover popover;

    juce::int64 playhead = -1;
    Drag drag;
    bool dragging = false;
    float hoverX = -1.0f;
    juce::Range<juce::int64> zoomDrag;
};

//==============================================================================
/** Found noises (with repair), what can be done to the selection, and the edit history. */
class EditPage::Inspector : public juce::Component
{
public:
    explicit Inspector (EditPage& p) : page (p)
    {
        for (auto* b : { &fadeInButton, &fadeOutButton, &silenceButton, &deleteButton })
        {
            setVariant (*b, ButtonVariant::secondary);
            b->setWantsKeyboardFocus (false);
            addChildComponent (b);
        }

        fadeInButton.setTooltip ("The audio starts at the selection and fades in across it");
        fadeOutButton.setTooltip ("The audio fades out across the selection and ends there");
        silenceButton.setTooltip ("Leaves silence in the selection, with short fades so nothing clicks");
        deleteButton.setTooltip ("Removes the selection and closes the gap with a crossfade (Delete)");
        fadeInButton.onClick = [this] { page.fadeInSelection(); };
        fadeOutButton.onClick = [this] { page.fadeOutSelection(); };
        silenceButton.onClick = [this] { page.silenceSelection(); };
        deleteButton.onClick = [this] { page.deleteSelection(); };

        for (auto* b : { &gainDown, &gainUp })
        {
            setVariant (*b, ButtonVariant::secondary);
            b->setWantsKeyboardFocus (false);
            addChildComponent (b);
        }

        gainDown.setTooltip ("Lowers the selection by 0.5 dB");
        gainUp.setTooltip ("Raises the selection by 0.5 dB");
        gainDown.onClick = [this] { page.nudgeSelectionGain (-0.5f); };
        gainUp.onClick = [this] { page.nudgeSelectionGain (0.5f); };

        shape.setItems ({ "Smooth", "Natural", "Linear" });
        shape.setItemTooltip (0, "S-shaped: starts and ends gently");
        shape.setItemTooltip (1, "Even in loudness, like a room dying away; best for the end of a piece");
        shape.setItemTooltip (2, "A straight line in level");
        shape.onChange = [this] (int i) { if (page.edit != nullptr) page.edit->setEditFadeShape (static_cast<EditFadeShape> (i)); };
        addChildComponent (shape);

        strength.setSliderStyle (juce::Slider::LinearHorizontal);
        strength.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        strength.setRange (0.0, 100.0, 1.0);
        strength.setTitle ("Repair strength");
        strength.setColour (juce::Slider::thumbColourId, palette::brass);
        strength.setColour (juce::Slider::trackColourId, palette::brass);
        strength.setColour (juce::Slider::backgroundColourId, palette::control);
        strength.onValueChange = [this] { applyRepairDefaults(); };
        addChildComponent (strength);

        roomTone.setButtonText ("Keep the room tone underneath");
        roomTone.setColour (juce::ToggleButton::tickColourId, palette::brass);
        roomTone.setColour (juce::ToggleButton::textColourId, palette::textMuted);
        roomTone.onClick = [this] { applyRepairDefaults(); };
        addChildComponent (roomTone);

        setVariant (healAll, ButtonVariant::quiet);
        healAll.setColour (juce::TextButton::textColourOffId, palette::brass);
        healAll.onClick = [this]
        {
            std::vector<int> ids;
            for (const auto& n : page.noises)
                if (n.state == NoiseState::review)
                    ids.push_back (n.id);

            if (page.repair != nullptr && ! ids.empty())
                page.repair->healNoises (ids);
        };
        addChildComponent (healAll);

        // Background noise reduction
        noiseOn.setButtonText ("Reduce hiss and room noise");
        noiseOn.setColour (juce::ToggleButton::tickColourId, palette::brass);
        noiseOn.setColour (juce::ToggleButton::textColourId, palette::text);
        noiseOn.setTooltip ("Lowers the steady noise under the whole recording (hiss, air conditioning, the room's hum) on every take");
        noiseOn.onClick = [this] { applyNoise(); };
        addChildComponent (noiseOn);

        for (auto* sl : { &noiseAmount, &noiseSensitivity })
        {
            sl->setSliderStyle (juce::Slider::LinearHorizontal);
            sl->setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
            sl->setColour (juce::Slider::thumbColourId, palette::brass);
            sl->setColour (juce::Slider::trackColourId, palette::brass);
            sl->setColour (juce::Slider::backgroundColourId, palette::control);
            sl->onDragStart = [this] { page.model.beginGesture ("Noise Reduction"); };
            sl->onDragEnd = [this] { page.model.endGesture(); };
            sl->onValueChange = [this] { if (! updatingNoise) applyNoise(); };
            addChildComponent (sl);
        }

        noiseAmount.setRange (0.0, 40.0, 1.0);
        noiseAmount.setTitle ("Reduce noise by");
        noiseSensitivity.setRange (0.0, 100.0, 1.0);
        noiseSensitivity.setTitle ("Noise sensitivity");

        for (auto* b : { &learnNoise, &forgetNoise })
        {
            setVariant (*b, ButtonVariant::secondary);
            b->setWantsKeyboardFocus (false);
            addChildComponent (b);
        }

        learnNoise.onClick = [this]
        {
            if (page.repair == nullptr || ! page.hasSelection())
                return;

            const auto result = page.repair->learnNoiseProfile (page.selStart, page.selEnd);
            noiseError = result.failed() ? result.getErrorMessage() : juce::String();
            page.refresh();
        };

        forgetNoise.setTooltip ("Goes back to the room tone Fermata found in the quiet moments of the comp");
        forgetNoise.onClick = [this]
        {
            if (page.repair != nullptr)
                page.repair->forgetNoiseProfile();
            noiseError.clear();
            page.refresh();
        };
    }

    void update()
    {
        const auto rate = page.edit != nullptr ? page.edit->getEditSampleRate() : 48000.0;
        const auto hasRepair = page.repair != nullptr;
        const auto hasSel = page.hasSelection() && ! page.boxSelection;

        // Repair
        int toReview = 0;
        for (const auto& n : page.noises)
            if (n.state == NoiseState::review)
                ++toReview;

        juce::String newRepairTitle;
        if (hasRepair)
        {
            const auto status = page.repair->getRepairStatus();
            newRepairTitle = status.analysing ? juce::String ("Listening for noises")
                           : toReview == 0 ? (page.noises.empty() ? juce::String ("No noises found") : juce::String ("All noises reviewed"))
                           : juce::String (toReview) + (toReview == 1 ? " noise to review" : " noises to review");
            repairDetail = status.analysing ? juce::String (juce::roundToInt (status.progress * 100.0)) + "% of the comp so far"
                         : status.rendering ? juce::String ("Rendering repairs")
                         : juce::String();

            if (! strength.isMouseButtonDown())
                strength.setValue (std::round (page.repair->getRepairStrength() * 100.0f), juce::dontSendNotification);
            roomTone.setToggleState (page.repair->getKeepRoomTone(), juce::dontSendNotification);
            healAll.setButtonText ("Heal all " + juce::String (toReview));

            noise = page.repair->getNoiseReduction();
            updatingNoise = true;
            noiseOn.setToggleState (noise.enabled, juce::dontSendNotification);
            if (! noiseAmount.isMouseButtonDown())
                noiseAmount.setValue (std::round (noise.reduceDb), juce::dontSendNotification);
            if (! noiseSensitivity.isMouseButtonDown())
                noiseSensitivity.setValue (std::round (noise.sensitivity * 100.0f), juce::dontSendNotification);
            updatingNoise = false;

            // Learning needs a pause with only room noise in it: a selection of at least 50 ms.
            const auto selectionLongEnough = page.hasSelection() && std::abs (page.selEnd - page.selStart) >= (juce::int64) (0.05 * rate);
            learnNoise.setEnabled (selectionLongEnough);
            learnNoise.setTooltip (selectionLongEnough ? "Background noise reduction removes the noise heard here: select a pause with only room noise in it"
                                                       : "Select at least 50 ms of a pause with only room noise in it");

            if (! page.hasSelection() || page.selStart != noiseErrorStart || page.boxSelection)
                noiseError.clear();
            noiseErrorStart = page.hasSelection() ? page.selStart : -1;

            noiseSource = noise.learned ? juce::String ("Learnt from a pause you selected.")
                                        : juce::String ("From the room tone found in the comp. To use a pause instead, select it and choose Learn noise.");
        }

        // Selection
        juce::String newSelTitle;
        if (hasSel)
        {
            newSelTitle = lengthText (page.selEnd - page.selStart, rate);
            selDetail = timeText (page.selStart, rate, 3) + " to " + timeText (page.selEnd, rate, 3);
            selLevels = "Peak " + dbText (page.selectionPeakDb) + "FS" + dot + "RMS " + dbText (page.selectionRmsDb) + "FS";
            const auto g = page.edit != nullptr ? page.edit->getRangeGain (page.selStart, page.selEnd) : std::optional<float> {};
            const auto inGap = std::none_of (page.pieces.begin(), page.pieces.end(), [&] (const EditPiece& p)
                                             { return p.end > page.selStart && p.start < page.selEnd; });
            gainValue = g.has_value() ? dbText (*g, true) : juce::String (inGap ? "Silent" : "Mixed");
            shape.setSelectedIndex (page.edit != nullptr ? (int) page.edit->getEditFadeShape() : 0, juce::dontSendNotification);
        }

        const auto shapeKey = juce::String ((int) hasRepair) + juce::String ((int) hasSel) + juce::String (toReview)
                            + "/" + juce::String (page.selectedNoise)
                            + juce::String ((int) page.noises.size()) + juce::String ((int) page.history.size())
                            + juce::String ((int) repairDetail.isNotEmpty())
                            + "/" + juce::String ((int) noise.enabled) + juce::String ((int) noise.learned);

        repairTitle = newRepairTitle;
        selTitle = newSelTitle;

        if (shapeKey != layoutKey)
        {
            layoutKey = shapeKey;
            resized();
        }

        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (palette::chrome);
        g.setColour (palette::hairline);
        g.fillRect (getLocalBounds().removeFromLeft (1));

        const auto rate = page.edit != nullptr ? page.edit->getEditSampleRate() : 48000.0;

        if (! repairArea.isEmpty())
        {
            auto r = repairArea;
            drawCapsLabel (g, "FOUND IN THE COMP", r.removeFromTop (14));
            r.removeFromTop (4);
            g.setColour (palette::text);
            g.setFont (Typography::display (30.0f));
            g.drawText (repairTitle, r.removeFromTop (34), juce::Justification::centredLeft, true);

            if (repairDetail.isNotEmpty())
            {
                g.setColour (palette::textSubtle);
                g.setFont (Typography::ui (12.0f));
                g.drawText (repairDetail, r.removeFromTop (18), juce::Justification::centredLeft, true);
            }

            noiseRows.clear();
            r.removeFromTop (8);

            for (auto index : shownNoises)
            {
                if (r.getHeight() < 36 || ! juce::isPositiveAndBelow (index, (int) page.noises.size()))
                    break;

                const auto& n = page.noises[(size_t) index];

                auto row = r.removeFromTop (36);
                noiseRows.push_back ({ row, n.id });

                if (n.id == page.selectedNoise)
                {
                    g.setColour (palette::control);
                    g.fillRoundedRectangle (row.toFloat().expanded (10.0f, 0.0f).withTrimmedLeft (0.0f), radius::control);
                }

                auto inner = row;
                g.setColour (noiseColour (n.kind));
                g.fillEllipse (inner.removeFromLeft (8).withSizeKeepingCentre (8, 8).toFloat());
                inner.removeFromLeft (10);

                const auto state = n.state == NoiseState::healed ? juce::String ("Healed")
                                 : n.state == NoiseState::kept ? juce::String ("Kept") : juce::String ("Review");
                const auto stateColour = n.state == NoiseState::healed ? palette::signalText
                                       : n.state == NoiseState::kept ? palette::textSubtle : palette::brass;
                g.setFont (Typography::ui (12.0f));
                g.setColour (stateColour);
                g.drawText (state, inner.removeFromRight (58), juce::Justification::centredRight, false);
                g.setFont (Typography::numeric (13.0f));
                g.setColour (palette::textMuted);
                g.drawText (timeText (n.start, rate, 1), inner.removeFromRight (64), juce::Justification::centredRight, false);
                g.setFont (Typography::ui (13.0f));
                g.setColour (palette::text);
                g.drawText (noiseName (n.kind), inner, juce::Justification::centredLeft, true);
            }

            auto label = strengthLabelArea;
            g.setFont (Typography::ui (13.0f));
            g.setColour (palette::textMuted);
            g.drawText ("Repair strength", label, juce::Justification::centredLeft, false);
            g.setFont (Typography::numeric (13.0f));
            g.setColour (palette::text);
            g.drawText (juce::String (juce::roundToInt (strength.getValue())) + "%", label, juce::Justification::centredRight, false);
        }

        if (! noiseArea.isEmpty())
        {
            drawCapsLabel (g, "BACKGROUND NOISE", noiseArea.withHeight (14));

            if (noise.enabled && noiseCompact)
            {
                g.setFont (Typography::numeric (13.0f));
                g.setColour (palette::text);
                g.drawText (juce::String (juce::roundToInt (noise.reduceDb)) + " dB", noiseValueArea, juce::Justification::centredRight, false);
            }
            else if (noise.enabled)
            {
                const std::pair<juce::Rectangle<int>, juce::String> rows[] = {
                    { amountLabelArea, "Reduce by" },
                    { sensitivityLabelArea, "Sensitivity" } };
                const juce::String values[] = { juce::String (juce::roundToInt (noiseAmount.getValue())) + " dB",
                                                juce::String (juce::roundToInt (noiseSensitivity.getValue())) + "%" };

                for (int i = 0; i < 2; ++i)
                {
                    g.setFont (Typography::ui (13.0f));
                    g.setColour (palette::textMuted);
                    g.drawText (rows[i].second, rows[i].first, juce::Justification::centredLeft, false);
                    g.setFont (Typography::numeric (13.0f));
                    g.setColour (palette::text);
                    g.drawText (values[i], rows[i].first, juce::Justification::centredRight, false);
                }

                g.setFont (Typography::ui (12.0f));
                g.setColour (palette::textSubtle);
                g.drawFittedText (noiseSource, noiseSourceArea, juce::Justification::topLeft, 2, 1.0f);
            }
        }

        if (! selectionArea.isEmpty())
        {
            auto r = selectionArea;
            drawCapsLabel (g, "SELECTION", r.removeFromTop (14));
            r.removeFromTop (4);
            g.setColour (palette::text);
            g.setFont (Typography::display (30.0f));
            g.drawText (selTitle, r.removeFromTop (34), juce::Justification::centredLeft, true);
            g.setColour (palette::textMuted);
            g.setFont (Typography::numeric (12.0f));
            g.drawText (selDetail, r.removeFromTop (18), juce::Justification::centredLeft, true);
            g.setColour (noiseError.isNotEmpty() ? palette::sharp : palette::textSubtle);
            g.drawText (noiseError.isNotEmpty() ? noiseError : selLevels, r.removeFromTop (18), juce::Justification::centredLeft, true);

            // Gain row: label, value between the buttons
            g.setFont (Typography::ui (13.0f));
            g.setColour (palette::textMuted);
            g.drawText ("Gain", gainLabelArea, juce::Justification::centredLeft, false);
            g.setFont (Typography::numeric (13.0f, Weight::medium));
            g.setColour (palette::text);
            g.drawText (gainValue, gainValueArea, juce::Justification::centred, false);

            g.setFont (Typography::ui (13.0f));
            g.setColour (palette::textMuted);
            g.drawText ("Fade shape", shapeLabelArea, juce::Justification::centredLeft, false);
        }
        else if (! hintArea.isEmpty())
        {
            auto r = hintArea;
            drawCapsLabel (g, "EDIT", r.removeFromTop (14));
            r.removeFromTop (4);
            g.setColour (palette::text);
            g.setFont (Typography::display (30.0f));
            g.drawText ("Select a range", r.removeFromTop (34), juce::Justification::centredLeft, true);
            g.setColour (palette::textSubtle);
            g.setFont (Typography::ui (13.0f));
            g.drawFittedText ("Drag across the audio, or double-click a piece. Fades, gain, silence and delete apply to every track, "
                              "and every step can be taken back below.", r.removeFromTop (60), juce::Justification::topLeft, 4);
        }

        // History
        historyRows.clear();
        if (! historyArea.isEmpty())
        {
            auto r = historyArea;
            drawCapsLabel (g, juce::String ("EDIT HISTORY") + dot + "NOTHING IS DESTRUCTIVE", r.removeFromTop (14));
            r.removeFromTop (6);

            if (page.history.empty())
            {
                g.setColour (palette::textSubtle);
                g.setFont (Typography::ui (13.0f));
                g.drawText ("No edits yet", r.removeFromTop (34), juce::Justification::centredLeft, false);
            }

            for (int i = 0; i < (int) page.history.size(); ++i)
            {
                if (r.getHeight() < 34)
                    break;

                const auto& h = page.history[(size_t) i];
                auto row = r.removeFromTop (34);
                historyRows.push_back ({ row, i });

                const auto latest = ! h.undone && (i == 0 || page.history[(size_t) (i - 1)].undone);
                g.setColour (palette::control);
                g.fillRect (row.removeFromBottom (1));

                if (latest)
                {
                    g.setColour (palette::brass);
                    g.fillRect (row.withWidth (2).reduced (0, 9).translated (-10, 0));
                }

                g.setFont (Typography::numeric (13.0f));
                g.setColour (h.undone ? palette::textSubtle.withAlpha (0.6f) : palette::textSubtle);
                g.drawText (h.where, row.removeFromRight (64), juce::Justification::centredRight, false);
                g.setFont (Typography::ui (13.0f));
                g.setColour (h.undone ? palette::textSubtle.withAlpha (0.7f) : palette::text);
                g.drawText (h.what, row, juce::Justification::centredLeft, true);
            }
        }
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (20).withTrimmedLeft (1);
        const auto hasRepair = page.repair != nullptr;
        const auto hasSel = page.hasSelection() && ! page.boxSelection;

        repairArea = {};
        selectionArea = {};
        hintArea = {};
        historyArea = {};

        // Repair: title, rows, strength, room tone; then background noise
        strength.setVisible (hasRepair);
        roomTone.setVisible (hasRepair);
        healAll.setVisible (false);
        noiseArea = {};
        noiseOn.setVisible (hasRepair);

        // Background noise: its sliders when there's room, else one line (the selection's
        // actions and a few steps of history come first).
        const auto selectionHeight = hasSel ? 14 + 4 + 34 + 18 + 18 + 12 + 34 + 8 + 34 + (hasRepair ? 8 + 34 : 0) + 12 + 32 + 10 + 30 + 22 : 0;
        const auto repairFixed = 14 + 4 + 34 + (repairDetail.isNotEmpty() ? 18 : 0) + 8 + 26 + 10 + 20 + 4 + 22 + 6 + 26 + 18;
        const auto compactNoise = 14 + 6 + 26 + 18;
        const auto fullNoise = ! noise.enabled ? compactNoise
                                               : 14 + 6 + 26 + 8 + (20 + 4 + 22 + 8) * 2 + 34 + (noise.learned ? 6 + 30 : 0) + 18;
        noiseCompact = r.getHeight() - repairFixed - fullNoise - selectionHeight - (14 + 6 + 2 * 34) < 0;
        const auto noiseHeight = ! hasRepair ? 0 : noiseCompact ? compactNoise : fullNoise;

        for (auto* c : std::initializer_list<juce::Component*> { &noiseAmount, &noiseSensitivity })
            c->setVisible (hasRepair && noise.enabled && ! noiseCompact);
        forgetNoise.setVisible (hasRepair && noise.enabled && noise.learned && ! noiseCompact);
        learnNoise.setVisible (hasRepair && hasSel);

        if (hasRepair)
        {
            // As many noises as leave room for the selection and a few steps of history; when
            // they don't all fit, the ones still to review (and the one open) come first.
            const auto room = (r.getHeight() - repairFixed - noiseHeight - selectionHeight - (14 + 6 + 3 * 34)) / 36;
            const auto rows = juce::jlimit (0, juce::jmin (6, (int) page.noises.size()), room);

            shownNoises.clear();
            for (int pass = 0; pass < 2; ++pass)
                for (int i = 0; i < (int) page.noises.size() && (int) shownNoises.size() < rows; ++i)
                {
                    const auto& n = page.noises[(size_t) i];
                    const auto first = n.state == NoiseState::review || n.id == page.selectedNoise;
                    if (first == (pass == 0))
                        shownNoises.push_back (i);
                }

            std::sort (shownNoises.begin(), shownNoises.end());

            const auto height = 14 + 4 + 34 + (repairDetail.isNotEmpty() ? 18 : 0) + 8 + rows * 36;
            repairArea = r.removeFromTop (height);

            int toReview = 0;
            for (const auto& n : page.noises)
                toReview += n.state == NoiseState::review ? 1 : 0;

            if (toReview > 1)
            {
                healAll.setVisible (true);
                const auto w = juce::GlyphArrangement::getStringWidthInt (Typography::ui (13.0f), healAll.getButtonText()) + 16;
                healAll.setBounds (r.removeFromTop (26).withWidth (w).translated (-8, 0));
            }

            r.removeFromTop (10);
            strengthLabelArea = r.removeFromTop (20);
            r.removeFromTop (4);
            strength.setBounds (r.removeFromTop (22).expanded (6, 0));
            r.removeFromTop (6);
            roomTone.setBounds (r.removeFromTop (26).expanded (4, 0).translated (-4, 0));
            r.removeFromTop (18);

            noiseArea = r.removeFromTop (noiseHeight);
            auto n = noiseArea;
            n.removeFromTop (14 + 6);
            auto toggleRow = n.removeFromTop (26);
            noiseValueArea = noise.enabled && noiseCompact ? toggleRow.removeFromRight (60) : juce::Rectangle<int>();
            noiseOn.setBounds (toggleRow.expanded (4, 0).translated (-4, 0));

            if (noise.enabled && ! noiseCompact)
            {
                n.removeFromTop (8);
                amountLabelArea = n.removeFromTop (20);
                n.removeFromTop (4);
                noiseAmount.setBounds (n.removeFromTop (22).expanded (6, 0));
                n.removeFromTop (8);
                sensitivityLabelArea = n.removeFromTop (20);
                n.removeFromTop (4);
                noiseSensitivity.setBounds (n.removeFromTop (22).expanded (6, 0));
                n.removeFromTop (8);
                noiseSourceArea = n.removeFromTop (34);

                if (noise.learned)
                {
                    n.removeFromTop (6);
                    forgetNoise.setBounds (n.removeFromTop (30));
                }
            }
        }

        // Selection: what it is, then what can be done to it
        for (auto* c : std::initializer_list<juce::Component*> { &fadeInButton, &fadeOutButton, &silenceButton, &deleteButton,
                                                                 &gainDown, &gainUp, &shape })
            c->setVisible (hasSel);

        if (hasSel)
        {
            selectionArea = r.removeFromTop (selectionHeight - 22);
            auto s = selectionArea;
            s.removeFromTop (14 + 4 + 34 + 18 + 18 + 12);

            auto row = s.removeFromTop (34);
            const auto half = (row.getWidth() - 8) / 2;
            fadeInButton.setBounds (row.removeFromLeft (half));
            fadeOutButton.setBounds (row.removeFromRight (half));
            s.removeFromTop (8);
            row = s.removeFromTop (34);
            silenceButton.setBounds (row.removeFromLeft (half));
            deleteButton.setBounds (row.removeFromRight (half));

            if (hasRepair)
            {
                s.removeFromTop (8);
                learnNoise.setBounds (s.removeFromTop (34));
            }

            s.removeFromTop (12);

            row = s.removeFromTop (32);
            gainLabelArea = row.removeFromLeft (80);
            gainUp.setBounds (row.removeFromRight (36));
            gainValueArea = row.removeFromRight (84);
            gainDown.setBounds (row.removeFromRight (36));
            s.removeFromTop (10);

            row = s.removeFromTop (30);
            shapeLabelArea = row.removeFromLeft (80);
            shape.setBounds (row.removeFromRight (juce::jmin (row.getWidth(), shape.getIdealWidth())));
            r.removeFromTop (22);
        }
        else if (! hasRepair || r.getHeight() > 360)
        {
            hintArea = r.removeFromTop (14 + 4 + 34 + 60);
            r.removeFromTop (16);
        }

        historyArea = r;
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        for (const auto& [row, id] : noiseRows)
            if (row.contains (e.getPosition()))
            {
                page.selectNoise (id);
                return;
            }

        for (const auto& [row, index] : historyRows)
            if (row.contains (e.getPosition()))
            {
                if (page.edit != nullptr)
                    page.edit->goToHistoryEntry (index);

                page.refresh();
                return;
            }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        auto over = false;
        for (const auto& [row, id] : noiseRows)
            over = over || row.contains (e.getPosition());
        for (const auto& [row, index] : historyRows)
            over = over || row.contains (e.getPosition());

        setMouseCursor (over ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    }

private:
    void applyNoise()
    {
        if (page.repair == nullptr)
            return;

        auto n = page.repair->getNoiseReduction();
        n.enabled = noiseOn.getToggleState();
        n.reduceDb = (float) noiseAmount.getValue();
        n.sensitivity = (float) noiseSensitivity.getValue() / 100.0f;
        page.repair->setNoiseReduction (n);
        noiseError.clear();
        page.refresh();
    }

    void applyRepairDefaults()
    {
        if (page.repair != nullptr)
            page.repair->setRepairDefaults ((float) strength.getValue() / 100.0f, roomTone.getToggleState());

        repaint (strengthLabelArea);
    }

    EditPage& page;
    juce::TextButton fadeInButton { "Fade in" }, fadeOutButton { "Fade out" }, silenceButton { "Silence" }, deleteButton { "Delete" };
    juce::TextButton gainDown { minus }, gainUp { "+" };
    SegmentedControl shape;
    juce::Slider strength;
    juce::ToggleButton roomTone;
    juce::TextButton healAll { "Heal all" };

    juce::ToggleButton noiseOn;
    juce::Slider noiseAmount, noiseSensitivity;
    juce::TextButton learnNoise { "Learn noise from selection" }, forgetNoise { "Use room tone" };
    RepairModel::NoiseReduction noise;
    bool updatingNoise = false;
    juce::String noiseSource, noiseError;
    juce::int64 noiseErrorStart = -1;
    juce::Rectangle<int> noiseArea, amountLabelArea, sensitivityLabelArea, noiseSourceArea, noiseValueArea;
    bool noiseCompact = false;

    juce::String repairTitle, repairDetail, selTitle, selDetail, selLevels, gainValue, layoutKey;
    juce::Rectangle<int> repairArea, selectionArea, hintArea, historyArea;
    juce::Rectangle<int> strengthLabelArea, gainLabelArea, gainValueArea, shapeLabelArea;
    std::vector<std::pair<juce::Rectangle<int>, int>> noiseRows, historyRows;
    std::vector<int> shownNoises;   // indices into the page's noises
};

//==============================================================================
EditPage::EditPage (ShellModel& m)
    : model (m), edit (m.getEditModel())
{
    setOpaque (true);
    setWantsKeyboardFocus (true);
    repair = edit != nullptr ? edit->getRepair() : nullptr;

    rail = std::make_unique<ToolRail> (*this);
    std::vector<ToolRail::Item> tools { { Tool::select, "Select time", "T", &icons::selectTime() } };
    if (repair != nullptr)
        tools.push_back ({ Tool::box, "Select time and frequency", "B", &icons::boxSelect() });
    tools.push_back ({ Tool::split, "Split", "S", &icons::split() });
    tools.push_back ({ Tool::zoom, "Zoom", "Z", &icons::zoom() });
    rail->setItems (std::move (tools));
    addAndMakeVisible (*rail);

    overview = std::make_unique<Overview> (*this);
    addAndMakeVisible (*overview);
    card = std::make_unique<Card> (*this);
    addAndMakeVisible (*card);
    inspector = std::make_unique<Inspector> (*this);
    addAndMakeVisible (*inspector);

    transport.onCommand = [this] (TransportCommand c) { model.perform (c); refresh(); };
    addAndMakeVisible (transport);

    if (edit != nullptr)
    {
        editLength = edit->getEditLength();
        viewEnd = editLength;
    }

    reload();
}

EditPage::~EditPage() = default;

SpectrogramView& EditPage::getSpectrogram() noexcept
{
    return card->getSpectrum();
}

void EditPage::visibilityChanged()
{
    if (isVisible())
    {
        startTimerHz (20);
        refresh();
    }
    else
    {
        stopTimer();
        playStopAt = -1;

        if (repair != nullptr && repair->isComparingOriginal())
            repair->setCompareOriginal (false);   // other pages play the repaired audio
    }
}

void EditPage::reload()
{
    if (edit == nullptr)
        return;

    editVersion = edit->getEditVersion();
    pieces = edit->getEditPieces();
    history = edit->getEditHistory (40);
    card->reload();
    measureSelection();
    inspector->update();
}

void EditPage::refresh()
{
    if (edit == nullptr)
        return;

    transportState = model.getTransportState();
    transport.setState (transportState);

    if (edit->getEditVersion() != editVersion)
        reload();

    if (repair != nullptr && repair->getRepairVersion() != repairVersion)
    {
        repairVersion = repair->getRepairVersion();
        noises = repair->getNoises();
        card->placePopover();
        card->repaint();
        inspector->update();
    }

    if (const auto length = edit->getEditLength(); length != editLength)
    {
        editLength = length;

        if (fitting || viewStart >= editLength)
            zoomToFit();

        overview->repaint();
    }

    // Playing the selection stops at its end.
    if (playStopAt >= 0)
    {
        if (! transportState.playing)
        {
            playStopAt = -1;
        }
        else if (transportState.positionSamples >= playStopAt)
        {
            playStopAt = -1;
            model.perform (TransportCommand::stop);
            model.setPlayheadPosition (selStart);
            transportState = model.getTransportState();
            transport.setState (transportState);
        }
    }

    // Follow the playhead a page at a time while playing.
    if (transportState.playing && ! fitting
         && (transportState.positionSamples > viewEnd || transportState.positionSamples < viewStart))
    {
        const auto span = viewEnd - viewStart;
        const auto start = transportState.positionSamples - span / 10;
        setVisibleRange (start, start + span);
    }

    card->setPlayhead (transportState.positionSamples);
}

bool EditPage::handlePlayStop()
{
    if (edit == nullptr || ! hasSelection())
        return false;

    if (transportState.playing || transportState.recording)
    {
        playStopAt = -1;
        return false;
    }

    model.setPlayheadPosition (selStart);
    model.perform (TransportCommand::play);
    playStopAt = selEnd;
    refresh();
    return true;
}

void EditPage::setTool (Tool t)
{
    if (t == Tool::box && repair == nullptr)
        return;

    tool = t;
    rail->update();
    card->repaint();
}

//==============================================================================
void EditPage::setSelection (juce::int64 start, juce::int64 end)
{
    start = juce::jmax<juce::int64> (0, start);
    end = juce::jmax (start, end);

    if (start == selStart && end == selEnd && ! boxSelection && selectedNoise < 0)
        return;

    selStart = start;
    selEnd = end;
    boxSelection = false;
    selectedNoise = -1;
    selectionChanged();
}

void EditPage::setBoxSelection (juce::int64 start, juce::int64 end, float lowHz, float highHz)
{
    selStart = juce::jmax<juce::int64> (0, start);
    selEnd = juce::jmax (selStart, end);
    boxLowHz = juce::jlimit (SpectrogramView::minHz, SpectrogramView::maxHz, lowHz);
    boxHighHz = juce::jlimit (boxLowHz, SpectrogramView::maxHz, highHz);
    boxSelection = true;
    selectedNoise = -1;
    selectionChanged();
}

void EditPage::clearSelection()
{
    if (! hasSelection() && selectedNoise < 0)
        return;

    selStart = selEnd = 0;
    boxSelection = false;
    selectedNoise = -1;
    selectionChanged();
}

void EditPage::selectAll()
{
    if (! pieces.empty())
        setSelection (pieces.front().start, pieces.back().end);
}

void EditPage::selectNoise (int id)
{
    for (const auto& n : noises)
        if (n.id == id)
        {
            setBoxSelection (n.start, n.end, n.lowHz, n.highHz);
            selectedNoise = id;

            // Bring it into view with some air around it
            if (n.start < viewStart || n.end > viewEnd)
            {
                const auto span = juce::jmax (viewEnd - viewStart, (n.end - n.start) * 8);
                const auto centre = (n.start + n.end) / 2;
                setVisibleRange (centre - span / 2, centre - span / 2 + span);
            }

            selectionChanged();
            return;
        }

    if (selectedNoise >= 0)
        clearSelection();
}

void EditPage::selectionChanged()
{
    measureSelection();
    card->placePopover();
    card->repaint();
    overview->repaint();
    inspector->update();
}

void EditPage::measureSelection()
{
    selectionPeakDb = selectionRmsDb = -100.0f;

    const auto* source = edit != nullptr ? edit->getEditWaveform() : nullptr;
    if (source == nullptr || ! hasSelection())
        return;

    constexpr int bins = 512;
    const auto perBin = (double) (selEnd - selStart) / bins;
    std::vector<WaveformSource::Bin> out;
    float peak = 0.0f;
    double sumSquares = 0.0;
    int count = 0;

    for (int ch = 0; ch < juce::jmax (1, source->getNumChannels()); ++ch)
    {
        source->getBins (ch, selStart, bins, perBin, out);

        for (const auto& b : out)
        {
            peak = juce::jmax (peak, std::abs (b.min), std::abs (b.max));
            sumSquares += (double) b.rms * (double) b.rms;
            ++count;
        }
    }

    selectionPeakDb = gainToDb (peak);
    selectionRmsDb = gainToDb ((float) std::sqrt (sumSquares / juce::jmax (1, count)));
}

//==============================================================================
bool EditPage::splitAtPlayhead()
{
    if (edit == nullptr)
        return false;

    const auto done = edit->splitAt (model.getTransportState().positionSamples);
    refresh();
    return done;
}

bool EditPage::deleteSelection()
{
    if (edit == nullptr || ! hasSelection() || boxSelection)
        return false;

    const auto done = edit->deleteRange (selStart, selEnd);
    if (done)
    {
        model.setPlayheadPosition (selStart);
        clearSelection();
    }

    refresh();
    return done;
}

bool EditPage::silenceSelection()
{
    if (edit == nullptr || ! hasSelection() || boxSelection)
        return false;

    const auto done = edit->silenceRange (selStart, selEnd);
    refresh();
    return done;
}

bool EditPage::fadeInSelection()
{
    if (edit == nullptr || ! hasSelection() || boxSelection)
        return false;

    const auto done = edit->fadeIn (selStart, selEnd, edit->getEditFadeShape());
    refresh();
    return done;
}

bool EditPage::fadeOutSelection()
{
    if (edit == nullptr || ! hasSelection() || boxSelection)
        return false;

    const auto done = edit->fadeOut (selStart, selEnd, edit->getEditFadeShape());
    refresh();
    return done;
}

bool EditPage::nudgeSelectionGain (float deltaDb)
{
    if (edit == nullptr || ! hasSelection() || boxSelection)
        return false;

    const auto done = edit->changeGain (selStart, selEnd, deltaDb);
    refresh();
    inspector->update();
    return done;
}

//==============================================================================
void EditPage::setVisibleRange (juce::int64 start, juce::int64 end)
{
    const auto rate = edit != nullptr ? edit->getEditSampleRate() : 48000.0;
    const auto limit = juce::jmax (editLength, (juce::int64) (rate * 10.0));
    auto span = juce::jlimit ((juce::int64) (rate * 0.02), limit, end - start);
    start = juce::jlimit ((juce::int64) 0, juce::jmax ((juce::int64) 0, limit - span), start);

    fitting = start == 0 && span >= limit;

    if (start == viewStart && start + span == viewEnd)
        return;

    viewStart = start;
    viewEnd = start + span;
    card->setView();
    overview->repaint();
}

void EditPage::zoomBy (double factor, juce::int64 around)
{
    const auto span = (double) (viewEnd - viewStart);
    const auto newSpan = span * factor;
    const auto fraction = span > 0.0 ? (double) (around - viewStart) / span : 0.5;
    const auto start = (juce::int64) std::llround ((double) around - fraction * newSpan);
    setVisibleRange (start, start + (juce::int64) std::llround (newSpan));
}

void EditPage::zoomToFit()
{
    setVisibleRange (0, juce::jmax (editLength, (juce::int64) ((edit != nullptr ? edit->getEditSampleRate() : 48000.0) * 10.0)));
}

bool EditPage::keyPressed (const juce::KeyPress& key)
{
    const auto c = juce::CharacterFunctions::toLowerCase (key.getTextCharacter());
    const auto plain = ! key.getModifiers().isAnyModifierKeyDown();

    if (plain && c == 't') { setTool (Tool::select); return true; }
    if (plain && c == 'b' && repair != nullptr) { setTool (Tool::box); return true; }
    if (plain && c == 's') { setTool (Tool::split); return true; }
    if (plain && c == 'z') { setTool (Tool::zoom); return true; }

    if (key == juce::KeyPress::deleteKey || key == juce::KeyPress::backspaceKey)
        return deleteSelection();

    if (key == juce::KeyPress::escapeKey && (hasSelection() || tool != Tool::select))
    {
        clearSelection();
        setTool (Tool::select);
        return true;
    }

    if (key.getModifiers().isCommandDown() && c == 'k')
        return splitAtPlayhead();

    return false;
}

//==============================================================================
void EditPage::paint (juce::Graphics& g)
{
    g.fillAll (palette::ground);

    if (edit == nullptr)
        return;

    // Key hints under the card
    auto hints = card->getBounds().withY (card->getBottom() + 10).withHeight (18);
    const std::vector<std::pair<juce::String, juce::String>> items {
        { "Drag", " to select" },
        { "Double-click", " a piece" },
        { "Delete", " closes the gap" },
        { juce::String (juce::CharPointer_UTF8 ("\xe2\x8c\x98K")), " split at the playhead" },
        { "Space", " plays the selection" } };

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

void EditPage::resized()
{
    auto r = getLocalBounds();
    rail->setBounds (r.removeFromLeft (railWidth));
    inspector->setBounds (r.removeFromRight (metrics::inspectorWidth));

    r = r.reduced (20, 0).withTrimmedTop (16);
    overview->setBounds (r.removeFromTop (overviewHeight));
    r.removeFromTop (12);
    transport.setBounds (r.removeFromBottom (metrics::transportHeight));
    r.removeFromBottom (12);
    r.removeFromBottom (28);   // key hints
    card->setBounds (r);
    card->setView();
}

} // namespace fermata::ui
