#include "PracticePage.h"
#include "MainShell.h"

#include <cmath>

namespace fermata::ui
{

namespace
{
    const juce::String dot (juce::CharPointer_UTF8 (" \xc2\xb7 "));
    const juce::String centSign (juce::CharPointer_UTF8 ("\xc2\xa2"));
    const juce::String plusMinus (juce::CharPointer_UTF8 ("\xc2\xb1"));
    const juce::String minusSign (juce::CharPointer_UTF8 ("\xe2\x88\x92"));
    const juce::String ellipsis (juce::CharPointer_UTF8 ("\xe2\x80\xa6"));

    constexpr float pageGap = 18.0f;
    constexpr int stripHeight = 74;
    constexpr int maxWorkCards = 5;

    constexpr int referenceChoices[] = { 415, 430, 432, 435, 436, 437, 438, 439, 440, 441, 442, 443, 444, 445, 446 };

    /** "+14¢", "-9¢" (with a real minus). */
    juce::String centsLabel (double cents)
    {
        const auto r = juce::roundToInt (cents);
        return (r > 0 ? juce::String ("+") : r < 0 ? minusSign : juce::String()) + juce::String (std::abs (r)) + centSign;
    }

    juce::String signedCentsText (double cents)
    {
        const auto r = juce::roundToInt (cents);
        return juce::String (std::abs (r)) + (std::abs (r) == 1 ? " cent " : " cents ") + (r > 0 ? "sharp" : "flat");
    }

    juce::String percentText (double share)
    {
        return juce::String (juce::roundToInt (share * 100.0)) + "%";
    }

    juce::String noteName (const ScoreNoteView& n)
    {
        juce::String name = juce::String::charToString ((juce::juce_wchar) n.step);
        if (n.alter > 0)      name << juce::String::repeatedString ("#", n.alter);
        else if (n.alter < 0) name << juce::String::repeatedString ("b", -n.alter);
        return name + juce::String (n.octave);
    }

    juce::TextLayout wrapped (const juce::String& text, const juce::Font& font, juce::Colour colour, float width, float lineGap = 3.0f)
    {
        juce::AttributedString s;
        s.setText (text);
        s.setFont (font);
        s.setColour (colour);
        s.setLineSpacing (lineGap);
        s.setWordWrap (juce::AttributedString::byWord);
        juce::TextLayout layout;
        layout.createLayout (s, juce::jmax (10.0f, width));
        return layout;
    }

    int wrappedHeight (const juce::String& text, const juce::Font& font, float width, float lineGap = 3.0f)
    {
        return text.isEmpty() ? 0 : (int) std::ceil (wrapped (text, font, palette::text, width, lineGap).getHeight());
    }

    /** Arrows point toward the target: down when sharp, up when flat. */
    void paintArrow (juce::Graphics& g, juce::Rectangle<float> box, double deviation, juce::Colour colour)
    {
        juce::Path p;
        const auto x = box.getX(), y = box.getY(), w = box.getWidth(), h = box.getHeight();

        if (deviation > 0.0)
            p.addTriangle (x + 0.1f * w, y + 0.2f * h, x + 0.9f * w, y + 0.2f * h, x + 0.5f * w, y + 0.9f * h);
        else
            p.addTriangle (x + 0.1f * w, y + 0.8f * h, x + 0.9f * w, y + 0.8f * h, x + 0.5f * w, y + 0.1f * h);

        g.setColour (colour);
        g.fillPath (p);
    }

    void styleCombo (juce::ComboBox& box, const juce::String& title)
    {
        box.setTitle (title);
        box.setColour (juce::ComboBox::backgroundColourId, palette::raised);
        box.setColour (juce::ComboBox::outlineColourId, palette::line);
        box.setColour (juce::ComboBox::textColourId, palette::text);
    }

    bool isWork (const PracticeFindingView& f)
    {
        return ! f.informational && ! f.possiblyExpressive && f.kind != "progress";
    }

    bool hasDirection (const PracticeFindingView& f)
    {
        return f.kind != "wrong-notes" && std::abs (f.meanCents) >= 3.0;
    }
}

//==============================================================================
/** The paper: the score's pages side by side, notes coloured by how they were played. */
class PracticePage::ScoreView : public juce::Component
{
public:
    explicit ScoreView (PracticePage& p) : page (p)
    {
        setMouseClickGrabsKeyboardFocus (false);
        setVariant (importButton, ButtonVariant::primary);
        importButton.onClick = [this] { page.chooseScore(); };
        addChildComponent (importButton);
    }

    int getPagesShown() const noexcept { return shown; }

    juce::AffineTransform transformFor (int slot) const
    {
        const auto w = score::pageWidth * pageScale, h = score::pageHeight * pageScale;
        const auto total = (float) shown * w + (float) (shown - 1) * pageGap;
        const auto x0 = std::round (((float) getWidth() - total) * 0.5f + (float) slot * (w + pageGap));
        const auto y0 = std::round (((float) getHeight() - h) * 0.5f);
        return juce::AffineTransform::scale (pageScale).translated (x0, y0);
    }

    /** The note under a point, or -1. */
    int noteAt (juce::Point<float> pos) const
    {
        if (! hasPages())
            return -1;

        int best = -1;
        float bestDistance = 0.0f;

        for (int slot = 0; slot < shown; ++slot)
        {
            const auto pageIndex = page.firstPage + slot;
            if (pageIndex >= (int) page.layout.pages.size())
                break;

            const auto q = pos.transformedBy (transformFor (slot).inverted());
            for (auto si : page.layout.pages[(size_t) pageIndex].systems)
            {
                const auto& sys = page.layout.systems[(size_t) si];
                if (q.y < sys.top - 8.0f * sys.space || q.y > sys.bottom() + 8.0f * sys.space)
                    continue;

                for (const auto& h : sys.heads)
                {
                    const auto d = juce::Point<float> (h.x, h.y).getDistanceFrom (q);
                    if (d < 1.6f * sys.space && (best < 0 || d < bestDistance))
                    {
                        best = h.note;
                        bestDistance = d;
                    }
                }
            }
        }

        return best;
    }

    /** Where a note's head is, on screen (within this component). */
    juce::Rectangle<float> headBounds (int note, juce::Rectangle<float>* systemArea = nullptr) const
    {
        const auto [si, hi] = juce::isPositiveAndBelow (note, (int) page.layout.headOfNote.size())
                                ? page.layout.headOfNote[(size_t) note] : std::pair<int, int> { -1, -1 };
        if (si < 0)
            return {};

        const auto& sys = page.layout.systems[(size_t) si];
        const auto slot = sys.page - page.firstPage;
        if (slot < 0 || slot >= shown)
            return {};

        const auto t = transformFor (slot);
        const auto& h = sys.heads[(size_t) hi];

        if (systemArea != nullptr)
            *systemArea = juce::Rectangle<float> (sys.left, sys.top - 4.0f * sys.space, sys.right - sys.left, 12.0f * sys.space).transformedBy (t);

        return juce::Rectangle<float> (h.x - sys.space, h.y - sys.space, 2.0f * sys.space, 2.0f * sys.space).transformedBy (t);
    }

    void resized() override
    {
        auto area = getLocalBounds().toFloat().reduced (24.0f, 18.0f);
        auto scale = juce::jmin (area.getHeight() / score::pageHeight, 1.5f);
        auto count = (int) std::floor ((area.getWidth() + pageGap) / (score::pageWidth * scale + pageGap));

        if (count < 1)
        {
            count = 1;
            scale = juce::jmin (scale, area.getWidth() / score::pageWidth);
        }

        pageScale = juce::jmax (0.1f, scale);
        shown = juce::jlimit (1, 2, count);
        page.pagesShown = shown;

        importButton.setBounds (getLocalBounds().withSizeKeepingCentre (200, 40).translated (0, 64));
    }

    void update()
    {
        const auto empty = ! hasPages();
        importButton.setVisible (empty && page.status != PracticeStatus::unavailable);
        importButton.setButtonText (page.status == PracticeStatus::scoreUnreadable ? "Import another score" + ellipsis : "Import a score" + ellipsis);
        repaint();
    }

    bool hasPages() const
    {
        return ! page.layout.pages.empty() && page.status != PracticeStatus::unavailable
            && page.status != PracticeStatus::noScore && page.status != PracticeStatus::scoreUnreadable;
    }

    void paint (juce::Graphics& g) override
    {
        paintCard (g, getLocalBounds().toFloat());

        if (! hasPages())
        {
            paintEmpty (g);
            return;
        }

        for (int slot = 0; slot < shown; ++slot)
        {
            const auto pageIndex = page.firstPage + slot;
            if (pageIndex >= (int) page.layout.pages.size())
                break;

            const auto t = transformFor (slot);
            const auto sheet = juce::Rectangle<float> (0.0f, 0.0f, score::pageWidth, score::pageHeight).transformedBy (t);
            juce::DropShadow (juce::Colours::black.withAlpha (0.55f), 40, { 0, 18 }).drawForRectangle (g, sheet.toNearestInt());

            juce::Graphics::ScopedSaveState state (g);
            g.addTransform (t);
            score::paintPage (g, page.layout, pageIndex, page.scoreTitle,
                              [this] (int note) { return page.headColour (note); },
                              [&] { paintUnderlay (g, pageIndex); });
            paintMarks (g, pageIndex);
        }

        if (page.status == PracticeStatus::analysing && page.practice != nullptr)
            paintProgress (g, page.practice->getPracticeProgress());

        paintPopoverShadow (g);
    }

    /** The note card's shadow (the card itself is a child, painted over this). */
    void paintPopoverShadow (juce::Graphics&);

    void mouseMove (const juce::MouseEvent& e) override
    {
        const auto note = noteAt (e.position);
        setMouseCursor (note >= 0 ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
    }

    void mouseDown (const juce::MouseEvent&) override
    {
        page.grabKeyboardFocus();
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mouseWasDraggedSinceMouseDown())
            return;

        const auto note = noteAt (e.position);
        page.openNote (note == page.openedNote ? -1 : note);
    }

    void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w) override
    {
        wheel += w.deltaY + w.deltaX;

        if (std::abs (wheel) > 0.35f)
        {
            page.showPage (page.firstPage + (wheel < 0.0f ? page.pagesShown : -page.pagesShown));
            wheel = 0.0f;
        }
    }

private:
    void paintEmpty (juce::Graphics& g)
    {
        auto r = getLocalBounds().reduced (40).withSizeKeepingCentre (juce::jmin (460, getWidth() - 80), 140).translated (0, -30);
        juce::String title = "Bring the music";
        juce::String body = "Import the piece as MusicXML (.musicxml, .xml or .mxl); MuseScore, Dorico, Sibelius and Finale all export it. "
                            "Then record yourself and Fermata follows your playing through the score, showing how every note sat.";

        if (page.status == PracticeStatus::unavailable)
        {
            title = "Practice";
            body = "The practice view isn't part of this build.";
        }
        else if (page.status == PracticeStatus::scoreUnreadable)
        {
            title = "Fermata couldn't read this score";
            body = page.practice != nullptr ? page.practice->getPracticeError() : juce::String();
        }

        g.setColour (palette::text);
        g.setFont (Typography::display (28.0f));
        g.drawText (title, r.removeFromTop (40), juce::Justification::centred, true);
        r.removeFromTop (6);
        wrappedCentred (g, body, r.toFloat());
    }

    static void wrappedCentred (juce::Graphics& g, const juce::String& text, juce::Rectangle<float> area)
    {
        juce::AttributedString s;
        s.setText (text);
        s.setFont (Typography::ui (13.0f));
        s.setColour (palette::textMuted);
        s.setLineSpacing (4.0f);
        s.setJustification (juce::Justification::centredTop);
        s.setWordWrap (juce::AttributedString::byWord);
        juce::TextLayout layout;
        layout.createLayout (s, area.getWidth());
        layout.draw (g, area);
    }

    /** Under the notes: the note playing now, and the notes of the finding shown. */
    void paintUnderlay (juce::Graphics& g, int pageIndex)
    {
        for (auto si : page.layout.pages[(size_t) pageIndex].systems)
        {
            const auto& sys = page.layout.systems[(size_t) si];
            const auto s = sys.space;

            for (const auto& h : sys.heads)
            {
                if (h.note == page.playingNote)
                {
                    const auto box = juce::Rectangle<float> (h.x - 1.1f * s, sys.top - 2.8f * s, 2.2f * s, 9.6f * s);
                    g.setColour (palette::brass.withAlpha (0.28f));
                    g.fillRoundedRectangle (box, 0.5f * s);
                    g.setColour (paper::mark.withAlpha (0.6f));
                    g.drawRoundedRectangle (box, 0.5f * s, 0.15f * s);
                }

                if (page.highlighted.count (h.note) > 0)
                {
                    g.setColour (palette::brass.withAlpha (0.55f));
                    g.fillEllipse (h.x - 1.5f * s, h.y - 1.5f * s, 3.0f * s, 3.0f * s);
                }
            }
        }
    }

    /** Over the notes: arrows and cents for the notes out of tune, rings for wrong notes and the open note. */
    void paintMarks (juce::Graphics& g, int pageIndex)
    {
        for (auto si : page.layout.pages[(size_t) pageIndex].systems)
        {
            const auto& sys = page.layout.systems[(size_t) si];
            const auto s = sys.space;
            std::vector<const score::Head*> out;

            for (const auto& h : sys.heads)
            {
                const auto& n = page.notes[(size_t) h.note];

                if (page.status == PracticeStatus::ready && n.wrongNote)
                {
                    g.setColour (paper::wrong);
                    const float dashes[] = { 0.5f * s, 0.35f * s };
                    juce::Path ring;
                    ring.addEllipse (h.x - 1.2f * s, h.y - 1.2f * s, 2.4f * s, 2.4f * s);
                    juce::Path dashed;
                    juce::PathStrokeType (0.18f * s).createDashedStroke (dashed, ring, dashes, 2);
                    g.fillPath (dashed);
                }

                if (page.isOut (n))
                    out.push_back (&h);
            }

            std::sort (out.begin(), out.end(), [this] (auto* a, auto* b)
            {
                return std::abs (page.notes[(size_t) a->note].deviationCents) > std::abs (page.notes[(size_t) b->note].deviationCents);
            });

            const auto font = Typography::numeric (1.55f * s, Weight::semibold);
            std::vector<juce::Range<float>> labelled;

            for (const auto* h : out)
            {
                const auto& n = page.notes[(size_t) h->note];
                const auto colour = n.deviationCents > 0.0 ? paper::sharp : paper::flat;
                const auto arrowY = juce::jmin (sys.top, h->y - 1.2f * s) - 1.7f * s;
                paintArrow (g, juce::Rectangle<float> (h->x - 0.6f * s, arrowY - 0.55f * s, 1.2f * s, 1.1f * s), n.deviationCents, colour);

                const auto text = juce::String (n.deviationCents > 0.0 ? "+" : minusSign) + juce::String (std::abs (juce::roundToInt (n.deviationCents)));
                const auto w = juce::GlyphArrangement::getStringWidth (font, text);
                const auto span = juce::Range<float> (h->x - w * 0.5f - 0.3f * s, h->x + w * 0.5f + 0.3f * s);

                if (std::any_of (labelled.begin(), labelled.end(), [&] (auto r) { return r.intersects (span); }))
                    continue;

                labelled.push_back (span);
                g.setColour (colour);
                g.setFont (font);
                g.drawText (text, juce::Rectangle<float> (h->x - w, arrowY - 2.45f * s, 2.0f * w, 1.7f * s), juce::Justification::centredBottom, false);
            }

            for (const auto& h : sys.heads)
                if (h.note == page.openedNote)
                {
                    g.setColour (paper::mark);
                    g.drawEllipse (h.x - 1.25f * s, h.y - 1.25f * s, 2.5f * s, 2.5f * s, 0.24f * s);
                }
        }
    }

    void paintProgress (juce::Graphics& g, float progress)
    {
        const auto text = "Following the score" + dot + juce::String (juce::roundToInt (progress * 100.0f)) + "%";
        const auto font = Typography::ui (12.0f, Weight::medium);
        const auto w = juce::GlyphArrangement::getStringWidthInt (font, text) + 40;
        auto chip = juce::Rectangle<float> ((float) (getWidth() - w) * 0.5f, 14.0f, (float) w, 34.0f);

        g.setColour (palette::popover.withAlpha (0.96f));
        g.fillRoundedRectangle (chip, 10.0f);
        g.setColour (palette::lineStrong);
        g.drawRoundedRectangle (chip, 10.0f, 1.0f);

        g.setColour (palette::text);
        g.setFont (font);
        g.drawText (text, chip.withTrimmedBottom (6.0f), juce::Justification::centred, false);

        auto bar = chip.reduced (16.0f, 0.0f).removeFromBottom (8.0f).withHeight (2.0f);
        g.setColour (palette::control);
        g.fillRect (bar);
        g.setColour (palette::brass);
        g.fillRect (bar.withWidth (bar.getWidth() * juce::jlimit (0.0f, 1.0f, progress)));
    }

    PracticePage& page;
    juce::TextButton importButton;
    float pageScale = 1.0f, wheel = 0.0f;
    int shown = 1;
};

//==============================================================================
/** A note's card on the score: how it was played, and listening to it. */
class PracticePage::NotePopover : public juce::Component
{
public:
    explicit NotePopover (PracticePage& p) : page (p)
    {
        hear.setTooltip ("Plays the note as you played it, with a moment either side");
        loop.setTooltip ("Loops the bar from this take");
        hear.onClick = [this] { page.hearNote (note); };
        loop.onClick = [this]
        {
            if (juce::isPositiveAndBelow (note, (int) page.notes.size()))
                page.loopBars (page.notes[(size_t) note].measure, page.notes[(size_t) note].measure);
        };

        for (auto* b : { &hear, &loop })
        {
            b->setMouseClickGrabsKeyboardFocus (false);
            setVariant (*b, ButtonVariant::secondary);
            addAndMakeVisible (b);
        }

        setInterceptsMouseClicks (true, true);
    }

    void show (int noteIndex)
    {
        note = noteIndex;
        const auto& n = page.notes[(size_t) note];
        const auto ready = page.status == PracticeStatus::ready;

        title = noteName (n) + " in bar " + page.barLabel (n.measure);
        cents.clear();
        colour = palette::textSubtle;

        if (! ready)
            body = "Record a take and Fermata will show how this note sat.";
        else if (n.wrongNote)
            body = "A different note was played here.";
        else if (n.missed || n.timesPlayed == 0)
            body = "Not played in this take.";
        else if (! n.judged || n.intonation == Intonation::uncertain)
            body = "Too short or too unsteady to judge.";
        else
        {
            cents = centsLabel (n.deviationCents);

            if (n.intonation == Intonation::inTune)
            {
                colour = palette::inTune;
                body = std::abs (n.deviationCents) < 1.0 ? juce::String ("In tune.") : "In tune, " + signedCentsText (n.deviationCents) + ".";
            }
            else
            {
                colour = n.deviationCents > 0.0 ? palette::sharp : palette::flat;
                body = n.deviationCents > 0.0 ? juce::String ("Sharp: play it a little lower.") : juce::String ("Flat: play it a little higher.");

                if (n.possiblyExpressive)
                    body << " It fits an expressive intonation, so it may be intended.";
                else if (n.detail.isNotEmpty())
                    body << " Part of a pattern: " << n.detail << ".";
            }

            if (n.timesPlayed > 1)
                body << " Played " << n.timesPlayed << " times; this is the latest.";
        }

        hear.setEnabled (ready && ! n.audio.isEmpty());
        loop.setEnabled (ready && ! page.practice->getBarsAudio (n.measure, n.measure).isEmpty());
        icon = ready && n.judged && n.intonation != Intonation::inTune && n.intonation != Intonation::uncertain && ! n.wrongNote;
        deviation = n.deviationCents;

        setSize (272, 14 + 20 + 8 + wrappedHeight (body, Typography::ui (12.0f), 244.0f) + 12 + 30 + 14);
        repaint();
    }

    int getNote() const noexcept { return note; }

    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (1.0f);
        g.setColour (palette::popover);
        g.fillRoundedRectangle (r, 12.0f);
        g.setColour (palette::lineStrong);
        g.drawRoundedRectangle (r, 12.0f, 1.0f);

        auto c = getLocalBounds().reduced (14);
        auto row = c.removeFromTop (20);

        if (icon)
        {
            paintArrow (g, row.removeFromLeft (10).toFloat().withSizeKeepingCentre (10.0f, 10.0f), deviation, colour);
            row.removeFromLeft (8);
        }

        if (cents.isNotEmpty())
        {
            g.setColour (colour);
            g.setFont (Typography::numeric (13.0f, Weight::semibold));
            g.drawText (cents, row.removeFromRight (60), juce::Justification::centredRight, false);
        }

        g.setColour (palette::text);
        g.setFont (Typography::ui (13.0f, Weight::medium));
        g.drawText (title, row, juce::Justification::centredLeft, true);

        c.removeFromTop (8);
        const auto h = wrappedHeight (body, Typography::ui (12.0f), (float) c.getWidth());
        wrapped (body, Typography::ui (12.0f), palette::textMuted, (float) c.getWidth()).draw (g, c.removeFromTop (h).toFloat());
    }

    void resized() override
    {
        auto c = getLocalBounds().reduced (14).removeFromBottom (30);
        const auto w = (c.getWidth() - 6) / 2;
        hear.setBounds (c.removeFromLeft (w));
        c.removeFromLeft (6);
        loop.setBounds (c);
    }

private:
    PracticePage& page;
    juce::TextButton hear { "Hear it" }, loop { "Loop bar" };
    int note = -1;
    juce::String title, cents, body;
    juce::Colour colour;
    bool icon = false;
    double deviation = 0.0;
};

void PracticePage::ScoreView::paintPopoverShadow (juce::Graphics& g)
{
    if (page.popover != nullptr && page.popover->isVisible())
        juce::DropShadow (juce::Colours::black.withAlpha (0.5f), 30, { 0, 14 }).drawForRectangle (g, page.popover->getBounds().reduced (6));
}

//==============================================================================
/** Page thumbnails, each with a bar saying how that page went; and the legend. */
class PracticePage::PageStrip : public juce::Component,
                                 public juce::SettableTooltipClient
{
public:
    explicit PageStrip (PracticePage& p) : page (p)
    {
        setMouseClickGrabsKeyboardFocus (false);
    }

    void update()
    {
        const auto pages = (int) page.layout.pages.size();
        heat.assign ((size_t) pages, palette::notPlayed);
        played.assign ((size_t) pages, false);
        toReview.assign ((size_t) pages, 0);

        if (page.status == PracticeStatus::ready)
        {
            std::vector<int> judged ((size_t) pages, 0);

            for (size_t i = 0; i < page.notes.size(); ++i)
            {
                const auto pi = page.layout.pageOfNote ((int) i);
                const auto& n = page.notes[i];
                if (pi < 0)
                    continue;

                if (n.timesPlayed > 0)
                    played[(size_t) pi] = true;

                if (n.judged && n.intonation != Intonation::uncertain)
                {
                    ++judged[(size_t) pi];
                    if (page.isOut (n))
                        ++toReview[(size_t) pi];
                }
            }

            for (int pi = 0; pi < pages; ++pi)
            {
                if (judged[(size_t) pi] == 0)
                    continue;

                const auto share = (double) toReview[(size_t) pi] / (double) judged[(size_t) pi];
                heat[(size_t) pi] = share <= 0.12 ? palette::signal : share <= 0.25 ? palette::caution : palette::sharp;
            }
        }

        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        if (page.layout.pages.empty())
            return;

        thumbs.clear();
        auto r = getLocalBounds();
        const auto legendWidth = paintLegend (g, r);
        r.removeFromRight (legendWidth + 24);

        const auto pages = (int) page.layout.pages.size();
        const auto fit = juce::jmax (1, (r.getWidth() + 10) / 50);
        auto first = 0;
        if (pages > fit)
            first = juce::jlimit (0, pages - fit, page.firstPage - fit / 2 + 1);

        for (int pi = first; pi < juce::jmin (pages, first + fit); ++pi)
        {
            auto cell = r.removeFromLeft (40);
            r.removeFromLeft (10);
            const auto sheet = juce::Rectangle<float> ((float) cell.getX(), (float) cell.getBottom() - 70.0f, 40.0f, 52.0f);
            thumbs.push_back ({ pi, cell.withTop ((int) sheet.getY()) });

            const auto shownNow = pi >= page.firstPage && pi < page.firstPage + page.pagesShown;
            const auto dim = page.status == PracticeStatus::ready && ! played[(size_t) pi];

            g.setColour (palette::thumbPaper.withAlpha (dim ? 0.45f : 1.0f));
            g.fillRoundedRectangle (sheet, 3.0f);

            // A few faint staff lines so it reads as a page
            g.setColour (palette::thumbLine.withAlpha (dim ? 0.45f : 1.0f));
            for (int line = 0; line < 6; ++line)
                g.fillRect (juce::Rectangle<float> (sheet.getX() + 6.0f, sheet.getY() + 8.0f + (float) line * 5.5f, 28.0f, 1.0f));

            if (page.status == PracticeStatus::ready)
            {
                g.setColour (heat[(size_t) pi]);
                g.fillRoundedRectangle (juce::Rectangle<float> (sheet.getCentreX() - 14.0f, sheet.getBottom() - 8.0f, 28.0f, 4.0f), 2.0f);
            }

            if (shownNow)
            {
                g.setColour (palette::brass);
                g.drawRoundedRectangle (sheet.expanded (3.0f), 4.0f, 1.5f);
            }

            g.setColour (shownNow ? palette::text : palette::textSubtle);
            g.setFont (Typography::numeric (11.0f));
            g.drawText (juce::String (page.layout.pages[(size_t) pi].number), juce::Rectangle<float> (sheet.getX() - 6.0f, sheet.getBottom() + 4.0f, 52.0f, 14.0f),
                        juce::Justification::centred, false);
        }
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        for (const auto& [pi, area] : thumbs)
            if (area.expanded (4).contains (e.getPosition()))
            {
                // A page already in the spread stays where it is
                if (pi < page.firstPage || pi >= page.firstPage + page.pagesShown)
                    page.showPage (pi);
                return;
            }
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        bool over = false;
        for (const auto& t : thumbs)
            over = over || t.second.expanded (4).contains (e.getPosition());
        setMouseCursor (over ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);

        juce::String tip;
        for (const auto& [pi, area] : thumbs)
            if (area.expanded (4).contains (e.getPosition()))
                tip = "Page " + juce::String (page.layout.pages[(size_t) pi].number)
                    + (page.status == PracticeStatus::ready ? dot + juce::String (toReview[(size_t) pi]) + (toReview[(size_t) pi] == 1 ? " note" : " notes") + " to review"
                                                            : juce::String());
        setTooltip (tip);
    }

private:
    /** Draws the legend on the right; returns its width. */
    int paintLegend (juce::Graphics& g, juce::Rectangle<int> r)
    {
        struct Item { int kind; juce::String text; };
        const Item items[] = { { 0, "In tune" }, { 1, "Sharp, play lower" }, { 2, "Flat, play higher" }, { 3, "Not judged" }, { 4, "Wrong note" } };
        const auto font = Typography::ui (12.0f);

        int total = 0;
        for (const auto& it : items)
            total += 10 + 6 + juce::GlyphArrangement::getStringWidthInt (font, it.text) + 14;
        total -= 14;

        if (total > r.getWidth() / 2)
            return 0;

        auto x = r.getRight() - total;
        const auto cy = (float) r.getCentreY() - 6.0f;
        g.setFont (font);

        for (const auto& it : items)
        {
            const auto sw = juce::Rectangle<float> ((float) x, cy - 5.0f, 10.0f, 10.0f);

            switch (it.kind)
            {
                case 0:
                    g.setColour (paper::ink);
                    g.fillEllipse (sw.reduced (0.5f));
                    g.setColour (paper::rim);
                    g.drawEllipse (sw.reduced (0.5f), 1.0f);
                    break;
                case 1: paintArrow (g, sw, 1.0, palette::sharp); break;
                case 2: paintArrow (g, sw, -1.0, palette::flat); break;
                case 3:
                    g.setColour (paper::grey);
                    g.fillEllipse (sw.reduced (0.5f));
                    break;
                default:
                {
                    const float dashes[] = { 2.0f, 1.5f };
                    juce::Path ring, dashed;
                    ring.addEllipse (sw.reduced (0.5f));
                    juce::PathStrokeType (1.2f).createDashedStroke (dashed, ring, dashes, 2);
                    g.setColour (palette::wrongNote);
                    g.fillPath (dashed);
                    break;
                }
            }

            x += 16;
            const auto tw = juce::GlyphArrangement::getStringWidthInt (font, it.text);
            g.setColour (palette::textMuted);
            g.drawText (it.text, x, (int) cy - 8, tw + 2, 16, juce::Justification::centredLeft, false);
            x += tw + 14;
        }

        return total;
    }

    PracticePage& page;
    std::vector<juce::Colour> heat;
    std::vector<bool> played;
    std::vector<int> toReview;
    std::vector<std::pair<int, juce::Rectangle<int>>> thumbs;
};

//==============================================================================
/** One thing to work on: what, the evidence, what to practise; shows its notes and loops its bars. */
class PracticePage::FindingCard : public juce::Component
{
public:
    FindingCard (PracticePage& p, int i) : page (p), index (i)
    {
        for (auto* b : { &showButton, &loopButton })
        {
            b->setMouseClickGrabsKeyboardFocus (false);
            setVariant (*b, ButtonVariant::quiet);
            b->setColour (juce::TextButton::textColourOffId, palette::brass);
            addAndMakeVisible (b);
        }

        showButton.onClick = [this] { page.showFinding (page.selectedFinding == index ? -1 : index); };
        loopButton.onClick = [this]
        {
            const auto& f = page.findings[(size_t) index];
            page.loopBars (f.loopFrom, f.loopTo);
        };
    }

    int layoutFor (int width)
    {
        const auto& f = page.findings[(size_t) index];
        const auto inner = (float) (width - 28);
        showButton.setButtonText (page.selectedFinding == index ? juce::String ("Hide the notes")
                                  : "Show the " + (f.scoreNotes.size() == 1 ? juce::String ("note") : juce::String ((int) f.scoreNotes.size()) + " notes"));
        showButton.setVisible (! f.scoreNotes.empty());
        loopButton.setButtonText ("Loop " + (f.loopLabel.isNotEmpty() ? f.loopLabel : juce::String ("the bars")));
        loopButton.setVisible (f.loopFrom >= 0 && f.loopTo >= f.loopFrom && page.status == PracticeStatus::ready);

        auto h = 12 + titleHeight (inner) + 6 + wrappedHeight (f.evidence, Typography::ui (12.0f), inner);
        if (f.action.isNotEmpty())
            h += 6 + wrappedHeight (f.action, Typography::ui (12.0f), inner);
        if (showButton.isVisible() || loopButton.isVisible())
            h += 8 + 24;
        h += 12;

        setSize (width, h);
        return h;
    }

    void paint (juce::Graphics& g) override
    {
        const auto& f = page.findings[(size_t) index];
        const auto sharp = hasDirection (f) && f.meanCents > 0.0;
        const auto flat = hasDirection (f) && f.meanCents < 0.0;
        const auto selected = page.selectedFinding == index;
        auto r = getLocalBounds().toFloat().reduced (0.5f);

        g.setColour (sharp ? palette::sharpCard : flat ? palette::flatCard : palette::raised);
        g.fillRoundedRectangle (r, 12.0f);
        g.setColour (selected ? palette::brass : sharp ? palette::sharpCardEdge : flat ? palette::flatCardEdge : palette::line);
        g.drawRoundedRectangle (r, 12.0f, selected ? 1.5f : 1.0f);

        auto c = getLocalBounds().reduced (14, 12);
        const auto titleH = titleHeight ((float) c.getWidth());
        auto titleArea = c.removeFromTop (titleH);
        auto row = titleArea.removeFromTop (20);
        const auto colour = sharp ? palette::sharp : flat ? palette::flat : palette::caution;

        if (sharp || flat)
            paintArrow (g, row.removeFromLeft (11).toFloat().withSizeKeepingCentre (11.0f, 11.0f), f.meanCents, colour);
        else
        {
            g.setColour (colour);
            g.fillEllipse (row.removeFromLeft (11).toFloat().withSizeKeepingCentre (7.0f, 7.0f));
        }
        row.removeFromLeft (8);

        if (sharp || flat)
        {
            g.setColour (colour);
            g.setFont (Typography::numeric (13.0f, Weight::semibold));
            g.drawText (centsLabel (f.meanCents), row.removeFromRight (52), juce::Justification::centredRight, false);
        }

        // The title wraps under itself, clear of the arrow and the cents
        wrapped (f.title, Typography::ui (13.0f, Weight::medium), palette::text, (float) row.getWidth(), 2.0f)
            .draw (g, row.withHeight (titleH).toFloat().translated (0.0f, 1.0f));

        c.removeFromTop (6);
        const auto w = (float) c.getWidth();
        auto h = wrappedHeight (f.evidence, Typography::ui (12.0f), w);
        wrapped (f.evidence, Typography::ui (12.0f), palette::textMuted, w).draw (g, c.removeFromTop (h).toFloat());

        if (f.action.isNotEmpty())
        {
            c.removeFromTop (6);
            h = wrappedHeight (f.action, Typography::ui (12.0f), w);
            wrapped (f.action, Typography::ui (12.0f), palette::text.withAlpha (0.85f), w).draw (g, c.removeFromTop (h).toFloat());
        }
    }

    /** The title's height: one line, or more when it wraps beside the arrow and the cents. */
    int titleHeight (float width) const
    {
        const auto& f = page.findings[(size_t) index];
        const auto room = width - 19.0f - (hasDirection (f) ? 52.0f : 0.0f);
        return juce::jmax (20, wrappedHeight (f.title, Typography::ui (13.0f, Weight::medium), room, 2.0f) + 2);
    }

    void resized() override
    {
        auto row = getLocalBounds().reduced (8, 10).removeFromBottom (24);
        const auto font = Typography::ui (12.0f);

        if (showButton.isVisible())
            showButton.setBounds (row.removeFromLeft (juce::GlyphArrangement::getStringWidthInt (font, showButton.getButtonText()) + 14));
        if (loopButton.isVisible())
            loopButton.setBounds (row.removeFromLeft (juce::GlyphArrangement::getStringWidthInt (font, loopButton.getButtonText()) + 14));
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (! e.mouseWasDraggedSinceMouseDown())
            page.showFinding (page.selectedFinding == index ? -1 : index);
    }

private:
    PracticePage& page;
    int index;
    juce::TextButton showButton, loopButton;
};

//==============================================================================
/** The right-hand panel: this session's score and trend, what to work on, what may be intended. */
class PracticePage::Inspector : public juce::Component
{
public:
    explicit Inspector (PracticePage& p) : page (p) {}

    void update (int width)
    {
        cards.clear();
        expressive.clear();
        progress.clear();

        for (int i = 0; i < (int) page.findings.size(); ++i)
        {
            const auto& f = page.findings[(size_t) i];
            if (isWork (f) && (int) cards.size() < maxWorkCards)
            {
                auto* card = cards.add (new FindingCard (page, i));
                addAndMakeVisible (card);
            }
            else if (f.possiblyExpressive && ! f.informational)
                expressive.push_back (i);
            else if (f.kind == "progress")
                progress.push_back (i);
        }

        layOut (width);
    }

    void layOut (int width)
    {
        const auto inner = width - 40;
        auto y = 20;
        const auto ready = page.status == PracticeStatus::ready;
        const auto& s = page.summary;

        // This session
        y += 18;           // caps label
        y += 54;           // the share
        trendY = y;
        if (ready)
            y += 34;
        tunedText = tunedLine();
        countsText = countsLine();
        tunedY = y;
        y += wrappedHeight (tunedText, Typography::ui (12.0f), (float) inner) + 6;
        countsY = y;
        y += wrappedHeight (countsText, Typography::ui (12.0f), (float) inner);

        // What to work on
        y += 24;
        workY = y;
        y += 22;
        if (cards.isEmpty())
        {
            emptyText = ! ready ? juce::String ("After a take, the patterns that matter most show here: notes that run sharp or flat, "
                                                 "where in the score, and what to practise.")
                                : s.notesJudged > 0 ? juce::String ("Nothing stands out: no note runs consistently sharp or flat. Keep it that way.")
                                                    : juce::String ("Fermata couldn't judge enough notes in this take to see patterns.");
            y += wrappedHeight (emptyText, Typography::ui (12.0f), (float) inner) + 4;
        }

        for (auto* card : cards)
        {
            card->setTopLeftPosition (20, y);
            y += card->layoutFor (inner) + 10;
        }

        // Possibly intended
        expressiveY = y + 6;
        expressiveHeight = 0;
        if (! expressive.empty())
        {
            expressiveHeight = 12 + 20 + 12 + 18;
            for (auto i : expressive)
                expressiveHeight += wrappedHeight (expressiveText (i), Typography::ui (12.0f), (float) inner - 28.0f) + 6;
            y = expressiveY + expressiveHeight + 10;
        }

        // Across the session
        progressY = y + 14;
        if (! progress.empty())
        {
            y = progressY + 22;
            for (auto i : progress)
                y += wrappedHeight (progressText (i), Typography::ui (12.0f), (float) inner) + 8;
        }

        setSize (width, y + 20);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (palette::chrome);
        const auto inner = getWidth() - 40;
        const auto ready = page.status == PracticeStatus::ready;
        const auto& s = page.summary;

        drawCapsLabel (g, "THIS SESSION", { 20, 20, inner, 14 });

        // The share of notes within 10 cents
        {
            const auto big = ready ? percentText (s.shareWithin10) : juce::String (minusSign);
            const auto font = Typography::numeric (48.0f, Weight::light);
            const auto w = juce::GlyphArrangement::getStringWidthInt (font, big);
            g.setColour (ready ? palette::text : palette::textSubtle);
            g.setFont (font);
            g.drawText (big, 20, 38, w + 4, 50, juce::Justification::bottomLeft, false);

            g.setColour (palette::textMuted);
            g.setFont (Typography::ui (13.0f));
            g.drawText ("of notes within " + plusMinus + "10 cents", 20 + w + 10, 38, inner - w - 10, 44, juce::Justification::bottomLeft, true);
        }

        if (ready)
            paintTrend (g, juce::Rectangle<int> (20, trendY, inner, 28));

        wrapped (tunedText, Typography::ui (12.0f), palette::textSubtle, (float) inner).draw (g, juce::Rectangle<float> (20.0f, (float) tunedY, (float) inner, 200.0f));
        wrapped (countsText, Typography::ui (12.0f), palette::textSubtle, (float) inner).draw (g, juce::Rectangle<float> (20.0f, (float) countsY, (float) inner, 200.0f));

        drawCapsLabel (g, "WHAT TO WORK ON", { 20, workY, inner, 14 });

        if (cards.isEmpty())
            wrapped (emptyText, Typography::ui (12.0f), palette::textMuted, (float) inner).draw (g, juce::Rectangle<float> (20.0f, (float) workY + 22.0f, (float) inner, 200.0f));

        if (! expressive.empty())
        {
            auto box = juce::Rectangle<float> (20.0f, (float) expressiveY, (float) inner, (float) expressiveHeight).reduced (0.5f);
            g.setColour (palette::raised);
            g.fillRoundedRectangle (box, 12.0f);
            juce::Path outline, dashed;
            outline.addRoundedRectangle (box, 12.0f);
            const float dashes[] = { 4.0f, 3.0f };
            juce::PathStrokeType (1.0f).createDashedStroke (dashed, outline, dashes, 2);
            g.setColour (palette::lineStrong);
            g.fillPath (dashed);

            auto c = box.toNearestInt().reduced (14, 12);
            g.setColour (palette::text);
            g.setFont (Typography::ui (13.0f, Weight::medium));
            g.drawText ("Possibly intended", c.removeFromTop (20), juce::Justification::centredLeft, false);
            c.removeFromTop (6);

            for (auto i : expressive)
            {
                const auto text = expressiveText (i);
                const auto h = wrappedHeight (text, Typography::ui (12.0f), (float) c.getWidth());
                wrapped (text, Typography::ui (12.0f), palette::textMuted, (float) c.getWidth()).draw (g, c.removeFromTop (h).toFloat());
                c.removeFromTop (6);
            }

            g.setColour (palette::textSubtle);
            g.setFont (Typography::ui (12.0f));
            g.drawText ("Not counted as out of tune.", c.removeFromTop (18), juce::Justification::centredLeft, false);
        }

        if (! progress.empty())
        {
            drawCapsLabel (g, "ACROSS THE SESSION", { 20, progressY, inner, 14 });
            auto y = progressY + 22;

            for (auto i : progress)
            {
                const auto text = progressText (i);
                const auto h = wrappedHeight (text, Typography::ui (12.0f), (float) inner);
                const auto better = page.findings[(size_t) i].meanCents < 0.0;
                wrapped (text, Typography::ui (12.0f), better ? palette::signalText : palette::textMuted, (float) inner)
                    .draw (g, juce::Rectangle<float> (20.0f, (float) y, (float) inner, (float) h));
                y += h + 8;
            }
        }
    }

private:
    juce::String tunedLine() const
    {
        const auto& s = page.summary;
        const auto reference = juce::String (juce::roundToInt (s.nominalReferenceHz));

        for (const auto& f : page.findings)
            if (f.informational)
                return f.title + ". Notes are judged against each other, so that doesn't count against you.";

        if (page.status != PracticeStatus::ready)
            return "Notes are judged against each other in context (key, intervals, open strings), starting from A = " + reference + ".";

        return "You tuned close to A = " + reference + ". Notes are judged against each other in context.";
    }

    juce::String countsLine() const
    {
        const auto& s = page.summary;
        if (page.status != PracticeStatus::ready || s.notesInScore <= 0)
            return {};

        juce::String text = "You played " + juce::String (s.notesPlayed) + " of " + juce::String (s.notesInScore) + " notes";
        if (s.passes > 1)
            text << " over " << s.passes << " passes";
        if (s.wrongNotes > 0)
            text << ", " << s.wrongNotes << (s.wrongNotes == 1 ? " wrong note" : " wrong notes");
        return text + ".";
    }

    juce::String expressiveText (int i) const
    {
        const auto& f = page.findings[(size_t) i];
        return f.title + (f.evidence.isNotEmpty() ? ". " + f.evidence : juce::String());
    }

    juce::String progressText (int i) const
    {
        const auto& f = page.findings[(size_t) i];
        return f.title + ". " + f.evidence;
    }

    void paintTrend (juce::Graphics& g, juce::Rectangle<int> r)
    {
        const auto& s = page.summary;
        const auto& values = s.recentShares;

        if (values.size() >= 2)
        {
            auto spark = r.removeFromLeft (84).toFloat().reduced (2.0f, 4.0f);
            auto lo = *std::min_element (values.begin(), values.end());
            auto hi = *std::max_element (values.begin(), values.end());
            if (hi - lo < 0.1) { const auto mid = (hi + lo) * 0.5; lo = mid - 0.05; hi = mid + 0.05; }

            juce::Path line;
            juce::Point<float> last;
            for (size_t i = 0; i < values.size(); ++i)
            {
                last = { spark.getX() + spark.getWidth() * (float) i / (float) (values.size() - 1),
                         spark.getBottom() - spark.getHeight() * (float) ((values[i] - lo) / (hi - lo)) };
                if (i == 0) line.startNewSubPath (last); else line.lineTo (last);
            }

            g.setColour (palette::brass);
            g.strokePath (line, juce::PathStrokeType (1.6f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.fillEllipse (last.x - 2.5f, last.y - 2.5f, 5.0f, 5.0f);
            r.removeFromLeft (10);
        }

        juce::String text;
        auto colour = palette::textSubtle;

        if (s.previousShareWithin10 >= 0.0)
        {
            const auto now = juce::roundToInt (s.shareWithin10 * 100.0), before = juce::roundToInt (s.previousShareWithin10 * 100.0);
            if (now > before)      { text = "Up from " + juce::String (before) + "% " + s.previousWhen; colour = palette::signalText; }
            else if (now < before) { text = "Down from " + juce::String (before) + "% " + s.previousWhen; colour = palette::textMuted; }
            else                   text = "The same as " + s.previousWhen;
        }
        else
        {
            text = "Your first session with this piece";
        }

        g.setColour (colour);
        g.setFont (Typography::ui (12.0f));
        g.drawText (text, r, juce::Justification::centredLeft, true);
    }

    PracticePage& page;
    juce::OwnedArray<FindingCard> cards;
    std::vector<int> expressive, progress;
    juce::String tunedText, countsText, emptyText;
    int trendY = 0, tunedY = 0, countsY = 0, workY = 0, expressiveY = 0, expressiveHeight = 0, progressY = 0;
};

//==============================================================================
PracticePage::PracticePage (ShellModel& m)
    : model (m), practice (m.getPracticeModel())
{
    setOpaque (true);
    setWantsKeyboardFocus (true);

    for (auto* b : std::initializer_list<juce::Button*> { &recordButton, &scoreButton, &analyseButton })
        b->setMouseClickGrabsKeyboardFocus (false);

    recordButton.setTooltip ("Record a practice take (R)");
    recordButton.onClick = [this]
    {
        model.perform (transport.recording ? TransportCommand::stop : TransportCommand::record);
        refresh();
    };
    addAndMakeVisible (recordButton);

    styleCombo (takeBox, "Take");
    styleCombo (referenceBox, "Reference A");
    takeBox.setTooltip ("The take shown against the score");
    referenceBox.setTooltip ("Where judging starts. Notes are then judged against each other, so a band tuned a little higher or lower doesn't count against you");

    for (auto v : referenceChoices)
        referenceBox.addItem (juce::String (v) + " Hz", v);

    takeBox.onChange = [this]
    {
        if (practice != nullptr && takeBox.getSelectedItemIndex() >= 0)
        {
            practice->setPracticeTake (takeBox.getSelectedItemIndex());
            openNote (-1);
            refresh();
        }
    };

    referenceBox.onChange = [this]
    {
        if (practice != nullptr && referenceBox.getSelectedId() > 0
             && std::abs (practice->getPracticeReferenceHz() - referenceBox.getSelectedId()) > 0.01)
        {
            practice->setPracticeReferenceHz (referenceBox.getSelectedId());
            refresh();
        }
    };

    addChildComponent (takeBox);
    addAndMakeVisible (referenceBox);

    setVariant (scoreButton, ButtonVariant::secondary);
    scoreButton.setTooltip ("Import a different score (MusicXML)");
    scoreButton.onClick = [this] { chooseScore(); };
    addAndMakeVisible (scoreButton);

    setVariant (analyseButton, ButtonVariant::primary);
    analyseButton.setTooltip ("Lines this take up with the score and judges every note");
    analyseButton.onClick = [this]
    {
        if (practice != nullptr)
            practice->analysePracticeTake();
        refresh();
    };
    addChildComponent (analyseButton);

    scoreView = std::make_unique<ScoreView> (*this);
    addAndMakeVisible (*scoreView);
    strip = std::make_unique<PageStrip> (*this);
    addAndMakeVisible (*strip);

    inspector = std::make_unique<Inspector> (*this);
    inspectorViewport.setViewedComponent (inspector.get(), false);
    inspectorViewport.setScrollBarsShown (true, false);
    inspectorViewport.setScrollBarThickness (8);
    addAndMakeVisible (inspectorViewport);

    popover = std::make_unique<NotePopover> (*this);
    scoreView->addChildComponent (*popover);

    refresh();
}

PracticePage::~PracticePage() = default;

void PracticePage::visibilityChanged()
{
    if (isVisible())
    {
        startTimerHz (20);
        refresh();
    }
    else
    {
        stopTimer();
        stopAt = -1;
        if (practice != nullptr)
            practice->endPracticePlayback();   // back to hearing the comp, without the bar loop
    }
}

//==============================================================================
void PracticePage::refresh()
{
    if (practice == nullptr)
    {
        if (! loaded)
        {
            loaded = true;
            status = PracticeStatus::unavailable;
            scoreView->update();
        }
        return;
    }

    transport = model.getTransportState();
    recordButton.setToggleState (transport.recording, juce::dontSendNotification);

    // A take just recorded here is the one to look at
    if (wasRecording && ! transport.recording)
        practice->setPracticeTake (0);
    wasRecording = transport.recording;

    const auto newStatus = practice->getPracticeStatus();
    if (! loaded || practice->getPracticeVersion() != version || newStatus != status)
        reload();

    // Each take is followed through the score once, by itself (saved sessions only)
    if (status == PracticeStatus::notAnalysed && isShowing() && model.sessionHasFile() && ! transport.recording)
    {
        const auto key = takeBox.getText() + "|" + juce::String (practice->getPracticeReferenceHz()) + "|" + scoreFile;
        if (key != autoAnalysedKey)
        {
            autoAnalysedKey = key;
            practice->analysePracticeTake();
            reload();
        }
    }

    // "Hear it" stops by itself after the note
    if (stopAt >= 0)
    {
        if (! transport.playing)
            stopAt = -1;
        else if (transport.positionSamples >= stopAt)
        {
            stopAt = -1;
            model.perform (TransportCommand::stop);
            transport = model.getTransportState();
        }
    }

    followPlayhead();

    if (status == PracticeStatus::analysing)
        scoreView->repaint();

    repaint (getLocalBounds().withTrimmedRight (metrics::inspectorWidth).withHeight (16 + 58));
}

void PracticePage::reload()
{
    loaded = true;
    version = practice->getPracticeVersion();
    status = practice->getPracticeStatus();

    const auto newFile = practice->getScoreFileName();
    auto newMeasures = practice->getScoreMeasures();
    notes = practice->getScoreNotes();
    findings = practice->getPracticeFindings();
    summary = practice->getPracticeSummary();
    scoreTitle = practice->getScoreTitle();

    // The engraving only changes with the score
    const auto scoreChanged = newFile != scoreFile || newMeasures.size() != measures.size() || layout.headOfNote.size() != notes.size();
    measures = std::move (newMeasures);
    scoreFile = newFile;

    if (scoreChanged)
    {
        layout = score::layout (measures, notes);
        firstPage = 0;
        openedNote = -1;
        selectedFinding = -1;
        highlighted.clear();
    }

    noteOfScoreIndex.clear();
    for (size_t i = 0; i < notes.size(); ++i)
        noteOfScoreIndex[notes[i].index] = (int) i;

    measurePosition.clear();
    for (size_t i = 0; i < measures.size(); ++i)
        measurePosition[measures[i].index] = i;

    notesByTime.clear();
    for (size_t i = 0; i < notes.size(); ++i)
        if (! notes[i].audio.isEmpty())
            notesByTime.push_back ({ notes[i].audio.getStart(), (int) i });
    std::sort (notesByTime.begin(), notesByTime.end());

    if (selectedFinding >= (int) findings.size())
        showFinding (-1);

    // Takes
    juce::StringArray names;
    for (int i = 0; i < practice->getNumPracticeTakes(); ++i)
        names.add (practice->getPracticeTakeName (i));

    if (names.joinIntoString ("\n") != takeNamesKey)
    {
        takeNamesKey = names.joinIntoString ("\n");
        takeBox.clear (juce::dontSendNotification);
        for (int i = 0; i < names.size(); ++i)
            takeBox.addItem (names[i], i + 1);
    }

    takeBox.setSelectedItemIndex (practice->getPracticeTake(), juce::dontSendNotification);
    takeBox.setVisible (names.size() > 0 && status != PracticeStatus::noScore && status != PracticeStatus::unavailable);
    referenceBox.setSelectedId (juce::roundToInt (practice->getPracticeReferenceHz()), juce::dontSendNotification);

    // The score button names the file
    if (scoreFile.isEmpty())
        scoreButton.setButtonText ("Import score" + ellipsis);
    else
    {
        const auto pages = (int) layout.pages.size();
        scoreButton.setButtonText (scoreFile + (layout.pagesFromFile && pages > 0 ? dot + juce::String (pages) + (pages == 1 ? " page" : " pages") : juce::String()));
    }

    analyseButton.setVisible (status == PracticeStatus::notAnalysed || status == PracticeStatus::failed);
    analyseButton.setButtonText (status == PracticeStatus::failed ? "Try again" : "Follow the score");
    recordButton.setEnabled (status != PracticeStatus::unavailable);

    if (openedNote >= 0 && popover != nullptr)
        openNote (juce::isPositiveAndBelow (openedNote, (int) notes.size()) ? openedNote : -1);

    showPage (firstPage);
    scoreView->update();
    strip->update();
    inspector->update (inspectorViewport.getMaximumVisibleWidth() > 0 ? inspectorViewport.getMaximumVisibleWidth() : metrics::inspectorWidth);
    resized();
    repaint();
}

//==============================================================================
void PracticePage::showPage (int pageIndex)
{
    const auto pages = (int) layout.pages.size();
    const auto shown = juce::jmax (1, pagesShown);
    const auto first = pages > 0 ? juce::jlimit (0, juce::jmax (0, pages - shown), pageIndex) : 0;

    if (first != firstPage)
    {
        firstPage = first;
        if (openedNote >= 0)
            openNote (openedNote);   // moves the card, or closes it if its page is gone
        scoreView->repaint();
        strip->repaint();
    }
}

void PracticePage::openNote (int note)
{
    if (! juce::isPositiveAndBelow (note, (int) notes.size()))
    {
        openedNote = -1;
        popover->setVisible (false);
        scoreView->repaint();
        return;
    }

    const auto pageOfNote = layout.pageOfNote (note);
    if (pageOfNote < firstPage || pageOfNote >= firstPage + pagesShown)
        showPage (pageOfNote);

    openedNote = note;
    popover->show (note);

    juce::Rectangle<float> system;
    const auto head = scoreView->headBounds (note, &system);
    if (head.isEmpty())
    {
        popover->setVisible (false);
        return;
    }

    const auto bounds = scoreView->getLocalBounds().reduced (8);
    auto x = juce::roundToInt (head.getCentreX()) - popover->getWidth() / 2;
    auto y = juce::roundToInt (system.getBottom()) + 4;
    if (y + popover->getHeight() > bounds.getBottom())
        y = juce::roundToInt (system.getY()) - popover->getHeight() - 4;

    x = juce::jlimit (bounds.getX(), juce::jmax (bounds.getX(), bounds.getRight() - popover->getWidth()), x);
    y = juce::jlimit (bounds.getY(), juce::jmax (bounds.getY(), bounds.getBottom() - popover->getHeight()), y);
    popover->setTopLeftPosition (x, y);
    popover->setVisible (true);
    popover->toFront (false);
    scoreView->repaint();
}

void PracticePage::showFinding (int finding)
{
    highlighted.clear();
    selectedFinding = juce::isPositiveAndBelow (finding, (int) findings.size()) ? finding : -1;

    if (selectedFinding >= 0)
    {
        int firstNote = -1;
        for (auto scoreIndex : findings[(size_t) selectedFinding].scoreNotes)
        {
            const auto i = noteForScoreIndex (scoreIndex);
            if (i < 0)
                continue;
            highlighted.insert (i);
            if (firstNote < 0 || layout.pageOfNote (i) < layout.pageOfNote (firstNote))
                firstNote = i;
        }

        if (firstNote >= 0)
        {
            const auto p = layout.pageOfNote (firstNote);
            if (p < firstPage || p >= firstPage + pagesShown)
                showPage (p);
        }
    }

    inspector->layOut (inspector->getWidth());
    scoreView->repaint();
}

void PracticePage::togglePlayback()
{
    if (practice == nullptr)
        return;

    if (transport.playing || transport.recording)
    {
        stopAt = -1;
        model.perform (TransportCommand::stop);
        refresh();
        return;
    }

    if (status != PracticeStatus::ready)
    {
        model.perform (TransportCommand::play);
        return;
    }

    // From the open note, else from the first note played on the pages in view
    juce::int64 start = -1;
    if (juce::isPositiveAndBelow (openedNote, (int) notes.size()) && ! notes[(size_t) openedNote].audio.isEmpty())
        start = notes[(size_t) openedNote].audio.getStart();
    else
        for (const auto& [time, note] : notesByTime)
        {
            const auto p = layout.pageOfNote (note);
            if (p >= firstPage && p < firstPage + pagesShown && (start < 0 || time < start))
                start = time;
        }

    stopAt = -1;
    practice->playPracticeTake (juce::jmax<juce::int64> (0, start - (juce::int64) (transport.sampleRate * 0.3)), 0);
    refresh();
}

void PracticePage::hearNote (int note)
{
    if (practice == nullptr || ! juce::isPositiveAndBelow (note, (int) notes.size()) || notes[(size_t) note].audio.isEmpty())
        return;

    const auto audio = notes[(size_t) note].audio;
    const auto rate = transport.sampleRate;
    practice->playPracticeTake (juce::jmax<juce::int64> (0, audio.getStart() - (juce::int64) (rate * 0.35)), 0);
    stopAt = audio.getEnd() + (juce::int64) (rate * 0.3);
}

void PracticePage::loopBars (int fromMeasure, int toMeasure)
{
    if (practice == nullptr || fromMeasure < 0)
        return;

    const auto audio = practice->getBarsAudio (fromMeasure, juce::jmax (fromMeasure, toMeasure));
    if (audio.isEmpty())
        return;

    const auto margin = (juce::int64) (transport.sampleRate * 0.1);
    stopAt = -1;
    practice->playPracticeTake (juce::jmax<juce::int64> (0, audio.getStart() - margin), audio.getEnd() + margin);
}

void PracticePage::followPlayhead()
{
    auto now = -1;

    if ((transport.playing || stopAt >= 0) && ! notesByTime.empty())
    {
        const auto position = transport.positionSamples;
        auto it = std::upper_bound (notesByTime.begin(), notesByTime.end(), std::make_pair (position, std::numeric_limits<int>::max()));

        if (it != notesByTime.begin())
        {
            --it;
            const auto& n = notes[(size_t) it->second];
            if (position < n.audio.getEnd() + (juce::int64) (transport.sampleRate * 0.5))
                now = it->second;
        }
    }

    if (now != playingNote)
    {
        playingNote = now;

        if (now >= 0)
        {
            const auto p = layout.pageOfNote (now);
            if (p >= 0 && (p < firstPage || p >= firstPage + pagesShown))
                showPage (p);
        }

        scoreView->repaint();
    }
}

void PracticePage::chooseScore()
{
    if (practice == nullptr)
        return;

    auto* shell = findParentComponentOfClass<MainShell>();

    if (! model.sessionHasFile())
    {
        // The score is kept in the project folder, so the session needs one first
        if (shell != nullptr)
            shell->getCommands().saveSessionThen ([safe = juce::Component::SafePointer<PracticePage> (this)]
            {
                if (safe != nullptr)
                    safe->chooseScore();
            });
        return;
    }

    chooser = std::make_unique<juce::FileChooser> ("Import the score (MusicXML)", juce::File::getSpecialLocation (juce::File::userDocumentsDirectory),
                                                   "*.musicxml;*.xml;*.mxl");

    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe = juce::Component::SafePointer<PracticePage> (this)] (const juce::FileChooser& fc)
    {
        if (safe == nullptr || fc.getResult() == juce::File() || safe->practice == nullptr)
            return;

        const auto result = safe->practice->importScore (fc.getResult());

        if (auto* s = safe->findParentComponentOfClass<MainShell>())
            s->getCommands().showProblem ("Couldn't import the score", result);

        safe->refresh();
    });
}

//==============================================================================
bool PracticePage::isOut (const ScoreNoteView& n) const
{
    return status == PracticeStatus::ready && n.judged && ! n.wrongNote && ! n.missed
        && (n.intonation == Intonation::noticeable || n.intonation == Intonation::clearlyOut);
}

juce::Colour PracticePage::headColour (int note) const
{
    if (! juce::isPositiveAndBelow (note, (int) notes.size()) || status != PracticeStatus::ready)
        return paper::ink;

    const auto& n = notes[(size_t) note];

    if (n.wrongNote)
        return paper::ink;
    if (isOut (n))
        return n.deviationCents > 0.0 ? paper::sharp : paper::flat;
    if (n.judged && n.intonation == Intonation::inTune)
        return paper::ink;

    return paper::grey;
}

int PracticePage::noteForScoreIndex (int scoreIndex) const
{
    const auto it = noteOfScoreIndex.find (scoreIndex);
    return it != noteOfScoreIndex.end() ? it->second : -1;
}

juce::String PracticePage::barLabel (int measure) const
{
    const auto it = measurePosition.find (measure);
    if (it == measurePosition.end())
        return juce::String (measure + 1);

    const auto& number = measures[it->second].number;
    return number.isNotEmpty() ? number : juce::String (measure + 1);
}

juce::String PracticePage::statusTitle() const
{
    if (transport.recording)
        return "Listening";

    switch (status)
    {
        case PracticeStatus::unavailable:     return "Practice";
        case PracticeStatus::noScore:         return "Start with the score";
        case PracticeStatus::scoreUnreadable: return "The score couldn't be read";
        case PracticeStatus::noTake:          return "Ready when you are";
        case PracticeStatus::notAnalysed:     return takeBox.getText().upToFirstOccurrenceOf (dot, false, false) + " hasn't been followed yet";
        case PracticeStatus::analysing:       return "Following the score";
        case PracticeStatus::failed:          return "Couldn't follow the score";
        case PracticeStatus::ready:           break;
    }

    return takeBox.getText().upToFirstOccurrenceOf (dot, false, false) + " against the score";
}

juce::String PracticePage::statusDetail() const
{
    if (transport.recording)
        return "Take " + juce::String (transport.currentTakeNumber) + dot + model.getCurrentTakeDuration() + dot + "followed through the score when you stop";

    switch (status)
    {
        case PracticeStatus::unavailable:     return "The practice view isn't part of this build.";
        case PracticeStatus::noScore:         return "Import the piece as MusicXML, then record yourself playing it.";
        case PracticeStatus::scoreUnreadable: return practice != nullptr ? practice->getPracticeError() : juce::String();
        case PracticeStatus::noTake:          return "Press record and play. Fermata follows you through the score.";
        case PracticeStatus::notAnalysed:     return model.sessionHasFile() ? "It is followed by itself in a moment." : "Save the session, and the take is followed by itself.";
        case PracticeStatus::analysing:       return takeBox.getText() + dot + juce::String (juce::roundToInt (practice->getPracticeProgress() * 100.0f)) + "%";
        case PracticeStatus::failed:          return practice != nullptr ? practice->getPracticeError() : juce::String();
        case PracticeStatus::ready:           break;
    }

    auto detail = takeBox.getText().fromFirstOccurrenceOf (dot, false, false);
    if (summary.passes > 1)
        detail << dot << summary.passes << " passes";
    detail << dot << "judged from A = " << juce::roundToInt (summary.nominalReferenceHz);
    return detail.trimCharactersAtStart (juce::String (dot).trim()).trim();
}

//==============================================================================
bool PracticePage::keyPressed (const juce::KeyPress& key)
{
    if (key == juce::KeyPress::pageDownKey || key == juce::KeyPress::rightKey)
    {
        showPage (firstPage + pagesShown);
        return true;
    }

    if (key == juce::KeyPress::pageUpKey || key == juce::KeyPress::leftKey)
    {
        showPage (firstPage - pagesShown);
        return true;
    }

    if (key == juce::KeyPress::escapeKey && (openedNote >= 0 || selectedFinding >= 0))
    {
        openNote (-1);
        showFinding (-1);
        return true;
    }

    return false;
}

void PracticePage::paint (juce::Graphics& g)
{
    g.fillAll (palette::ground);

    auto r = getLocalBounds().withTrimmedRight (metrics::inspectorWidth).reduced (20, 0).withTrimmedTop (16);
    auto top = r.removeFromTop (58);
    top.removeFromLeft (58 + 14);

    auto rightmost = top.getRight();
    for (auto* c : std::initializer_list<juce::Component*> { &analyseButton, &takeBox, &referenceBox, &scoreButton })
        if (c->isVisible())
            rightmost = juce::jmin (rightmost, c->getX());
    top.setRight (rightmost - 16);

    g.setColour (palette::text);
    g.setFont (Typography::display (26.0f));
    g.drawText (statusTitle(), top.removeFromTop (32).withTrimmedTop (2), juce::Justification::bottomLeft, true);
    g.setColour (palette::textSubtle);
    g.setFont (Typography::numeric (13.0f));
    g.drawText (statusDetail(), top.removeFromTop (22), juce::Justification::centredLeft, true);

    // Labels over the combos
    g.setFont (Typography::ui (11.0f));
    for (auto* c : { &takeBox, &referenceBox })
        if (c->isVisible())
            g.drawText (c->getTitle(), c->getX(), c->getY() - 17, c->getWidth(), 14, juce::Justification::centredLeft, false);
}

void PracticePage::resized()
{
    auto r = getLocalBounds();
    inspectorViewport.setBounds (r.removeFromRight (metrics::inspectorWidth));
    inspector->layOut (inspectorViewport.getMaximumVisibleWidth());

    r = r.reduced (20, 0).withTrimmedTop (16).withTrimmedBottom (12);
    auto top = r.removeFromTop (58);
    recordButton.setBounds (top.removeFromLeft (58).withSizeKeepingCentre (58, 58));

    auto controls = top.removeFromBottom (32);
    const auto scoreWidth = juce::jlimit (120, 280, juce::GlyphArrangement::getStringWidthInt (Typography::ui (13.0f), scoreButton.getButtonText()) + 32);
    scoreButton.setBounds (controls.removeFromRight (scoreWidth));
    controls.removeFromRight (10);
    referenceBox.setBounds (controls.removeFromRight (100));
    controls.removeFromRight (10);

    if (takeBox.isVisible())
    {
        takeBox.setBounds (controls.removeFromRight (180));
        controls.removeFromRight (16);
    }

    if (analyseButton.isVisible())
        analyseButton.setBounds (controls.removeFromRight (150));

    r.removeFromTop (14);
    strip->setBounds (r.removeFromBottom (stripHeight));
    r.removeFromBottom (10);
    scoreView->setBounds (r);

    showPage (firstPage);
    if (openedNote >= 0)
        openNote (openedNote);
}

} // namespace fermata::ui
