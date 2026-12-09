#include "RecordPage.h"
#include "InputMenus.h"
#include "MainShell.h"

namespace fermata::ui
{

namespace
{
    constexpr int laneHeaderWidth = 150;

    juce::String minutesSeconds (double seconds)
    {
        const auto s = juce::roundToInt (seconds);
        return juce::String (s / 60) + ":" + juce::String (s % 60).paddedLeft ('0', 2);
    }
}

//==============================================================================
class RecordPage::TakesPanel : public juce::Component
{
public:
    explicit TakesPanel (ShellModel& m) : model (m)
    {
        // Clicks here keep the keyboard with the shell, so Space and R always work.
        setMouseClickGrabsKeyboardFocus (false);
    }

    void refresh()
    {
        const auto n = model.getNumTakeLanes();

        while (lanes.size() > n)  lanes.removeLast();
        while (lanes.size() < n)
        {
            auto* lane = lanes.add (new Lane());
            lane->setInterceptsMouseClicks (false, false);   // the panel handles seeking
            addAndMakeVisible (lane);
        }

        for (int i = 0; i < n; ++i)
        {
            auto* lane = lanes[i];
            lane->info = model.getTakeLaneInfo (i);
            lane->wave.setSource (model.getTakeWaveform (i));
            lane->wave.setDrawnFraction (lane->info.lengthFraction);
            lane->wave.setStyle (lane->info.live ? WaveformView::Style::live() : WaveformView::Style::standard());
            lane->repaint();
        }

        if (const auto imported = n == 0 ? model.getImportedFileCount() : 0; imported != importedFiles)
        {
            importedFiles = imported;
            repaint();
        }

        markers = model.getMarkers();
        timelineSeconds = model.getTimelineLengthSeconds();
        const auto newPlayhead = model.getPlayheadFraction();

        if (! juce::approximatelyEqual (newPlayhead, playhead))
        {
            playhead = newPlayhead;
            repaint();
        }

        resized();
    }

    void paint (juce::Graphics& g) override
    {
        paintCard (g, getLocalBounds().toFloat());

        auto r = getLocalBounds();
        auto header = r.removeFromTop (44).reduced (16, 0);

        g.setColour (palette::text);
        g.setFont (Typography::ui (13.0f, Weight::medium));
        const juce::String title ("Takes this session");
        g.drawText (title, header.removeFromLeft (juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), title) + 12), juce::Justification::centredLeft, false);
        g.setColour (palette::textSubtle);
        g.setFont (Typography::ui (13.0f));
        g.drawText (juce::String (juce::CharPointer_UTF8 ("Newest on top \xc2\xb7 lanes grow as you record")), header, juce::Justification::centredLeft, true);

        // Legend
        auto legend = header.removeFromRight (250);
        g.setFont (Typography::ui (12.0f));
        auto playheadKey = legend.removeFromRight (80);
        g.setColour (palette::text);
        g.fillRect (playheadKey.removeFromLeft (10).withSizeKeepingCentre (10, 2));
        playheadKey.removeFromLeft (6);
        g.setColour (palette::textSubtle);
        g.drawText ("Playhead", playheadKey, juce::Justification::centredLeft, false);
        legend.removeFromRight (16);
        auto markerKey = legend.removeFromRight (130);
        paintDiamond (g, markerKey.removeFromLeft (10).getCentre().toFloat());
        markerKey.removeFromLeft (6);
        g.setColour (palette::textSubtle);
        g.drawText ("Movement markers", markerKey, juce::Justification::centredLeft, false);

        g.setColour (palette::hairline);
        g.fillRect (r.removeFromTop (1));

        // Ruler and markers
        auto ruler = r.removeFromTop (30).withTrimmedLeft (laneHeaderWidth);
        g.setFont (Typography::numeric (11.0f));

        if (timelineSeconds > 0.0)
        {
            const auto step = timelineSeconds > 600 ? 120.0 : (timelineSeconds > 300 ? 60.0 : 30.0);

            for (double t = 0.0; t < timelineSeconds; t += step)
            {
                const auto x = ruler.getX() + juce::roundToInt (t / timelineSeconds * ruler.getWidth());
                g.setColour (palette::line);
                g.fillRect (x, ruler.getY() + 8, 1, 14);
                g.setColour (palette::textSubtle);
                g.drawText (minutesSeconds (t), x + 4, ruler.getY() + 8, 40, 14, juce::Justification::centredLeft, false);
            }
        }

        g.setColour (palette::hairline);
        g.fillRect (r.removeFromTop (1));

        if (lanes.isEmpty())
        {
            auto empty = r.withSizeKeepingCentre (juce::jmin (r.getWidth() - 40, 420), 64);
            g.setColour (palette::text);
            g.setFont (Typography::display (24.0f));
            const auto imported = importedFiles > 0;
            g.drawText (imported ? "No recorded takes yet" : "No takes yet", empty.removeFromTop (30), juce::Justification::centred, false);
            g.setColour (palette::textSubtle);
            g.setFont (Typography::ui (13.0f));
            g.drawFittedText (imported ? "Your imported audio is in the session. To record a take, arm an input, check your level sits in the gold zone, then press record (R)."
                                       : "Arm an input, check your level sits in the gold zone, then press record (R).",
                              empty, juce::Justification::centred, 2, 1.0f);
        }

        for (const auto& m : markers)
        {
            const auto x = (float) ruler.getX() + (float) m.position * (float) ruler.getWidth();
            const auto y = (float) ruler.getBottom();
            paintDiamond (g, { x, y });
            g.setFont (Typography::ui (11.0f));
            const auto w = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), m.label) + 8;
            juce::Rectangle<float> label (x + 8.0f, y - 7.0f, (float) w, 14.0f);
            g.setColour (palette::panel);
            g.fillRect (label);
            g.setColour (palette::brass);
            g.drawText (m.label, label, juce::Justification::centred, false);
        }
    }

    void paintOverChildren (juce::Graphics& g) override
    {
        if (playhead < 0.0 || lanes.isEmpty())
            return;

        const auto lanesArea = lanes.getFirst()->getBounds().getUnion (lanes.getLast()->getBounds());
        const auto x = (float) (lanesArea.getX() + laneHeaderWidth) + (float) playhead * (float) (lanesArea.getWidth() - laneHeaderWidth);

        for (int i = 3; i >= 1; --i)
        {
            g.setColour (palette::text.withAlpha (0.06f * (float) (4 - i)));
            g.fillRect (juce::Rectangle<float> (x - 1.0f - (float) i * 2.0f, (float) lanesArea.getY(), 2.0f + (float) i * 4.0f, (float) lanesArea.getHeight()));
        }

        g.setColour (palette::text);
        g.fillRect (juce::Rectangle<float> (x - 1.0f, (float) lanesArea.getY(), 2.0f, (float) lanesArea.getHeight()));
    }

    // Click or drag on the ruler or a lane to move the playhead.
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (auto* shell = findParentComponentOfClass<MainShell>())
            shell->grabKeyboardFocus();

        seek (e);
    }
    void mouseDrag (const juce::MouseEvent& e) override { seek (e); }

    void mouseMove (const juce::MouseEvent& e) override
    {
        setMouseCursor (getTimelineArea().contains (e.getPosition()) ? juce::MouseCursor::IBeamCursor
                                                                     : juce::MouseCursor::NormalCursor);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (1);
        r.removeFromTop (44 + 1 + 30 + 1);

        if (lanes.isEmpty())
            return;

        const auto h = r.getHeight() / lanes.size();

        for (auto* lane : lanes)
            lane->setBounds (lane == lanes.getLast() ? r : r.removeFromTop (h));
    }

private:
    juce::Rectangle<int> getTimelineArea() const
    {
        auto r = getLocalBounds().reduced (1);
        r.removeFromTop (44 + 1);
        return r.withTrimmedLeft (laneHeaderWidth);
    }

    void seek (const juce::MouseEvent& e)
    {
        // A click on a lane's name shows that take in the inspector.
        if (! e.mouseWasDraggedSinceMouseDown())
            for (int i = 0; i < lanes.size(); ++i)
                if (lanes[i]->getBounds().withWidth (laneHeaderWidth).contains (e.getMouseDownPosition()))
                {
                    model.selectTakeLane (i);
                    refresh();
                    if (auto* page = findParentComponentOfClass<RecordPage>())
                        page->refresh();
                    return;
                }

        const auto area = getTimelineArea();

        if (! area.contains (e.getMouseDownPosition()))
            return;

        model.setPlayheadFraction ((double) (e.x - area.getX()) / (double) juce::jmax (1, area.getWidth()));
        refresh();
    }

    static void paintDiamond (juce::Graphics& g, juce::Point<float> c)
    {
        juce::Path d;
        d.addRectangle (-4.0f, -4.0f, 8.0f, 8.0f);
        g.setColour (palette::brass);
        g.fillPath (d, juce::AffineTransform::rotation (juce::MathConstants<float>::pi * 0.25f).translated (c));
    }

    struct Lane : public juce::Component
    {
        Lane() { addAndMakeVisible (wave); }

        void paint (juce::Graphics& g) override
        {
            auto head = getLocalBounds().removeFromLeft (laneHeaderWidth);
            g.setColour (info.live ? palette::recordDeep : (info.selected ? palette::raised : palette::panel));
            g.fillRect (head);

            if (info.selected && ! info.live)
            {
                g.setColour (palette::brass);
                g.fillRect (head.withWidth (2));
            }

            g.setColour (palette::hairline);
            g.fillRect (head.removeFromRight (1));
            g.setColour (palette::control);
            g.fillRect (getLocalBounds().removeFromBottom (1));

            auto text = head.reduced (14, 0).withSizeKeepingCentre (head.getWidth() - 28, 36);
            g.setColour (info.live ? palette::recordText : (info.selected ? palette::brass : palette::text));
            g.setFont (Typography::ui (13.0f, Weight::medium));
            g.drawText (info.title, text.removeFromTop (18), juce::Justification::centredLeft, true);
            g.setColour (palette::textSubtle);
            g.setFont (Typography::numeric (12.0f));
            g.drawText (info.detail, text, juce::Justification::centredLeft, true);
        }

        void resized() override
        {
            wave.setBounds (getLocalBounds().withTrimmedLeft (laneHeaderWidth).reduced (0, 8));
        }

        TakeLaneInfo info;
        WaveformView wave;
    };

    ShellModel& model;
    juce::OwnedArray<Lane> lanes;
    std::vector<Marker> markers;
    double timelineSeconds = 0.0, playhead = -1.0;
    int importedFiles = 0;   // shown in the empty state when there are no recorded takes
};

//==============================================================================
class RecordPage::TakeInspector : public juce::Component
{
public:
    explicit TakeInspector (ShellModel& m) : model (m)
    {
        note.setMultiLine (true, true);
        note.setReturnKeyStartsNewLine (true);
        note.setFont (Typography::ui (13.0f));
        note.setIndents (12, 10);
        note.setTitle ("Note for this take");
        note.setTextToShowWhenEmpty ("What to listen for in this take", palette::textSubtle);
        note.onTextChange = [this] { model.setTakeNote (note.getText()); };
        addAndMakeVisible (note);

        const TakeVerdict verdicts[] = { TakeVerdict::keeper, TakeVerdict::partial, TakeVerdict::discard };

        for (int i = 0; i < 3; ++i)
        {
            auto& b = verdictButtons[i];
            setVariant (b, ButtonVariant::chipGold);
            b.setClickingTogglesState (true);
            b.setRadioGroupId (0x7a3);
            b.onClick = [this, v = verdicts[i], &b] { if (b.getToggleState()) model.setTakeVerdict (v); };
            addAndMakeVisible (b);
        }

        setVariant (retro, ButtonVariant::primary);
        retro.setTooltip ("Keeps the audio from before you pressed record");
        retro.onClick = [this] { model.saveRetroCapture(); };
        addChildComponent (retro);
    }

    void refresh()
    {
        const auto t = model.getTransportState();
        takeTitle = "Take " + juce::String (juce::jmax (1, t.currentTakeNumber));
        duration = model.getCurrentTakeDuration();
        health = model.getSessionHealth();
        const auto newRetro = model.getRetroCaptureSeconds();

        if (newRetro != retroSeconds)
        {
            retroSeconds = newRetro;
            retro.setButtonText ("Save last " + juce::String (retroSeconds) + " s as a take");
            retro.setVisible (retroSeconds > 0);
            resized();
        }

        if (! note.hasKeyboardFocus (true) && note.getText() != model.getTakeNote())
            note.setText (model.getTakeNote(), juce::dontSendNotification);

        const auto v = model.getTakeVerdict();
        verdictButtons[0].setToggleState (v == TakeVerdict::keeper,  juce::dontSendNotification);
        verdictButtons[1].setToggleState (v == TakeVerdict::partial, juce::dontSendNotification);
        verdictButtons[2].setToggleState (v == TakeVerdict::discard, juce::dontSendNotification);
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (palette::chrome);
        g.setColour (palette::hairline);
        g.fillRect (getLocalBounds().removeFromLeft (1));

        drawCapsLabel (g, "Current take", titleArea.withHeight (14));
        g.setColour (palette::text);
        g.setFont (Typography::display (44.0f));
        g.drawText (takeTitle, titleArea.withTrimmedTop (18), juce::Justification::bottomLeft, false);
        g.setColour (palette::textMuted);
        g.setFont (Typography::numeric (15.0f));
        g.drawText (duration, titleArea.withTrimmedBottom (6), juce::Justification::bottomRight, false);

        g.setColour (palette::textMuted);
        g.setFont (Typography::ui (12.0f));
        g.drawText ("Note for this take", noteLabelArea, juce::Justification::centredLeft, false);

        // Retro capture card (only when the engine keeps a rolling buffer)
        if (! retroCard.isEmpty())
        {
            paintCard (g, retroCard.toFloat(), palette::raised, palette::line, 12.0f);
            auto rc = retroCard.reduced (14);
            g.setColour (palette::text);
            g.setFont (Typography::ui (13.0f, Weight::medium));
            g.drawText ("Missed the downbeat?", rc.removeFromTop (18), juce::Justification::centredLeft, false);
            rc.removeFromTop (8);
            g.setColour (palette::textMuted);
            g.setFont (Typography::ui (13.0f));
            g.drawFittedText ("While inputs are armed, the last " + juce::String (juce::jmax (1, retroSeconds))
                                  + " seconds are always kept. Save them as a take, even if you never pressed record.",
                              rc.removeFromTop (60), juce::Justification::topLeft, 4, 1.0f);
        }

        // Session health
        auto h = healthArea;
        drawCapsLabel (g, "Session health", h.removeFromTop (20));

        for (const auto& item : health)
        {
            auto row = h.removeFromTop (38);
            g.setColour (palette::textMuted);
            g.setFont (Typography::ui (13.0f));
            g.drawText (item.label, row, juce::Justification::centredLeft, true);
            g.setColour (item.good ? palette::signalText : palette::text);
            g.setFont (Typography::numeric (13.0f));
            g.drawText (item.value, row, juce::Justification::centredRight, true);
            g.setColour (palette::control);
            g.fillRect (row.removeFromBottom (1));
        }
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (20);
        titleArea = r.removeFromTop (66);
        r.removeFromTop (18);
        noteLabelArea = r.removeFromTop (16);
        r.removeFromTop (8);
        note.setBounds (r.removeFromTop (80));
        r.removeFromTop (18);

        auto row = r.removeFromTop (34);
        const auto w = (row.getWidth() - 12) / 3;

        for (auto& b : verdictButtons)
        {
            b.setBounds (row.removeFromLeft (w));
            row.removeFromLeft (6);
        }

        r.removeFromTop (18);

        if (retroSeconds > 0)
        {
            retroCard = r.removeFromTop (162);
            retro.setBounds (retroCard.reduced (14).removeFromBottom (36));
            r.removeFromTop (18);
        }
        else
        {
            retroCard = {};
        }

        healthArea = r;
    }

private:
    ShellModel& model;
    juce::TextEditor note;
    juce::TextButton verdictButtons[3] { juce::TextButton ("Keeper"), juce::TextButton ("Partial"), juce::TextButton ("Discard") };
    juce::TextButton retro;
    juce::String takeTitle, duration;
    std::vector<HealthItem> health;
    int retroSeconds = -1;
    juce::Rectangle<int> titleArea, noteLabelArea, retroCard, healthArea;
};

//==============================================================================
RecordPage::RecordPage (ShellModel& m)
    : model (m),
      takes (std::make_unique<TakesPanel> (m)),
      inspector (std::make_unique<TakeInspector> (m))
{
    addAndMakeVisible (*takes);
    addAndMakeVisible (*inspector);
    addAndMakeVisible (transport);

    transport.onCommand = [this] (TransportCommand c) { model.perform (c); refresh(); };

    setVariant (audioSettings, ButtonVariant::primary);
    audioSettings.onClick = [this] { model.showAudioSettings(); };
    addChildComponent (audioSettings);

    rebuildInputs();
    refresh();
}

RecordPage::~RecordPage() = default;

void RecordPage::rebuildInputs()
{
    structureVersion = model.getStructureVersion();
    inputs.clear();

    for (int i = 0; i < model.getNumInputs(); ++i)
    {
        auto* card = inputs.add (new InputCard());
        card->setInfo (model.getInputInfo (i));
        card->setSource ([this, i] { return model.getInputMeter (i); });
        card->onArmChanged = [this, i] (bool on) { model.setInputArmed (i, on); };
        card->onMonitorChanged = [this, i] (bool on) { model.setInputMonitoring (i, on); };
        card->onRenamed = [this, i] (const juce::String& name) { model.setInputName (i, name); refresh(); };
        card->onMenuRequested = [this, i] { showInputMenu (i); };
        addAndMakeVisible (card);
    }

    audioSettings.setVisible (inputs.isEmpty());
    resized();
    repaint();
}

void RecordPage::showInputMenu (int input)
{
    const auto info = model.getInputInfo (input);
    const auto names = model.getHardwareInputNames();
    juce::Component::SafePointer<RecordPage> safe (this);

    juce::PopupMenu m;
    m.addItem ("Rename...", [safe, input]
    {
        if (safe != nullptr && juce::isPositiveAndBelow (input, safe->inputs.size()))
            safe->inputs[input]->beginRename();
    });

    m.addSubMenu ("Record from", makeInputSourceMenu (names, info.firstChannel, info.numChannels, [safe, input] (int first, int n)
    {
        if (safe != nullptr) { safe->model.setInputSource (input, first, n); safe->refresh(); }
    }));

    m.addSubMenu ("Add another input", makeInputSourceMenu (names, -1, 0, [safe] (int first, int n)
    {
        if (safe != nullptr) { safe->model.addInputTrack (first, n); safe->refresh(); }
    }));

    if (info.hasTrack)
    {
        m.addSeparator();
        m.addItem ("Remove from session", [safe, input]
        {
            if (safe != nullptr) { safe->model.removeInput (input); safe->refresh(); }
        });
    }

    m.showMenuAsync (juce::PopupMenu::Options().withMinimumWidth (200));
}

void RecordPage::visibilityChanged()
{
    if (isVisible())
        startTimerHz (15);
    else
        stopTimer();
}

void RecordPage::refresh()
{
    if (model.getStructureVersion() != structureVersion || model.getNumInputs() != inputs.size())
        rebuildInputs();

    for (int i = 0; i < inputs.size(); ++i)
        inputs[i]->setInfo (model.getInputInfo (i));

    transport.setState (model.getTransportState());
    takes->refresh();
    inspector->refresh();
}

void RecordPage::paint (juce::Graphics& g)
{
    g.fillAll (palette::ground);

    if (inputs.isEmpty() && ! noInputsCard.isEmpty())
    {
        paintCard (g, noInputsCard.toFloat());
        auto r = noInputsCard.reduced (20, 18);
        r.removeFromRight (audioSettings.getWidth() + 20);
        g.setColour (palette::text);
        g.setFont (Typography::ui (14.0f, Weight::medium));
        g.drawText ("No inputs to record from", r.removeFromTop (22), juce::Justification::centredLeft, true);
        g.setColour (palette::textMuted);
        g.setFont (Typography::ui (13.0f));
        g.drawFittedText ("Connect your interface and choose it in Audio settings. Its inputs appear here with live meters.",
                          r, juce::Justification::topLeft, 2, 1.0f);
    }
}

void RecordPage::resized()
{
    auto r = getLocalBounds();
    inspector->setBounds (r.removeFromRight (metrics::inspectorWidth));

    r = r.reduced (20, 0).withTrimmedTop (20);

    if (! inputs.isEmpty())
    {
        // Two cards per row (a 2-input interface fills one row); more inputs wrap.
        const auto gap = 16;
        const auto columns = juce::jmin (inputs.size(), 2);
        const auto rows = (inputs.size() + columns - 1) / columns;
        auto grid = r.removeFromTop (rows * InputCard::preferredHeight + (rows - 1) * gap);
        const auto w = (grid.getWidth() - gap * (columns - 1)) / columns;

        for (int i = 0; i < inputs.size(); ++i)
            inputs[i]->setBounds (grid.getX() + (i % columns) * (w + gap),
                                  grid.getY() + (i / columns) * (InputCard::preferredHeight + gap),
                                  w, InputCard::preferredHeight);

        r.removeFromTop (16);
        noInputsCard = {};
    }
    else
    {
        noInputsCard = r.removeFromTop (88);
        audioSettings.setBounds (noInputsCard.reduced (20, 0).removeFromRight (150).withSizeKeepingCentre (150, 36));
        r.removeFromTop (16);
    }

    transport.setBounds (r.removeFromBottom (metrics::transportHeight));
    r.removeFromBottom (16);
    takes->setBounds (r);
}

} // namespace fermata::ui
