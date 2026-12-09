#include "PitchPage.h"
#include "MainShell.h"
#include "../Model/CompModel.h"

#include <array>
#include <cmath>
#include <functional>

namespace fermata::ui
{

namespace
{
    constexpr int keyWidth = 58;
    constexpr int rulerHeight = 28;
    constexpr int waveHeight = 64;
    constexpr int minRows = 12;
    constexpr double inTuneCents = 8.0;      // pitchcore's rule, shared with the Practice view
    constexpr double clearlyOutCents = 20.0;
    constexpr double snapCents = 5.0;        // a dragged note this close to its target lands on it
    constexpr int maxSuggestions = 4;

    const juce::String dot (juce::CharPointer_UTF8 (" \xc2\xb7 "));
    const juce::String centSign (juce::CharPointer_UTF8 ("\xc2\xa2"));
    const juce::String plusMinus (juce::CharPointer_UTF8 ("\xc2\xb1"));
    const juce::String minusSign (juce::CharPointer_UTF8 ("\xe2\x88\x92"));
    const juce::String ellipsis (juce::CharPointer_UTF8 ("\xe2\x80\xa6"));

    /** "2:14.3" (decimals 1), "2:14" (0). */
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

    /** "+18 cents", "-6 cents" (with a real minus). */
    juce::String signedCents (double cents)
    {
        const auto r = juce::roundToInt (cents);
        return (r > 0 ? juce::String ("+") : r < 0 ? minusSign : juce::String()) + juce::String (std::abs (r))
             + (std::abs (r) == 1 ? " cent" : " cents");
    }

    Intonation classify (double deviation)
    {
        const auto a = std::abs (deviation);
        return a <= inTuneCents ? Intonation::inTune : a <= clearlyOutCents ? Intonation::noticeable : Intonation::clearlyOut;
    }

    juce::Colour intonationColour (Intonation i, double deviation)
    {
        if (i == Intonation::inTune)    return palette::inTune;
        if (i == Intonation::uncertain) return palette::textSubtle;
        return deviation > 0.0 ? palette::sharp : palette::flat;
    }

    /** Arrows point toward the target: down for sharp, up for flat; a dot when in tune. */
    void paintArrow (juce::Graphics& g, juce::Rectangle<float> box, Intonation i, double deviation, juce::Colour colour)
    {
        juce::Path p;
        const auto x = box.getX(), y = box.getY(), w = box.getWidth(), h = box.getHeight();

        if (i == Intonation::inTune || i == Intonation::uncertain)
            p.addEllipse (box.withSizeKeepingCentre (w * 0.42f, h * 0.42f));
        else if (deviation > 0.0)
            p.addTriangle (x + 0.1f * w, y + 0.2f * h, x + 0.9f * w, y + 0.2f * h, x + 0.5f * w, y + 0.9f * h);
        else
            p.addTriangle (x + 0.1f * w, y + 0.8f * h, x + 0.9f * w, y + 0.8f * h, x + 0.5f * w, y + 0.1f * h);

        g.setColour (colour);
        g.fillPath (p);
    }

    /** "Fifth with G4, 4 cents wide": how a double stop's interval sounds now, from one string. */
    juce::String describeInterval (const PitchNote& n)
    {
        const auto interval = n.partnerCents - n.correctedCents;
        const auto pure = pureIntervalCents (interval);
        auto text = intervalName (interval) + " with " + n.partnerName;

        if (std::isnan (pure))
            return text;

        const auto error = std::abs (interval) - std::abs (pure);
        const auto r = juce::roundToInt (std::abs (error));
        if (r < 2)
            return text + ", pure";

        return text + ", " + juce::String (r) + " cents " + (error > 0.0 ? "wide" : "narrow");
    }

    juce::String midiName (int midi)
    {
        static const char* const names[] = { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "G#", "A", "Bb", "B" };
        return juce::String (names[((midi % 12) + 12) % 12]) + juce::String (midi / 12 - 1);
    }

    bool isBlackKey (int midi)
    {
        const auto pc = ((midi % 12) + 12) % 12;
        return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10;
    }

    void styleCombo (juce::ComboBox& box, const juce::String& title)
    {
        box.setTitle (title);
        box.setColour (juce::ComboBox::backgroundColourId, palette::raised);
        box.setColour (juce::ComboBox::outlineColourId, palette::line);
        box.setColour (juce::ComboBox::textColourId, palette::text);
    }

    void styleSlider (juce::Slider& s, const juce::String& title, double min, double max, double step)
    {
        s.setSliderStyle (juce::Slider::LinearHorizontal);
        s.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        s.setRange (min, max, step);
        s.setTitle (title);
        s.setColour (juce::Slider::thumbColourId, palette::brass);
        s.setColour (juce::Slider::trackColourId, palette::brass);
        s.setColour (juce::Slider::backgroundColourId, palette::control);
    }

    constexpr int referenceChoices[] = { 415, 430, 432, 435, 436, 437, 438, 439, 440, 441, 442, 443, 444, 445, 446 };
}

//==============================================================================
/** The card: time ruler, the piano roll with its notes and curves, and the comp's waveform. */
class PitchPage::Roll : public juce::Component
{
public:
    explicit Roll (PitchPage& p) : page (p)
    {
        // Clicks here keep the keyboard with the shell, so Space always plays.
        setMouseClickGrabsKeyboardFocus (false);

        wave.setStyle ({ palette::stripPeak, palette::stripBody, {} });
        wave.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (wave);
    }

    //==============================================================================
    void reload()
    {
        if (auto* comp = page.model.getComp())
            wave.setSource (comp->getCompWaveform());

        if (drag != Drag::notes)
            fitPitchRange();

        loadCurves();
        repaint();
    }

    void setView (juce::int64 start, juce::int64 end)
    {
        wave.setVisibleRange (start, end);
        loadCurves();
        repaint();
    }

    void setPlayhead (juce::int64 position)
    {
        if (position == playhead)
            return;

        const auto oldX = xForTime (playhead), newX = xForTime (position);
        playhead = position;

        for (auto x : { oldX, newX })
            if (x >= (float) keyWidth - 10.0f && x <= (float) getWidth() + 10.0f)
                repaint (juce::Rectangle<float> (x - 10.0f, 0.0f, 20.0f, (float) getHeight()).getSmallestIntegerContainer());
    }

    void checkWaveform()
    {
        const auto* source = page.model.getComp() != nullptr ? page.model.getComp()->getCompWaveform() : nullptr;
        const auto v = source != nullptr ? source->getVersion() : 0u;
        if (v != waveVersion)
        {
            waveVersion = v;
            wave.repaint();
        }
    }

    bool isDragging() const noexcept { return drag != Drag::none; }

    juce::Rectangle<int> getLanes() const
    {
        return getLocalBounds().reduced (1).withTrimmedTop (rulerHeight).withTrimmedBottom (waveHeight).withTrimmedLeft (keyWidth);
    }

    //==============================================================================
    void paint (juce::Graphics& g) override
    {
        paintCard (g, getLocalBounds().toFloat());

        const auto lanes = getLanes();
        paintRuler (g);
        paintKeys (g);

        g.setColour (palette::line);
        g.fillRect (getLocalBounds().reduced (1).withTop (lanes.getBottom()).withHeight (1));

        if (page.status != PitchStatus::ready)
        {
            paintStatus (g, lanes);
            return;
        }

        g.saveState();
        g.reduceClipRegion (lanes);

        paintLeftAsPlayed (g, lanes);

        const auto draggedOffset = drag == Drag::notes && moved ? dragCents : 0.0;
        std::vector<juce::Rectangle<float>> badges;

        // Targets, then the pills (a ghost where a note was played, if it has moved)
        for (const auto& n : page.notes)
        {
            const auto span = spanOf (n);
            if (span.getRight() < (float) lanes.getX() || span.getX() > (float) lanes.getRight())
                continue;

            if (n.correctable)
            {
                const auto y = yForCents (n.targetCents);
                juce::Path target;
                target.startNewSubPath (span.getX(), y);
                target.lineTo (span.getRight(), y);
                juce::Path dashed;
                const float dashes[] = { 4.0f, 4.0f };
                juce::PathStrokeType (1.2f).createDashedStroke (dashed, target, dashes, 2);
                g.setColour (palette::brass.withAlpha (0.55f));
                g.fillPath (dashed);
            }
        }

        // The two strings of a double stop, joined like the notes of a chord
        for (size_t i = 0; i + 1 < page.notes.size(); ++i)
        {
            const auto& a = page.notes[i];
            const auto& b = page.notes[i + 1];
            if (! a.doubleStop || b.ref != a.ref.partner())
                continue;

            const auto pa = pillFor (a, page.selection.count (a.ref) > 0 ? draggedOffset : 0.0);
            const auto pb = pillFor (b, page.selection.count (b.ref) > 0 ? draggedOffset : 0.0);
            const auto x = pa.getX() + pa.getHeight() * 0.5f;
            const auto top = pa.getY() < pb.getY() ? pa : pb, bottom = pa.getY() < pb.getY() ? pb : pa;

            if (bottom.getY() > top.getBottom())
            {
                g.setColour (palette::brass.withAlpha (0.45f));
                g.fillRoundedRectangle (juce::Rectangle<float> (x - 0.75f, top.getBottom(), 1.5f, bottom.getY() - top.getBottom()), 0.75f);
            }
        }

        for (const auto& n : page.notes)
        {
            const auto selected = page.selection.count (n.ref) > 0;
            const auto offset = selected && n.correctable ? draggedOffset : 0.0;
            const auto pill = pillFor (n, offset);

            if (pill.getRight() < (float) lanes.getX() || pill.getX() > (float) lanes.getRight())
                continue;

            if (std::abs (n.correctedCents + offset - n.playedCents) > 2.0)
            {
                const auto ghost = pillFor (n, n.playedCents - n.correctedCents);
                g.setColour (palette::text.withAlpha (0.16f));
                g.drawRoundedRectangle (ghost.reduced (0.5f), ghost.getHeight() * 0.5f, 1.0f);
            }

            juce::Colour fill, stroke;
            auto strokeWidth = 1.0f;

            if (! n.correctable)
            {
                fill = palette::asPlayedFill;
                stroke = palette::asPlayedEdge;
            }
            else if (n.intonation == Intonation::uncertain && std::abs (offset) < 1.0e-9)
            {
                fill = palette::text.withAlpha (0.05f);
                stroke = palette::lineStrong;
            }
            else
            {
                fill = palette::brass.withAlpha (selected ? 0.24f : 0.10f);
                stroke = palette::brass.withAlpha (selected ? 1.0f : 0.55f);
            }

            if (selected)
                strokeWidth = 1.6f;
            if (&n == hovered() && ! selected)
                stroke = stroke.brighter (0.4f);

            g.setColour (fill);
            g.fillRoundedRectangle (pill, pill.getHeight() * 0.5f);
            g.setColour (selected && ! n.correctable ? palette::textMuted : stroke);
            g.drawRoundedRectangle (pill.reduced (strokeWidth * 0.5f), pill.getHeight() * 0.5f, strokeWidth);

            if (n.edited && pill.getWidth() > 14.0f)
            {
                g.setColour (palette::brass);
                g.fillEllipse (juce::Rectangle<float> (4.0f, 4.0f).withCentre ({ pill.getRight() - pill.getHeight() * 0.5f, pill.getCentreY() }));
            }
        }

        paintCurves (g, lanes);

        // Badges last, so they read over the curves; skipped where they would collide
        for (const auto& n : page.notes)
        {
            if (! n.correctable)
                continue;

            const auto selected = page.selection.count (n.ref) > 0;
            const auto offset = selected ? draggedOffset : 0.0;
            const auto deviation = n.deviationCents + offset;
            const auto intonation = std::abs (offset) > 1.0e-9 ? classify (deviation) : n.intonation;

            if (intonation == Intonation::uncertain)
                continue;

            const auto pill = pillFor (n, offset);
            if (pill.getRight() < (float) lanes.getX() || pill.getX() > (float) lanes.getRight())
                continue;

            const auto a = std::abs (deviation);
            const auto text = intonation == Intonation::inTune ? juce::String ("in tune") : juce::String (juce::roundToInt (a)) + centSign;
            const auto font = Typography::numeric (10.0f, Weight::semibold);
            const auto arrowSize = intonation == Intonation::inTune ? 8.0f : 7.0f + (float) juce::jmin (1.0, a / 20.0) * 5.0f;
            const auto width = arrowSize + 3.0f + (float) juce::GlyphArrangement::getStringWidthInt (font, text);
            juce::Rectangle<float> badge (pill.getX() + 2.0f, pill.getY() - 18.0f, width, 14.0f);

            if (badge.getY() < (float) lanes.getY())
                badge.setY (pill.getBottom() + 3.0f);

            bool collides = false;
            for (const auto& b : badges)
                collides = collides || b.expanded (2.0f, 0.0f).intersects (badge);

            if (collides && ! selected)
                continue;

            badges.push_back (badge);
            const auto colour = intonationColour (intonation, deviation);
            paintArrow (g, badge.removeFromLeft (arrowSize).withSizeKeepingCentre (arrowSize, arrowSize), intonation, deviation, colour);
            badge.removeFromLeft (3.0f);
            g.setColour (colour);
            g.setFont (font);
            g.drawText (text, badge, juce::Justification::centredLeft, false);
        }

        // Playhead and marquee
        const auto px = xForTime (playhead);
        if (px >= (float) lanes.getX() && px <= (float) lanes.getRight())
        {
            g.setColour (palette::text.withAlpha (0.85f));
            g.fillRect (juce::Rectangle<float> (px - 1.0f, (float) lanes.getY(), 2.0f, (float) lanes.getHeight()));
        }

        if (drag == Drag::marquee && ! marquee.isEmpty())
        {
            g.setColour (palette::brass.withAlpha (0.08f));
            g.fillRect (marquee);
            g.setColour (palette::brass.withAlpha (0.6f));
            g.drawRect (marquee, 1.0f);
        }

        g.restoreState();

        // The playhead continues over the waveform strip
        if (px >= (float) lanes.getX() && px <= (float) lanes.getRight())
        {
            g.setColour (palette::text.withAlpha (0.6f));
            g.fillRect (juce::Rectangle<float> (px - 0.5f, (float) lanes.getBottom() + 1.0f, 1.0f, (float) waveHeight - 2.0f));
        }
    }

    void resized() override
    {
        const auto lanes = getLanes();
        wave.setBounds (lanes.getX(), lanes.getBottom() + 7, lanes.getWidth(), waveHeight - 13);
        fitPitchRange();
        loadCurves();
    }

    //==============================================================================
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (auto* shell = findParentComponentOfClass<MainShell>())
            shell->grabKeyboardFocus();

        const auto lanes = getLanes();
        drag = Drag::none;
        moved = false;
        dragCents = 0.0;

        if (e.y < lanes.getY() || e.y >= lanes.getBottom())
        {
            if (e.x >= lanes.getX())
            {
                drag = Drag::scrub;
                page.model.setPlayheadPosition (timeForX ((float) e.x));
                page.refresh();
            }
            return;
        }

        if (page.status != PitchStatus::ready || e.x < lanes.getX())
            return;

        const auto toggling = e.mods.isCommandDown() || e.mods.isShiftDown();

        if (const auto* n = noteAt (e.position))
        {
            pressed = n->ref;

            if (toggling)
            {
                if (page.selection.count (n->ref) > 0)
                    page.selection.erase (n->ref);
                else
                    page.selection.insert (n->ref);
            }
            else if (page.selection.count (n->ref) == 0)
            {
                page.selection = { n->ref };
            }

            page.selectionChanged();

            if (page.selection.count (n->ref) > 0 && n->correctable)
                drag = Drag::notes;

            return;
        }

        drag = Drag::marquee;
        marqueeStart = e.position;
        marquee = {};
        marqueeBase = toggling ? page.selection : std::set<PitchNoteRef>();
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        switch (drag)
        {
            case Drag::scrub:
                page.model.setPlayheadPosition (timeForX ((float) juce::jlimit (getLanes().getX(), getLanes().getRight(), e.x)));
                page.refresh();
                break;

            case Drag::notes:
            {
                const auto dy = (double) e.getDistanceFromDragStartY();
                if (! moved && std::abs (dy) < 3.0)
                    return;

                moved = true;
                auto cents = -dy / juce::jmax (1.0, (double) rowHeight) * 100.0;
                if (e.mods.isShiftDown())
                    cents *= 0.25;   // fine

                // A single note lands on its target when close to it (Alt places it freely).
                if (! e.mods.isAltDown())
                    if (const auto* n = find (pressed); n != nullptr && countDragged() == 1)
                        if (std::abs (n->correctedCents + cents - n->targetCents) < snapCents)
                            cents = n->targetCents - n->correctedCents;

                dragCents = cents;
                repaint();
                break;
            }

            case Drag::marquee:
            {
                marquee = juce::Rectangle<float> (marqueeStart, e.position).getIntersection (getLanes().toFloat());
                auto newSelection = marqueeBase;

                for (const auto& n : page.notes)
                    if (pillFor (n, 0.0).intersects (marquee))
                        newSelection.insert (n.ref);

                if (newSelection != page.selection)
                {
                    page.selection = newSelection;
                    page.selectionChanged();
                }

                repaint();
                break;
            }

            case Drag::none:
                break;
        }
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        const auto was = drag;
        drag = Drag::none;

        if (was == Drag::notes && moved && std::abs (dragCents) > 1.0e-9)
        {
            std::vector<std::pair<PitchNoteRef, double>> moves;

            for (const auto& n : page.notes)
                if (n.correctable && page.selection.count (n.ref) > 0)
                    moves.push_back ({ n.ref, n.correctedCents + dragCents });

            dragCents = 0.0;
            moved = false;

            if (! moves.empty() && page.pitch != nullptr)
                page.pitch->retargetNotes (moves);

            page.refresh();
        }
        else if (was == Drag::notes && ! moved && ! (e.mods.isCommandDown() || e.mods.isShiftDown()))
        {
            // A click on a note of a larger selection selects just that note.
            if (page.selection.size() > 1)
            {
                page.selection = { pressed };
                page.selectionChanged();
            }
        }
        else if (was == Drag::marquee && marquee.getWidth() < 3.0f && marquee.getHeight() < 3.0f)
        {
            // A click on empty space: clear the selection and move the playhead there.
            if (! (e.mods.isCommandDown() || e.mods.isShiftDown()) && ! page.selection.empty())
            {
                page.selection.clear();
                page.selectionChanged();
            }

            page.model.setPlayheadPosition (timeForX ((float) e.x));
            page.refresh();
        }

        moved = false;
        dragCents = 0.0;
        marquee = {};
        fitPitchRange();
        repaint();
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (page.status != PitchStatus::ready || page.pitch == nullptr || ! getLanes().contains (e.getPosition()))
            return;

        if (const auto* n = noteAt (e.position))
        {
            std::vector<PitchNoteRef> refs;

            if (page.selection.count (n->ref) > 0 && page.selection.size() > 1)
                refs.assign (page.selection.begin(), page.selection.end());
            else
                refs.push_back (n->ref);

            page.pitch->resetNotes (refs);
            page.refresh();
        }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        const auto* n = getLanes().contains (e.getPosition()) && page.status == PitchStatus::ready ? noteAt (e.position) : nullptr;
        const auto ref = n != nullptr ? n->ref : PitchNoteRef();

        if (ref != hoverRef)
        {
            hoverRef = ref;
            repaint();
        }

        setMouseCursor (n != nullptr && n->correctable ? juce::MouseCursor::UpDownResizeCursor : juce::MouseCursor::NormalCursor);
    }

    void mouseExit (const juce::MouseEvent&) override
    {
        if (hoverRef.note >= 0)
        {
            hoverRef = {};
            repaint();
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
    enum class Drag { none, scrub, notes, marquee };

    //==============================================================================
    float xForTime (juce::int64 t) const
    {
        const auto lanes = getLanes();
        const auto span = (double) juce::jmax<juce::int64> (1, page.viewEnd - page.viewStart);
        return (float) lanes.getX() + (float) ((double) (t - page.viewStart) / span * lanes.getWidth());
    }

    juce::int64 timeForX (float x) const
    {
        const auto lanes = getLanes();
        const auto span = (double) (page.viewEnd - page.viewStart);
        return juce::jmax<juce::int64> (0, page.viewStart + (juce::int64) std::llround ((x - (float) lanes.getX()) / (double) juce::jmax (1, lanes.getWidth()) * span));
    }

    float yForCents (double cents) const
    {
        return (float) getLanes().getY() + (float) ((hiMidi + 0.5 - cents / 100.0) * rowHeight);
    }

    juce::Range<float> spanX (const PitchNote& n) const { return { xForTime (n.start), xForTime (n.end) }; }

    juce::Rectangle<float> spanOf (const PitchNote& n) const
    {
        const auto x = spanX (n);
        return { x.getStart(), 0.0f, juce::jmax (2.0f, x.getLength()), 1.0f };
    }

    juce::Rectangle<float> pillFor (const PitchNote& n, double offsetCents) const
    {
        const auto h = juce::jlimit (8.0f, 22.0f, rowHeight * 0.78f);
        const auto x = spanX (n);
        const auto gap = x.getLength() > 6.0f ? 1.0f : 0.0f;   // keeps legato neighbours apart
        return { x.getStart() + gap, yForCents (n.correctedCents + offsetCents) - h * 0.5f,
                 juce::jmax (3.0f, x.getLength() - 2.0f * gap), h };
    }

    const PitchNote* noteAt (juce::Point<float> p) const
    {
        const PitchNote* best = nullptr;
        auto bestDistance = 1.0e9f;

        for (const auto& n : page.notes)
        {
            const auto pill = pillFor (n, 0.0).expanded (0.0f, 3.0f);
            if (pill.contains (p))
            {
                const auto d = std::abs (pill.getCentreY() - p.y);
                if (d < bestDistance)
                {
                    bestDistance = d;
                    best = &n;
                }
            }
        }

        return best;
    }

    const PitchNote* find (const PitchNoteRef& ref) const
    {
        for (const auto& n : page.notes)
            if (n.ref == ref)
                return &n;
        return nullptr;
    }

    const PitchNote* hovered() const { return hoverRef.note >= 0 ? find (hoverRef) : nullptr; }

    int countDragged() const
    {
        int count = 0;
        for (const auto& n : page.notes)
            if (n.correctable && page.selection.count (n.ref) > 0)
                ++count;
        return count;
    }

    /** Rows for the notes in view, at least an octave. */
    void fitPitchRange()
    {
        double lo = 1.0e9, hi = -1.0e9;

        for (const auto& n : page.notes)
            for (auto c : { n.playedCents, n.correctedCents, n.targetCents })
            {
                lo = juce::jmin (lo, c);
                hi = juce::jmax (hi, c);
            }

        if (lo > hi)
        {
            if (page.notes.empty() && hiMidi > loMidi)
                lo = loMidi * 100.0, hi = hiMidi * 100.0;
            else
                lo = 6200.0, hi = 8100.0;   // D4 to A5
        }

        loMidi = (int) std::floor (lo / 100.0) - 1;
        hiMidi = (int) std::ceil (hi / 100.0) + 1;

        while (hiMidi - loMidi + 1 < minRows)
        {
            --loMidi;
            if (hiMidi - loMidi + 1 < minRows)
                ++hiMidi;
        }

        rowHeight = (float) getLanes().getHeight() / (float) (hiMidi - loMidi + 1);
    }

    void loadCurves()
    {
        const auto lanes = getLanes();
        const auto points = juce::jmax (0, lanes.getWidth() / 2);

        if (page.pitch == nullptr || page.status != PitchStatus::ready || points == 0)
        {
            curves = {};
            return;
        }

        page.pitch->getPitchCurves (page.viewStart, page.viewEnd, points, curves);
    }

    //==============================================================================
    void paintRuler (juce::Graphics& g)
    {
        auto ruler = getLocalBounds().reduced (1).withHeight (rulerHeight).withTrimmedLeft (keyWidth);
        g.setColour (palette::hairline);
        g.fillRect (getLocalBounds().reduced (1).withTop (rulerHeight).withHeight (1));

        const auto rate = page.pitch != nullptr ? page.pitch->getPitchSampleRate() : 48000.0;
        const auto span = (double) (page.viewEnd - page.viewStart) / rate;

        if (span <= 0.0 || ruler.getWidth() <= 0)
            return;

        const double steps[] = { 0.05, 0.1, 0.25, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600 };
        double step = 600.0;
        for (auto s : steps)
            if (s / span * ruler.getWidth() >= 84.0) { step = s; break; }

        const auto decimals = step < 1.0 ? 1 : 0;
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

    void paintKeys (juce::Graphics& g)
    {
        const auto lanes = getLanes();
        const auto keys = lanes.withX (1).withWidth (keyWidth - 1);

        g.saveState();
        g.reduceClipRegion (keys.getUnion (lanes));

        const auto labelEvery = rowHeight >= 11.0f ? 1 : (rowHeight >= 6.0f ? 2 : 12);

        for (int m = hiMidi; m >= loMidi; --m)
        {
            const auto y = yForCents (m * 100.0 + 50.0);
            const auto black = isBlackKey (m);

            g.setColour (black ? palette::keyBlack : palette::keyWhite);
            g.fillRect (juce::Rectangle<float> ((float) keys.getX(), y, (float) keys.getWidth(), rowHeight));
            g.setColour (black ? palette::laneBlack : palette::laneWhite);
            g.fillRect (juce::Rectangle<float> ((float) lanes.getX(), y, (float) lanes.getWidth(), rowHeight));
            g.setColour (palette::laneLine);
            g.fillRect (juce::Rectangle<float> ((float) keys.getX(), y + rowHeight - 1.0f, (float) (keys.getWidth() + lanes.getWidth() + 1), 1.0f));

            if ((m % labelEvery) == 0 || (labelEvery == 12 && m % 12 == 0))
            {
                g.setColour (black ? palette::textSubtle : palette::textMuted);
                g.setFont (Typography::ui (10.0f));
                g.drawText (midiName (m), juce::Rectangle<float> ((float) keys.getX(), y, (float) keys.getWidth() - 8.0f, rowHeight),
                            juce::Justification::centredRight, false);
            }

        }

        g.restoreState();
        g.setColour (palette::hairline);
        g.fillRect (keys.getRight(), lanes.getY(), 1, lanes.getHeight());
    }

    /** Notes too unsteady to correct: a hatched stretch, left as played. */
    void paintLeftAsPlayed (juce::Graphics& g, juce::Rectangle<int> lanes)
    {
        const auto rate = page.pitch != nullptr ? page.pitch->getPitchSampleRate() : 48000.0;
        const auto join = (juce::int64) (rate * 0.15);
        std::vector<juce::Range<juce::int64>> regions;

        for (const auto& n : page.notes)
        {
            if (n.correctable)
                continue;

            if (! regions.empty() && n.start - regions.back().getEnd() < join)
                regions.back().setEnd (juce::jmax (regions.back().getEnd(), n.end));
            else
                regions.push_back ({ n.start, n.end });
        }

        for (const auto& r : regions)
        {
            const auto x0 = xForTime (r.getStart()), x1 = xForTime (r.getEnd());
            const juce::Rectangle<float> area (x0, (float) lanes.getY(), juce::jmax (2.0f, x1 - x0), (float) lanes.getHeight());

            g.saveState();
            g.reduceClipRegion (area.getSmallestIntegerContainer());
            g.setColour (palette::asPlayedFill);

            for (auto x = area.getX() - area.getHeight(); x < area.getRight(); x += 12.0f)
                g.drawLine (x, area.getBottom(), x + area.getHeight(), area.getY(), 6.0f * 0.7071f);

            g.restoreState();

            const float dashes[] = { 3.0f, 3.0f };
            g.setColour (palette::asPlayedEdge);
            g.drawDashedLine ({ area.getX(), area.getY(), area.getX(), area.getBottom() }, dashes, 2, 1.0f);
            g.drawDashedLine ({ area.getRight(), area.getY(), area.getRight(), area.getBottom() }, dashes, 2, 1.0f);

            if (area.getWidth() >= 90.0f)
            {
                g.setColour (palette::textMuted);
                g.setFont (Typography::ui (11.0f));
                g.drawFittedText (juce::String (juce::CharPointer_UTF8 ("Unsteady \xc2\xb7 left as played")),
                                  area.reduced (8.0f, 8.0f).withHeight (32.0f).toNearestInt(), juce::Justification::topLeft, 2, 1.0f);
            }
        }
    }

    void paintCurves (juce::Graphics& g, juce::Rectangle<int> lanes)
    {
        paintCurve (g, lanes, curves.played, curves.corrected);
        paintCurve (g, lanes, curves.secondPlayed, curves.secondCorrected);   // double stops' other string
    }

    void paintCurve (juce::Graphics& g, juce::Rectangle<int> lanes, const std::vector<float>& played, const std::vector<float>& corrected)
    {
        const auto n = (int) played.size();
        if (n == 0 || corrected.size() != played.size())
            return;

        const auto step = (float) lanes.getWidth() / (float) n;
        auto xAt = [&] (int k) { return (float) lanes.getX() + ((float) k + 0.5f) * step; };

        juce::Path asPlayed, fixed;
        bool playedOpen = false, fixedOpen = false;

        for (int k = 0; k < n; ++k)
        {
            const auto p = played[(size_t) k], c = corrected[(size_t) k];

            if (std::isnan (p))
            {
                playedOpen = fixedOpen = false;
                continue;
            }

            const auto x = xAt (k);

            if (playedOpen) asPlayed.lineTo (x, yForCents (p));
            else            asPlayed.startNewSubPath (x, yForCents (p));
            playedOpen = true;

            // The corrected curve only where it differs from the playing
            const auto differs = ! std::isnan (c) && std::abs (c - p) > 0.5f;
            const auto neighbourDiffers = [&] (int j)
            {
                return j >= 0 && j < n && ! std::isnan (played[(size_t) j]) && ! std::isnan (corrected[(size_t) j])
                    && std::abs (corrected[(size_t) j] - played[(size_t) j]) > 0.5f;
            };

            if (differs || neighbourDiffers (k - 1) || neighbourDiffers (k + 1))
            {
                if (fixedOpen) fixed.lineTo (x, yForCents (c));
                else           fixed.startNewSubPath (x, yForCents (c));
                fixedOpen = true;
            }
            else
            {
                fixedOpen = false;
            }
        }

        g.setColour (palette::text.withAlpha (0.45f));
        g.strokePath (asPlayed, juce::PathStrokeType (1.2f, juce::PathStrokeType::curved));
        g.setColour (palette::brass);
        g.strokePath (fixed, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    void paintStatus (juce::Graphics& g, juce::Rectangle<int> lanes)
    {
        juce::String title, body;

        switch (page.status)
        {
            case PitchStatus::unavailable:
                title = "Pitch correction isn't in this build";
                body = "This copy of Fermata was built without its pitch engine.";
                break;
            case PitchStatus::nothingHere:
                title = "Nothing to tune here";
                body = "Record or import a passage and build a comp; its notes appear here. Scroll or zoom out to find music.";
                break;
            case PitchStatus::notAnalysed:
                title = "Find the notes";
                body = page.model.sessionHasFile() ? "Fermata listens to " + page.sources + " once to find every note and how it is tuned. Nothing is changed."
                                                   : juce::String ("Save the session first: the notes Fermata finds are kept in its project folder.");
                break;
            case PitchStatus::analysing:
                title = "Listening" + ellipsis;
                body = "Finding the notes of " + page.sources + ". This happens once per take.";
                break;
            case PitchStatus::failed:
                title = "Couldn't find the notes";
                body = page.sources;
                break;
            case PitchStatus::ready:
                break;
        }

        auto r = lanes.withSizeKeepingCentre (juce::jmin (lanes.getWidth() - 40, 460), 150);
        g.setColour (palette::text);
        g.setFont (Typography::display (26.0f));
        g.drawText (title, r.removeFromTop (34), juce::Justification::centred, false);
        g.setColour (palette::textSubtle);
        g.setFont (Typography::ui (13.0f));
        g.drawFittedText (body, r.removeFromTop (40), juce::Justification::centredTop, 2, 1.0f);

        if (page.status == PitchStatus::analysing && page.pitch != nullptr)
        {
            const auto bar = r.removeFromTop (30).withSizeKeepingCentre (240, 4).toFloat();
            g.setColour (palette::control);
            g.fillRoundedRectangle (bar, 2.0f);
            g.setColour (palette::brass);
            g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * juce::jlimit (0.02f, 1.0f, page.pitch->getPitchAnalysisProgress())), 2.0f);
        }
    }

    PitchPage& page;
    WaveformView wave;
    juce::uint32 waveVersion = 0;

    int hiMidi = 81, loMidi = 62;
    float rowHeight = 30.0f;
    PitchCurves curves;
    juce::int64 playhead = -1;

    Drag drag = Drag::none;
    bool moved = false;
    double dragCents = 0.0;
    PitchNoteRef pressed, hoverRef;
    juce::Point<float> marqueeStart;
    juce::Rectangle<float> marquee;
    std::set<PitchNoteRef> marqueeBase;
};

//==============================================================================
/** Selection details, suggestions and the correction to apply. */
class PitchPage::Inspector : public juce::Component
{
public:
    explicit Inspector (PitchPage& p) : page (p)
    {
        styleSlider (amount, "Correction amount", 0.0, 100.0, 1.0);
        styleSlider (vibrato, "Vibrato depth", 0.0, 200.0, 1.0);
        styleSlider (drift, "Flatten drift", 0.0, 100.0, 1.0);
        styleSlider (smoothing, "Transition smoothing", 0.0, 200.0, 1.0);

        for (auto* s : sliders())
        {
            s->onValueChange = [this] { if (! updating) storeDefaults(); };
            addAndMakeVisible (s);
        }

        compare.setTooltip ("Hear this passage corrected or as you played it");
        compare.onClick = [this]
        {
            if (page.pitch == nullptr)
                return;

            const auto range = page.getVisibleRange();
            page.pitch->setCorrectionOn ({ range.getStart(), range.getEnd() }, ! page.pitch->isCorrectionOn ({ range.getStart(), range.getEnd() }));
            page.refresh();
        };
        addAndMakeVisible (compare);

        setVariant (pure, ButtonVariant::secondary);
        pure.onClick = [this]
        {
            if (page.pitch != nullptr && pureRef.note >= 0)
            {
                page.pitch->retargetNotes ({ { pureRef, pureTargetCents } });
                page.refresh();
            }
        };
        addChildComponent (pure);

        setVariant (apply, ButtonVariant::primary);
        apply.onClick = [this]
        {
            std::vector<PitchNoteRef> refs;
            for (const auto* n : page.consideredNotes())
                refs.push_back (n->ref);
            page.correct (refs);
        };
        addAndMakeVisible (apply);

        for (int i = 0; i < maxSuggestions; ++i)
        {
            auto* b = fixButtons.add (new juce::TextButton ("Fix"));
            b->setTooltip ("Moves this note to its target with the correction below");
            b->onClick = [this, i]
            {
                if (juce::isPositiveAndBelow (i, (int) suggestions.size()))
                    page.correct ({ suggestions[(size_t) i].ref });
            };
            addChildComponent (b);
        }

        loadDefaults();
    }

    void loadDefaults()
    {
        if (page.pitch == nullptr)
            return;

        const auto c = page.pitch->getCorrectionDefaults();
        updating = true;
        if (! amount.isMouseButtonDown())    amount.setValue (std::round (c.amount * 100.0), juce::dontSendNotification);
        if (! vibrato.isMouseButtonDown())   vibrato.setValue (std::round (c.vibratoScale * 100.0), juce::dontSendNotification);
        if (! drift.isMouseButtonDown())     drift.setValue (std::round (c.driftCorrection * 100.0), juce::dontSendNotification);
        if (! smoothing.isMouseButtonDown()) smoothing.setValue (std::round (c.transitionMs), juce::dontSendNotification);
        updating = false;
    }

    NoteCorrection getCorrection() const
    {
        NoteCorrection c;
        c.amount = amount.getValue() / 100.0;
        c.vibratoScale = vibrato.getValue() / 100.0;
        c.driftCorrection = drift.getValue() / 100.0;
        c.transitionMs = smoothing.getValue();
        return c;
    }

    void update()
    {
        if (page.pitch == nullptr)
            return;

        const auto considered = page.consideredNotes();
        const auto ready = page.status == PitchStatus::ready;
        const auto rate = page.pitch->getPitchSampleRate();

        // Statistics of the notes considered
        int judged = 0, inTune = 0;
        const PitchNote* worst = nullptr;
        double rateSum = 0.0, depthSum = 0.0, vibratoWeight = 0.0;
        std::vector<const PitchNote*> out;

        for (const auto* n : considered)
        {
            if (n->correctable && n->vibratoRateHz > 0.0)
            {
                const auto w = (double) (n->end - n->start);
                rateSum += n->vibratoRateHz * w;
                depthSum += n->vibratoDepthCents * w;
                vibratoWeight += w;
            }

            if (! n->correctable || n->intonation == Intonation::uncertain)
                continue;

            ++judged;
            if (n->intonation == Intonation::inTune)
                ++inTune;
            else
                out.push_back (n);

            if (worst == nullptr || std::abs (n->deviationCents) > std::abs (worst->deviationCents))
                worst = n;
        }

        std::sort (out.begin(), out.end(), [] (auto* a, auto* b) { return std::abs (a->deviationCents) > std::abs (b->deviationCents); });

        suggestions.clear();
        for (size_t i = 0; i < out.size() && i < (size_t) maxSuggestions; ++i)
            suggestions.push_back (*out[i]);

        const auto selecting = ! page.selection.empty();
        caps = ! ready ? juce::String ("Pitch") : selecting ? juce::String ("Selection") : juce::String ("In view");
        title = ! ready ? juce::String ("Intonation")
                        : considered.empty() ? juce::String ("No notes")
                                             : juce::String ((int) considered.size()) + (considered.size() == 1 ? " note" : " notes");

        if (! ready)
            line = "Every note against its target, from A = " + juce::String (page.pitch->getPitchSettings().referenceHz, 0) + " Hz. Nothing changes until you ask.";
        else if (worst == nullptr)
            line = considered.empty() ? juce::String ("Click a note, or drag a box around several.") : juce::String ("Too short or too unsteady to judge.");
        else if (considered.size() == 1)
            line = worst->name + " at " + timeText (worst->start, rate, 1) + ", "
                 + (std::abs (worst->deviationCents) < 0.5 ? juce::String ("on its target") : signedCents (worst->deviationCents))
                 + (worst->edited ? juce::String (", corrected") : juce::String())
                 + (worst->doubleStop ? ". " + describeInterval (*worst) : juce::String());
        else if (considered.size() == 2 && considered[0]->doubleStop && considered[1]->ref == considered[0]->ref.partner())
            line = "Double stop at " + timeText (considered[0]->start, rate, 1) + ". " + describeInterval (*considered[0]) + ".";
        else if (worst->intonation == Intonation::inTune)
            line = "Every note within 8 cents of its target.";
        else
            line = "Furthest from target: " + worst->name + " at " + timeText (worst->start, rate, 1) + ", " + signedCents (worst->deviationCents);

        inTuneText = judged > 0 ? juce::String (inTune) + " of " + juce::String (judged) : juce::String ("-");
        vibratoText = vibratoWeight > 0.0 ? juce::String (rateSum / vibratoWeight, 1) + " Hz" : juce::String ("None");
        depthText = vibratoWeight > 0.0 ? plusMinus + juce::String (juce::roundToInt (depthSum / vibratoWeight)) + centSign : juce::String ("-");
        suggestCount = judged == 0 ? juce::String() : out.empty() ? juce::String ("All in tune")
                                                                  : juce::String ((int) out.size()) + (out.size() == 1 ? " note" : " notes") + " beyond " + plusMinus + "8" + centSign;

        // One string of a double stop: offer to tune it to the other (a pure interval).
        pureRef = {};
        if (ready && considered.size() == 1 && considered[0]->doubleStop && considered[0]->correctable)
        {
            const auto& n = *considered[0];
            const auto interval = n.partnerCents - n.correctedCents;
            const auto pureCents = pureIntervalCents (interval);

            if (! std::isnan (pureCents) && std::abs (std::abs (interval) - std::abs (pureCents)) >= 0.5)
            {
                pureRef = n.ref;
                pureTargetCents = n.partnerCents - pureCents;
                pure.setButtonText ("Make the " + intervalName (interval).toLowerCase() + " pure");
                pure.setTooltip ("Moves " + n.name + " so it rings with " + n.partnerName + ", which stays where it is");
            }
        }

        const auto range = page.getVisibleRange();
        const auto correctionOn = page.pitch->isCorrectionOn ({ range.getStart(), range.getEnd() });
        compare.setButtonText (correctionOn ? "Compare A/B" : "Hearing as played");
        setVariant (compare, correctionOn ? ButtonVariant::secondary : ButtonVariant::chipGold);
        compare.setEnabled (ready);
        apply.setButtonText (selecting ? juce::String ("Apply to selection") : juce::String ("Apply to all here"));
        apply.setEnabled (ready && ! considered.empty());

        for (int i = 0; i < fixButtons.size(); ++i)
            fixButtons[i]->setVisible (ready && i < (int) suggestions.size());

        loadDefaults();

        auto signature = caps + "|" + title + "|" + line + "|" + inTuneText + vibratoText + depthText + suggestCount + "|"
                       + juce::String ((int) ready) + juce::String ((int) correctionOn) + "|"
                       + (pureRef.note >= 0 ? pure.getButtonText() : juce::String());
        for (const auto& s : suggestions)
            signature << s.ref.source << ":" << s.ref.note << ":" << juce::roundToInt (s.deviationCents) << ";";

        if (signature != lastSignature)
        {
            lastSignature = signature;
            resized();
            repaint();
        }
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (palette::chrome);
        g.setColour (palette::hairline);
        g.fillRect (getLocalBounds().removeFromLeft (1));

        if (page.pitch == nullptr)
            return;

        drawCapsLabel (g, caps, capsArea);
        g.setColour (palette::text);
        g.setFont (Typography::display (34.0f));
        g.drawText (title, titleArea, juce::Justification::centredLeft, true);
        g.setColour (palette::textMuted);
        g.setFont (Typography::ui (13.0f));
        g.drawFittedText (line, lineArea, juce::Justification::topLeft, 2, 1.0f);

        if (! tilesArea.isEmpty())
        {
            const std::pair<juce::String, juce::String> tiles[] = { { "In tune", inTuneText }, { "Vibrato", vibratoText }, { "Depth", depthText } };
            auto r = tilesArea;
            const auto w = (r.getWidth() - 16) / 3;

            for (const auto& [label, value] : tiles)
            {
                auto tile = r.removeFromLeft (w);
                r.removeFromLeft (8);
                paintCard (g, tile.toFloat(), palette::raised, palette::line, 10.0f);
                tile = tile.reduced (10);
                g.setColour (palette::textSubtle);
                g.setFont (Typography::ui (11.0f));
                g.drawText (label, tile.removeFromTop (16), juce::Justification::centredLeft, false);
                // Shrinks to fit rather than cut off ("12 of 16" in a narrow tile)
                auto size = 20.0f;
                while (size > 13.0f && juce::GlyphArrangement::getStringWidth (Typography::numeric (size, Weight::light), value) > (float) tile.getWidth())
                    size -= 1.0f;

                g.setColour (palette::text);
                g.setFont (Typography::numeric (size, Weight::light));
                g.drawText (value, tile, juce::Justification::centredLeft, true);
            }
        }

        if (! suggestionsArea.isEmpty())
        {
            auto r = suggestionsArea;
            auto head = r.removeFromTop (18);
            drawCapsLabel (g, "Suggestions", head);
            g.setColour (palette::textSubtle);
            g.setFont (Typography::ui (11.0f));
            g.drawText (suggestCount, head, juce::Justification::centredRight, false);
            r.removeFromTop (4);

            const auto rate = page.pitch->getPitchSampleRate();

            for (const auto& s : suggestions)
            {
                auto row = r.removeFromTop (34);
                g.setColour (palette::divider);
                g.fillRect (row.withTop (row.getBottom() - 1));
                const auto colour = intonationColour (s.intonation, s.deviationCents);
                paintArrow (g, row.removeFromLeft (10).withSizeKeepingCentre (10, 10).toFloat(), s.intonation, s.deviationCents, colour);
                row.removeFromLeft (10);
                row.removeFromRight (48);   // Fix

                const auto amountText = juce::String (juce::roundToInt (std::abs (s.deviationCents))) + centSign + (s.deviationCents > 0 ? " sharp" : " flat");
                g.setFont (Typography::numeric (13.0f, Weight::semibold));
                g.setColour (colour);
                g.drawText (amountText, row.removeFromRight (82), juce::Justification::centredRight, false);

                g.setFont (Typography::ui (13.0f));
                g.setColour (palette::text);
                const auto nameWidth = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), s.name) + 2;
                g.drawText (s.name, row.removeFromLeft (nameWidth), juce::Justification::centredLeft, false);
                g.setColour (palette::textSubtle);
                g.drawText (dot.trimEnd() + " " + timeText (s.start, rate, 1), row, juce::Justification::centredLeft, true);
            }
        }

        const juce::String hints[] = { "How far each note moves toward its target.",
                                       "100% leaves your vibrato exactly as played.",
                                       "Evens out slow sagging or creeping within a note.",
                                       "Keeps shifts and slides between notes natural." };
        const juce::String labels[] = { "Correction amount", "Vibrato depth", "Flatten drift", "Transition smoothing" };
        const juce::String values[] = { juce::String ((int) amount.getValue()) + "%", juce::String ((int) vibrato.getValue()) + "%",
                                        juce::String ((int) drift.getValue()) + "%", juce::String ((int) smoothing.getValue()) + " ms" };
        int i = 0;

        for (auto* s : sliders())
        {
            if (! s->isVisible())
            {
                ++i;
                continue;
            }

            const auto labelRow = s->getBounds().translated (0, -24).withHeight (20);
            g.setFont (Typography::ui (13.0f));
            g.setColour (palette::textMuted);
            g.drawText (labels[i], labelRow, juce::Justification::centredLeft, false);
            g.setColour (palette::text);
            g.setFont (Typography::numeric (13.0f));
            g.drawText (values[i], labelRow, juce::Justification::centredRight, false);
            g.setColour (palette::textSubtle);
            g.setFont (Typography::ui (11.0f));
            g.drawText (hints[i], s->getBounds().translated (0, s->getHeight() + 2).withHeight (14), juce::Justification::centredLeft, true);
            ++i;
        }
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (20).withTrimmedLeft (1);
        const auto ready = page.status == PitchStatus::ready;

        capsArea = r.removeFromTop (16);
        r.removeFromTop (4);
        titleArea = r.removeFromTop (38);
        r.removeFromTop (2);
        lineArea = r.removeFromTop (36);
        r.removeFromTop (12);

        pure.setVisible (ready && pureRef.note >= 0);
        if (pure.isVisible())
        {
            pure.setBounds (r.removeFromTop (30));
            r.removeFromTop (14);
        }

        // Bottom up: the two actions, then the sliders above them
        auto buttons = r.removeFromBottom (38);
        compare.setBounds (buttons.removeFromLeft ((buttons.getWidth() - 8) / 2));
        buttons.removeFromLeft (8);
        apply.setBounds (buttons);
        r.removeFromBottom (18);

        tilesArea = suggestionsArea = {};

        if (ready)
        {
            tilesArea = r.removeFromTop (62);
            r.removeFromTop (18);
        }

        // Sliders: label 20, gap 4, slider 22, hint 16, gap 12
        constexpr int sliderBlock = 20 + 4 + 22 + 16 + 12;
        const auto slidersHeight = 4 * sliderBlock;
        const auto spaceForSuggestions = r.getHeight() - slidersHeight;
        const auto rowsShown = ready ? juce::jlimit (0, (int) suggestions.size(), (spaceForSuggestions - 22 - 12) / 34) : 0;

        if (ready && ! suggestCount.isEmpty())
        {
            suggestionsArea = r.removeFromTop (22 + rowsShown * 34);
            r.removeFromTop (12);

            for (int i = 0; i < fixButtons.size(); ++i)
            {
                fixButtons[i]->setVisible (i < rowsShown);
                fixButtons[i]->setBounds (suggestionsArea.getRight() - 44, suggestionsArea.getY() + 22 + i * 34 + 5, 44, 24);
            }
        }
        else
        {
            for (auto* b : fixButtons)
                b->setVisible (false);
        }

        for (auto* s : sliders())
        {
            const auto fits = r.getHeight() >= sliderBlock;
            s->setVisible (fits);
            if (! fits)
                continue;

            r.removeFromTop (24);
            s->setBounds (r.removeFromTop (22));
            r.removeFromTop (16 + 12);
        }
    }

private:
    std::array<juce::Slider*, 4> sliders() { return { &amount, &vibrato, &drift, &smoothing }; }

    void storeDefaults()
    {
        if (page.pitch != nullptr)
            page.pitch->setCorrectionDefaults (getCorrection());
        repaint();
    }

    PitchPage& page;
    juce::Slider amount, vibrato, drift, smoothing;
    juce::TextButton compare { "Compare A/B" }, apply { "Apply to selection" }, pure;
    juce::OwnedArray<juce::TextButton> fixButtons;
    bool updating = false;
    PitchNoteRef pureRef;            // the double-stop string "pure" moves (note -1 = none)
    double pureTargetCents = 0.0;

    std::vector<PitchNote> suggestions;
    juce::String caps, title, line, inTuneText, vibratoText, depthText, suggestCount, lastSignature;
    juce::Rectangle<int> capsArea, titleArea, lineArea, tilesArea, suggestionsArea;
};

//==============================================================================
PitchPage::PitchPage (ShellModel& m)
    : model (m), pitch (m.getPitchModel())
{
    setOpaque (true);

    styleCombo (trackBox, "Track");
    styleCombo (tuningBox, "Tuning");
    styleCombo (keyBox, "Key");
    styleCombo (referenceBox, "Reference A");
    trackBox.setTooltip ("The microphone whose comp you are tuning");
    tuningBox.setTooltip ("Adaptive places each note where a string player would: in tune with the key, the open strings and the notes around it");
    keyBox.setTooltip ("The key the targets are placed in");
    referenceBox.setTooltip ("The pitch of A4. The targets follow your tuning as you drift, starting from this");

    for (auto v : referenceChoices)
        referenceBox.addItem (juce::String (v) + " Hz", v);

    trackBox.onChange = [this] { if (pitch != nullptr && trackBox.getSelectedItemIndex() >= 0) { pitch->setPitchTrack (trackBox.getSelectedItemIndex()); refresh(); } };
    tuningBox.onChange = [this] { settingsChanged(); };
    keyBox.onChange = [this] { settingsChanged(); };
    referenceBox.onChange = [this] { settingsChanged(); };

    for (auto* c : { &trackBox, &tuningBox, &keyBox, &referenceBox })
        addAndMakeVisible (c);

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

    roll = std::make_unique<Roll> (*this);
    addAndMakeVisible (*roll);
    inspector = std::make_unique<Inspector> (*this);
    addAndMakeVisible (*inspector);

    setVariant (analyseButton, ButtonVariant::primary);
    analyseButton.onClick = [this]
    {
        if (pitch != nullptr)
            pitch->analysePitch ({ viewStart, viewEnd });
        refresh();
    };
    addChildComponent (analyseButton);

    transport.onCommand = [this] (TransportCommand c) { model.perform (c); refresh(); };
    addAndMakeVisible (transport);

    if (pitch != nullptr)
    {
        length = pitch->getPitchLength();
        viewEnd = length;
    }

    loadSettings();
    reload();
}

PitchPage::~PitchPage() = default;

void PitchPage::visibilityChanged()
{
    if (isVisible())
    {
        if (! viewChosen)
            chooseFirstView();

        startTimerHz (20);
        refresh();
    }
    else
    {
        stopTimer();
    }
}

/** A long session opens on a passage around the playhead rather than all of it. */
void PitchPage::chooseFirstView()
{
    if (pitch == nullptr)
        return;

    viewChosen = true;
    const auto rate = pitch->getPitchSampleRate();
    length = pitch->getPitchLength();

    if ((double) length > rate * 40.0)
    {
        const auto start = juce::jmax<juce::int64> (0, model.getTransportState().positionSamples - (juce::int64) (rate * 2.0));
        setVisibleRange (start, start + (juce::int64) (rate * 20.0));
    }
    else
    {
        zoomToFit();
    }
}

void PitchPage::setVisibleRange (juce::int64 start, juce::int64 end)
{
    const auto rate = pitch != nullptr ? pitch->getPitchSampleRate() : 48000.0;
    const auto limit = juce::jmax (length, (juce::int64) (rate * 10.0));
    auto span = juce::jlimit ((juce::int64) (rate * 0.5), limit, end - start);
    start = juce::jlimit ((juce::int64) 0, juce::jmax ((juce::int64) 0, limit - span), start);

    const auto wasFitting = fitting;
    fitting = start == 0 && span >= limit;

    if (start == viewStart && start + span == viewEnd && wasFitting == fitting)
        return;

    viewStart = start;
    viewEnd = start + span;
    roll->setView (viewStart, viewEnd);
    refresh();
    repaint();
}

void PitchPage::zoomBy (double factor, juce::int64 around)
{
    const auto span = (double) (viewEnd - viewStart);
    const auto newSpan = span * factor;
    const auto fraction = span > 0.0 ? (double) (around - viewStart) / span : 0.5;
    const auto start = (juce::int64) std::llround ((double) around - fraction * newSpan);
    setVisibleRange (start, start + (juce::int64) std::llround (newSpan));
}

void PitchPage::zoomToFit()
{
    setVisibleRange (0, juce::jmax (length, (juce::int64) ((pitch != nullptr ? pitch->getPitchSampleRate() : 48000.0) * 10.0)));
}

void PitchPage::selectNotes (const std::vector<PitchNoteRef>& refs)
{
    selection = std::set<PitchNoteRef> (refs.begin(), refs.end());
    selectionChanged();
}

void PitchPage::selectAllInView()
{
    selection.clear();
    for (const auto& n : notes)
        selection.insert (n.ref);
    selectionChanged();
}

void PitchPage::selectionChanged()
{
    inspector->update();
    roll->repaint();
}

std::vector<const PitchNote*> PitchPage::consideredNotes() const
{
    std::vector<const PitchNote*> result;
    for (const auto& n : notes)
        if (selection.empty() || selection.count (n.ref) > 0)
            result.push_back (&n);
    return result;
}

NoteCorrection PitchPage::getCorrection() const
{
    return inspector->getCorrection();
}

void PitchPage::correct (const std::vector<PitchNoteRef>& refs)
{
    if (pitch == nullptr || refs.empty())
        return;

    pitch->correctNotes (refs, getCorrection());
    refresh();
}

//==============================================================================
void PitchPage::loadSettings()
{
    if (pitch == nullptr)
        return;

    const auto tracks = pitch->getPitchTracks();
    juce::StringArray current;
    for (int i = 0; i < trackBox.getNumItems(); ++i)
        current.add (trackBox.getItemText (i));

    if (current != tracks)
    {
        trackBox.clear (juce::dontSendNotification);
        trackBox.addItemList (tracks, 1);
    }

    trackBox.setSelectedItemIndex (pitch->getPitchTrack(), juce::dontSendNotification);

    if (tuningBox.getNumItems() == 0)
        tuningBox.addItemList (pitch->getTuningNames(), 1);
    if (keyBox.getNumItems() == 0)
        keyBox.addItemList (pitch->getKeyNames(), 1);

    const auto s = pitch->getPitchSettings();
    tuningBox.setSelectedItemIndex (s.tuning, juce::dontSendNotification);
    keyBox.setSelectedItemIndex (s.key, juce::dontSendNotification);

    const auto hz = juce::roundToInt (s.referenceHz);
    if (referenceBox.indexOfItemId (hz) < 0)
        referenceBox.addItem (juce::String (hz) + " Hz", hz);
    referenceBox.setSelectedId (hz, juce::dontSendNotification);

    const auto showTracks = tracks.size() > 1;
    if (trackBox.isVisible() != showTracks)
    {
        trackBox.setVisible (showTracks);
        resized();
    }
}

void PitchPage::settingsChanged()
{
    if (pitch == nullptr)
        return;

    PitchSettings s;
    s.tuning = juce::jmax (0, tuningBox.getSelectedItemIndex());
    s.key = juce::jmax (0, keyBox.getSelectedItemIndex());
    s.referenceHz = referenceBox.getSelectedId() > 0 ? (double) referenceBox.getSelectedId() : 441.0;
    pitch->setPitchSettings (s);
    refresh();
}

void PitchPage::reload()
{
    if (pitch == nullptr)
        return;

    version = pitch->getPitchVersion();
    loadedStart = viewStart;
    loadedEnd = viewEnd;
    status = pitch->getPitchStatus ({ viewStart, viewEnd });
    sources = pitch->describePitchSources ({ viewStart, viewEnd });
    notes = status == PitchStatus::ready ? pitch->getPitchNotes ({ viewStart, viewEnd }) : std::vector<PitchNote>();

    loadSettings();
    analyseButton.setButtonText (status == PitchStatus::failed ? "Try again" : "Find the notes");
    analyseButton.setVisible (status == PitchStatus::notAnalysed || status == PitchStatus::failed);
    analyseButton.setEnabled (model.sessionHasFile());
    roll->reload();
    inspector->update();
    resized();
    repaint();
}

void PitchPage::refresh()
{
    if (pitch == nullptr)
        return;

    transportState = model.getTransportState();
    transport.setState (transportState);

    if (const auto newLength = pitch->getPitchLength(); newLength != length)
    {
        length = newLength;
        if (fitting || viewStart >= length)
            zoomToFit();
    }

    // Follow the playhead a page at a time while playing.
    if (transportState.playing && ! fitting && ! roll->isDragging()
         && (transportState.positionSamples > viewEnd || transportState.positionSamples < viewStart))
    {
        const auto span = viewEnd - viewStart;
        const auto start = transportState.positionSamples - span / 10;
        setVisibleRange (start, start + span);
    }

    const auto newStatus = pitch->getPitchStatus ({ viewStart, viewEnd });

    if (pitch->getPitchVersion() != version || viewStart != loadedStart || viewEnd != loadedEnd || newStatus != status)
    {
        if (! roll->isDragging())
            reload();
    }
    else if (status == PitchStatus::analysing)
    {
        roll->repaint();
    }

    // The notes are found the first time a take is shown (saved sessions only; once per view).
    if (status == PitchStatus::notAnalysed && isShowing() && model.sessionHasFile())
    {
        const auto key = juce::String (viewStart) + ":" + juce::String (viewEnd) + ":" + sources;
        if (key != autoAnalysedKey)
        {
            autoAnalysedKey = key;
            pitch->analysePitch ({ viewStart, viewEnd });
        }
    }

    roll->setPlayhead (transportState.positionSamples);
    roll->checkWaveform();
    inspector->update();
}

//==============================================================================
juce::String PitchPage::titleText() const
{
    const auto rate = pitch != nullptr ? pitch->getPitchSampleRate() : 48000.0;
    juce::String passage;

    if (auto* comp = model.getComp())
        passage = comp->getPassageName ((viewStart + viewEnd) / 2);

    if (passage.isEmpty())
        passage = fitting ? juce::String ("the whole session") : timeText (viewStart, rate, 0) + " to " + timeText (viewEnd, rate, 0);

    return "Intonation, " + passage;
}

juce::String PitchPage::subtitleText (const juce::Font& font, int width) const
{
    juce::String s;

    if (trackBox.isVisible() && trackBox.getSelectedItemIndex() >= 0)
        s << trackBox.getText() << " comp";
    else
        s << "Comp";

    if (status != PitchStatus::failed && sources.isNotEmpty())
        s << dot << sources;

    // The reminder about vibrato goes first when space is short
    const auto full = s + dot + "natural vibrato is kept unless you change it";
    return juce::GlyphArrangement::getStringWidthInt (font, full) <= width ? full : s;
}

void PitchPage::paint (juce::Graphics& g)
{
    g.fillAll (palette::ground);

    if (pitch == nullptr)
        return;

    auto r = getLocalBounds().withTrimmedRight (metrics::inspectorWidth).reduced (20, 0).withTrimmedTop (16);
    auto titleRow = r.removeFromTop (54);
    titleRow.setRight (juce::jmin (titleRow.getRight(), (trackBox.isVisible() ? trackBox.getX() : tuningBox.getX()) - 16));

    g.setColour (palette::text);
    g.setFont (Typography::display (30.0f));
    g.drawText (titleText(), titleRow.removeFromTop (34), juce::Justification::centredLeft, true);
    g.setColour (palette::textSubtle);
    g.setFont (Typography::ui (13.0f));
    g.drawText (subtitleText (g.getCurrentFont(), titleRow.getWidth()), titleRow, juce::Justification::centredLeft, true);

    // Labels over the header controls
    g.setFont (Typography::ui (11.0f));
    for (auto* c : { &trackBox, &tuningBox, &keyBox, &referenceBox })
        if (c->isVisible())
            g.drawText (c->getTitle(), c->getX(), c->getY() - 17, c->getWidth(), 14, juce::Justification::centredLeft, false);

    // Legend under the card
    auto legend = roll->getBounds().withY (roll->getBottom() + 10).withHeight (20);
    g.setFont (Typography::ui (12.0f));

    auto item = [&] (int swatchWidth, std::function<void (juce::Rectangle<float>)> swatch, const juce::String& text)
    {
        const auto tw = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), text);
        if (swatchWidth + 8 + tw > legend.getWidth())
            return;

        swatch (legend.removeFromLeft (swatchWidth).toFloat());
        legend.removeFromLeft (8);
        g.setColour (palette::textSubtle);
        g.drawText (text, legend.removeFromLeft (tw), juce::Justification::centredLeft, false);
        legend.removeFromLeft (22);
    };

    // The key hint sits on the right, if there is room for everything
    const auto hint = juce::String ("Drag a note to retarget") + dot + "Double-click to reset it";
    const auto hintWidth = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), hint);
    if (legend.getWidth() > 760 + hintWidth)
    {
        g.setColour (palette::textSubtle);
        g.drawText (hint, legend.removeFromRight (hintWidth), juce::Justification::centredRight, false);
    }

    item (18, [&] (juce::Rectangle<float> s) { g.setColour (palette::text.withAlpha (0.6f)); g.fillRect (s.withSizeKeepingCentre (18.0f, 2.0f)); }, "As played");
    item (18, [&] (juce::Rectangle<float> s) { g.setColour (palette::brass); g.fillRect (s.withSizeKeepingCentre (18.0f, 2.0f)); }, "Corrected");
    item (18, [&] (juce::Rectangle<float> s)
    {
        const float dashes[] = { 4.0f, 3.0f };
        g.setColour (palette::brass);
        g.drawDashedLine ({ s.getX(), s.getCentreY(), s.getRight(), s.getCentreY() }, dashes, 2, 1.5f);
    }, "Target pitch");
    item (10, [&] (juce::Rectangle<float> s) { paintArrow (g, s.withSizeKeepingCentre (10.0f, 10.0f), Intonation::clearlyOut, 1.0, palette::sharp); }, "Sharp");
    item (10, [&] (juce::Rectangle<float> s) { paintArrow (g, s.withSizeKeepingCentre (10.0f, 10.0f), Intonation::clearlyOut, -1.0, palette::flat); }, "Flat" + dot + "arrows point toward the target");
}

void PitchPage::resized()
{
    auto r = getLocalBounds();
    inspector->setBounds (r.removeFromRight (metrics::inspectorWidth));
    r = r.reduced (20, 0).withTrimmedTop (16);

    auto titleRow = r.removeFromTop (54);
    auto controls = titleRow.removeFromBottom (32);

    zoomIn.setBounds (controls.removeFromRight (40));
    controls.removeFromRight (4);
    zoomFit.setBounds (controls.removeFromRight (48));
    controls.removeFromRight (4);
    zoomOut.setBounds (controls.removeFromRight (40));
    controls.removeFromRight (16);

    referenceBox.setBounds (controls.removeFromRight (100));
    controls.removeFromRight (10);
    keyBox.setBounds (controls.removeFromRight (170));
    controls.removeFromRight (10);
    tuningBox.setBounds (controls.removeFromRight (230));
    controls.removeFromRight (10);

    if (trackBox.isVisible())
        trackBox.setBounds (controls.removeFromRight (130));

    r.removeFromTop (14);
    transport.setBounds (r.removeFromBottom (metrics::transportHeight));
    r.removeFromBottom (10);
    r.removeFromBottom (30);   // legend
    roll->setBounds (r);

    const auto lanes = roll->getLanes() + roll->getPosition();
    analyseButton.setBounds (lanes.getCentreX() - 80, lanes.getCentreY() + 40, 160, 38);
}

} // namespace fermata::ui
