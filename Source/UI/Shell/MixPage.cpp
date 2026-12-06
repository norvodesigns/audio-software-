#include "MixPage.h"
#include "MainShell.h"
#include "../Model/AudioMath.h"

namespace fermata::ui
{

//==============================================================================
class MixPage::ChannelStrip : public juce::Component
{
public:
    ChannelStrip (ShellModel& m, int index) : model (m), strip (index)
    {
        info = model.getStripInfo (strip);

        for (auto& name : info.inserts)
        {
            auto* b = inserts.add (new juce::TextButton (name));
            b->setTooltip (name);
            addAndMakeVisible (b);
        }

        send.setValueFormatter ([] (double v) { return formatDb ((float) v) + " dB"; });
        send.getSlider().setValue (info.sendDb, juce::dontSendNotification);
        send.getSlider().onValueChange = [this] { model.setStripSend (strip, (float) send.getSlider().getValue()); };
        bracketGestures (send.getSlider(), "Send level");

        pan.setValueFormatter ([] (double v)
        {
            if (std::abs (v) < 0.02) return juce::String ("C");
            return juce::String (juce::roundToInt (std::abs (v) * 100.0)) + (v < 0 ? " L" : " R");
        });
        pan.getSlider().setValue (info.pan, juce::dontSendNotification);
        pan.getSlider().onValueChange = [this] { model.setStripPan (strip, (float) pan.getSlider().getValue()); };
        bracketGestures (pan.getSlider(), "Pan");

        fader.setValue (info.gainDb, juce::dontSendNotification);
        fader.setTitle (info.name + " fader");
        fader.onValueChange = [this] { model.setStripGain (strip, (float) fader.getValue()); repaint (gainArea); };
        bracketGestures (fader, info.isMaster ? "Master level" : "Track level");

        meters.setSources ([this] { return model.getStripMeter (strip, 0); },
                           [this] { return model.getStripMeter (strip, 1); });

        for (auto* b : { &mute, &solo })
        {
            b->setClickingTogglesState (true);
            addAndMakeVisible (b);
        }

        mute.setToggleState (info.muted, juce::dontSendNotification);
        solo.setToggleState (info.soloed, juce::dontSendNotification);
        mute.onClick = [this] { model.setStripMute (strip, mute.getToggleState()); };
        solo.onClick = [this] { model.setStripSolo (strip, solo.getToggleState()); };

        addChildComponent (send);
        send.setVisible (info.hasSend);
        addAndMakeVisible (pan);
        addAndMakeVisible (fader);
        addAndMakeVisible (meters);
        setTitle (info.name);
    }

    /** Pulls values that can change elsewhere (undo, keyboard, another view). A control the
        user is holding keeps its own value. */
    void update()
    {
        const auto oldName = info.name;
        info = model.getStripInfo (strip);

        if (info.name != oldName)
            repaint();

        auto sync = [] (juce::Slider& s, double v)
        {
            if (! s.isMouseButtonDown() && ! juce::approximatelyEqual (s.getValue(), v))
                s.setValue (v, juce::dontSendNotification);
        };

        const auto oldGain = fader.getValue();
        sync (fader, info.gainDb);
        sync (pan.getSlider(), info.pan);
        sync (send.getSlider(), info.sendDb);
        mute.setToggleState (info.muted, juce::dontSendNotification);
        solo.setToggleState (info.soloed, juce::dontSendNotification);

        if (! juce::approximatelyEqual (oldGain, fader.getValue()))
            repaint (gainArea);
    }

    void paint (juce::Graphics& g) override
    {
        paintCard (g, getLocalBounds().toFloat(),
                   info.isMaster ? palette::raised : palette::panel,
                   info.isMaster ? juce::Colour (0xff3a3324) : palette::hairline);

        auto r = getLocalBounds().reduced (14, 16);
        g.setColour (info.isMaster ? palette::brass : palette::text);
        g.setFont (Typography::display (22.0f));
        g.drawText (info.name, r.removeFromTop (26), juce::Justification::centredLeft, true);
        g.setColour (palette::textSubtle);
        g.setFont (Typography::ui (12.0f));
        g.drawText (info.source, r.removeFromTop (16), juce::Justification::centredLeft, true);

        // Fader scale, aligned to the fader's own value-to-position mapping
        g.setFont (Typography::numeric (10.0f));
        const juce::String minus (juce::CharPointer_UTF8 ("\xe2\x88\x92"));

        for (auto db : { 6, 0, -6, -12, -24, -48 })
        {
            const auto y = fader.getY() + juce::roundToInt (fader.getYForDb ((float) db));
            const auto text = db > 0 ? "+" + juce::String (db) : (db == 0 ? juce::String ("0") : minus + juce::String (-db));
            g.setColour (palette::textSubtle);
            g.drawText (text, scaleArea.getX(), y - 6, scaleArea.getWidth(), 12, juce::Justification::centredRight, false);
        }

        const auto yInf = fader.getY() + juce::roundToInt (fader.getYForDb (FaderLaw::minDb));
        g.drawText (minus + juce::String (juce::CharPointer_UTF8 ("\xe2\x88\x9e")), scaleArea.getX(), yInf - 6, scaleArea.getWidth(), 12, juce::Justification::centredRight, false);

        g.setColour (palette::text);
        g.setFont (Typography::numeric (15.0f, Weight::light));
        g.drawText (formatDb ((float) fader.getValue()) + " dB", gainArea, juce::Justification::centred, false);
    }

    void mouseMove (const juce::MouseEvent& e) override
    {
        setMouseCursor (! info.isMaster && nameArea.contains (e.getPosition()) ? juce::MouseCursor::IBeamCursor
                                                                               : juce::MouseCursor::NormalCursor);
    }

    void mouseDoubleClick (const juce::MouseEvent& e) override
    {
        if (info.isMaster || ! nameArea.contains (e.getPosition()))
            return;

        rename.onCommit = [this] (const juce::String& name) { model.setStripName (strip, name); update(); repaint(); };
        rename.begin (*this, nameArea, info.name, Typography::display (22.0f));
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (14, 16);
        nameArea = r.withHeight (26);
        r.removeFromTop (26 + 16 + 14);

        for (auto* b : inserts)
        {
            b->setBounds (r.removeFromTop (28));
            r.removeFromTop (4);
        }

        r.removeFromTop (10);
        auto knobs = r.removeFromTop (78);

        if (info.hasSend)
        {
            send.setBounds (knobs.removeFromLeft (knobs.getWidth() / 2));
            pan.setBounds (knobs);
        }
        else
        {
            pan.setBounds (knobs.withSizeKeepingCentre (knobs.getWidth() / 2, knobs.getHeight()));
        }

        r.removeFromTop (14);
        auto buttons = r.removeFromBottom (28);
        mute.setBounds (buttons.removeFromLeft ((buttons.getWidth() - 6) / 2));
        buttons.removeFromLeft (6);
        solo.setBounds (buttons);
        r.removeFromBottom (14);
        gainArea = r.removeFromBottom (20);
        r.removeFromBottom (14);

        scaleArea = r.removeFromLeft (24);
        r.removeFromLeft (6);
        auto meterArea = r.removeFromRight (15);
        r.removeFromRight (6);
        fader.setBounds (r);

        // Meters span exactly the fader's travel so levels line up with the scale
        const auto top = fader.getY() + juce::roundToInt (fader.getYForDb (FaderLaw::maxDb));
        const auto bottom = fader.getY() + juce::roundToInt (fader.getYForDb (FaderLaw::minDb));
        meters.setBounds (meterArea.getX(), top, meterArea.getWidth(), bottom - top);
    }

private:
    void bracketGestures (juce::Slider& s, const juce::String& name)
    {
        s.onDragStart = [this, name] { model.beginGesture (name); };
        s.onDragEnd   = [this] { model.endGesture(); };
    }

    ShellModel& model;
    int strip;
    StripInfo info;
    juce::OwnedArray<juce::TextButton> inserts;
    Knob send { "Hall", -60.0, 6.0, -12.0 }, pan { "Pan", -1.0, 1.0, 0.0, true };
    Fader fader;
    StereoMeter meters;
    juce::TextButton mute { "Mute" }, solo { "Solo" };
    juce::Rectangle<int> scaleArea, gainArea, nameArea;
    InlineRename rename;
};

//==============================================================================
class MixPage::LoudnessPanel : public juce::Component
{
public:
    explicit LoudnessPanel (ShellModel& m) : model (m)
    {
        target.addItemList ({ juce::String (juce::CharPointer_UTF8 ("Classical album \xc2\xb7 \xe2\x88\x92" "18 LUFS \xc2\xb7 \xe2\x88\x92" "1 dBTP")),
                              juce::String (juce::CharPointer_UTF8 ("Streaming \xc2\xb7 \xe2\x88\x92" "14 LUFS \xc2\xb7 \xe2\x88\x92" "1 dBTP")),
                              juce::String (juce::CharPointer_UTF8 ("Broadcast \xc2\xb7 \xe2\x88\x92" "23 LUFS \xc2\xb7 \xe2\x88\x92" "1 dBTP")) }, 1);
        target.setSelectedId (1, juce::dontSendNotification);
        target.setTitle ("Loudness target");
        target.onChange = [this]
        {
            const float targets[] = { -18.0f, -14.0f, -23.0f };
            model.setLoudnessTarget (targets[juce::jlimit (0, 2, target.getSelectedItemIndex())], -1.0f);
            refresh();
        };
        addAndMakeVisible (target);

        setVariant (exportButton, ButtonVariant::primary);
        exportButton.onClick = [this]
        {
            if (auto* shell = findParentComponentOfClass<MainShell>())
                shell->getCommands().getManager().invokeDirectly (CommandIDs::exportMix, true);
        };
        addAndMakeVisible (exportButton);
    }

    void refresh()
    {
        reading = model.getLoudness();

        const auto id = juce::approximatelyEqual (reading.targetLufs, -14.0f) ? 2
                      : (juce::approximatelyEqual (reading.targetLufs, -23.0f) ? 3 : 1);
        if (target.getSelectedId() != id)
            target.setSelectedId (id, juce::dontSendNotification);

        const auto exporting = model.isExporting();
        exportButton.setEnabled (! exporting);
        exportButton.setButtonText (exporting ? juce::String (juce::roundToInt (model.getExportProgress() * 100.0f)) + "%"
                                              : juce::String ("Export"));
        repaint();
    }

    void paint (juce::Graphics& g) override
    {
        // Loudness card
        paintCard (g, loudCard.toFloat());
        auto r = loudCard.reduced (18);
        auto head = r.removeFromTop (30);
        g.setColour (palette::text);
        g.setFont (Typography::ui (13.0f, Weight::medium));
        g.drawText ("Loudness", head, juce::Justification::centredLeft, false);
        r.removeFromTop (14);

        auto big = r.removeFromTop (56);
        g.setFont (Typography::numeric (56.0f, Weight::light));
        const auto value = formatDb (reading.integratedLufs);
        const auto w = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), value) + 4;
        g.drawText (value, big.removeFromLeft (w), juce::Justification::bottomLeft, false);
        big.removeFromLeft (14);
        g.setColour (palette::textMuted);
        g.setFont (Typography::ui (13.0f));
        g.drawText ("LUFS integrated", big.removeFromTop (28), juce::Justification::bottomLeft, false);

        const auto onTarget = std::abs (reading.integratedLufs - reading.targetLufs) <= 1.0f
                           && reading.truePeakDbtp <= reading.targetTruePeak;
        auto pillArea = big.removeFromTop (28).withWidth (onTarget ? 84 : 104).withTrimmedTop (4);
        g.setColour (onTarget ? palette::signalWash : palette::brassTint);
        g.fillRoundedRectangle (pillArea.toFloat(), 11.0f);
        g.setColour (onTarget ? palette::signalText : palette::brass);
        g.setFont (Typography::ui (12.0f, Weight::medium));
        g.drawText (onTarget ? "On target" : "Off target", pillArea, juce::Justification::centred, false);

        r.removeFromTop (14);
        auto stats = r.removeFromTop (54);
        const auto sw = (stats.getWidth() - 24) / 4;
        const std::pair<const char*, juce::String> items[] = {
            { "Momentary",  formatDb (reading.momentaryLufs) },
            { "Short-term", formatDb (reading.shortTermLufs) },
            { "True peak",  formatDb (reading.truePeakDbtp) },
            { "Range",      juce::String (reading.rangeLu, 1) + " LU" } };

        for (const auto& [label, v] : items)
        {
            auto cell = stats.removeFromLeft (sw);
            stats.removeFromLeft (8);
            paintCard (g, cell.toFloat(), palette::raised, palette::line, radius::inner);
            auto c = cell.reduced (10);
            g.setColour (palette::textSubtle);
            g.setFont (Typography::ui (11.0f));
            g.drawText (label, c.removeFromTop (14), juce::Justification::centredLeft, false);
            g.setColour (palette::text);
            g.setFont (Typography::numeric (16.0f));
            g.drawText (v, c, juce::Justification::centredLeft, false);
        }

        r.removeFromTop (14);
        paintHistory (g, r.removeFromTop (120));

        // Correlation card
        paintCard (g, correlationCard.toFloat());
        auto c = correlationCard.reduced (16);
        g.setColour (palette::text);
        g.setFont (Typography::ui (13.0f, Weight::medium));
        g.drawText ("Phase correlation", c.removeFromTop (18), juce::Justification::centredLeft, false);
        c.removeFromTop (8);
        g.setFont (Typography::numeric (28.0f, Weight::light));
        g.drawText ((reading.correlation >= 0 ? "+" : "") + juce::String (reading.correlation, 2), c.removeFromTop (34), juce::Justification::centredLeft, false);
        c.removeFromTop (8);
        auto bar = c.removeFromTop (10).toFloat();
        juce::ColourGradient grad (palette::recordEdge, bar.getX(), 0, juce::Colour (0xff2e4a45), bar.getRight(), 0, false);
        grad.addColour (0.5, palette::line);
        g.setGradientFill (grad);
        g.fillRoundedRectangle (bar, 5.0f);
        const auto x = bar.getX() + (reading.correlation + 1.0f) * 0.5f * bar.getWidth();
        g.setColour (palette::text);
        g.fillRoundedRectangle (juce::Rectangle<float> (3.0f, 18.0f).withCentre ({ x, bar.getCentreY() }), 1.5f);
        c.removeFromTop (8);
        g.setColour (palette::textMuted);
        g.setFont (Typography::ui (12.0f));
        g.drawText (reading.correlation > 0.2f ? "Healthy. Safe to fold down to mono." : "Check for phase problems before delivery.",
                    c.removeFromTop (16), juce::Justification::centredLeft, true);

        // Deliver card
        paintCard (g, deliverCard.toFloat());
        auto d = deliverCard.reduced (16).withTrimmedRight (exportButton.getWidth() + 12);
        g.setColour (palette::text);
        g.setFont (Typography::ui (13.0f, Weight::medium));
        g.drawText ("Deliver", d.removeFromTop (d.getHeight() / 2), juce::Justification::bottomLeft, false);
        g.setColour (palette::textSubtle);
        g.setFont (Typography::ui (12.0f));
        g.drawText (model.isExporting() ? juce::String ("Rendering the mix...")
                                        : juce::String ("WAV, AIFF or FLAC master of the whole session"),
                    d, juce::Justification::topLeft, true);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        loudCard = r.removeFromTop (18 + 30 + 14 + 56 + 14 + 54 + 14 + 120 + 18);
        target.setBounds (loudCard.reduced (18).removeFromTop (30).removeFromRight (280));
        r.removeFromTop (14);
        correlationCard = r.removeFromTop (150);
        deliverCard = r.removeFromBottom (72);
        exportButton.setBounds (deliverCard.reduced (16).removeFromRight (96).withSizeKeepingCentre (96, 40));
    }

private:
    void paintHistory (juce::Graphics& g, juce::Rectangle<int> area)
    {
        paintCard (g, area.toFloat(), palette::chrome, palette::hairline, radius::inner);
        const auto top = -6.0f, bottom = -36.0f;
        auto yFor = [&] (float lufs) { return (float) area.getY() + (top - lufs) / (top - bottom) * (float) area.getHeight(); };

        g.setColour (palette::brass.withAlpha (0.10f));
        g.fillRect (juce::Rectangle<float> ((float) area.getX(), yFor (reading.targetLufs + 1.0f), (float) area.getWidth(), yFor (reading.targetLufs - 1.0f) - yFor (reading.targetLufs + 1.0f)));
        const float dashes[] = { 3.0f, 4.0f };
        g.setColour (palette::brass.withAlpha (0.5f));
        g.drawDashedLine ({ (float) area.getX(), yFor (reading.targetLufs), (float) area.getRight(), yFor (reading.targetLufs) }, dashes, 2, 1.0f);

        const auto& h = reading.shortTermHistory;

        if (h.size() > 1)
        {
            juce::Path p;

            for (size_t i = 0; i < h.size(); ++i)
            {
                const auto x = (float) area.getX() + (float) i / (float) (h.size() - 1) * (float) area.getWidth();
                const auto y = juce::jlimit ((float) area.getY() + 2.0f, (float) area.getBottom() - 2.0f, yFor (h[i]));
                i == 0 ? p.startNewSubPath (x, y) : p.lineTo (x, y);
            }

            g.setColour (palette::text);
            g.strokePath (p, juce::PathStrokeType (1.4f));
        }

        g.setColour (palette::brass);
        g.setFont (Typography::ui (10.0f));
        g.drawText ("Target band", area.reduced (8, 6), juce::Justification::topLeft, false);
    }

    ShellModel& model;
    LoudnessReading reading;
    juce::ComboBox target;
    juce::TextButton exportButton { "Export" };
    juce::Rectangle<int> loudCard, correlationCard, deliverCard;
};

//==============================================================================
MixPage::MixPage (ShellModel& m) : model (m), loudness (std::make_unique<LoudnessPanel> (m))
{
    addAndMakeVisible (*loudness);
    rebuildStrips();
    refresh();
}

void MixPage::rebuildStrips()
{
    structureVersion = model.getStructureVersion();
    strips.clear();

    for (int i = 0; i < model.getNumStrips(); ++i)
        addAndMakeVisible (strips.add (new ChannelStrip (model, i)));

    resized();
    repaint();
}

MixPage::~MixPage() = default;

void MixPage::visibilityChanged()
{
    if (isVisible())
        startTimerHz (10);
    else
        stopTimer();
}

void MixPage::refresh()
{
    const auto anyHeld = std::any_of (strips.begin(), strips.end(),
                                      [] (auto* s) { return s->isMouseButtonDown (true); });

    if (! anyHeld && (model.getStructureVersion() != structureVersion || model.getNumStrips() != strips.size()))
        rebuildStrips();

    for (auto* s : strips)
        s->update();

    loudness->refresh();
}

void MixPage::paint (juce::Graphics& g)
{
    g.fillAll (palette::ground);
}

void MixPage::resized()
{
    auto r = getLocalBounds().reduced (20);
    loudness->setBounds (r.removeFromRight (460));
    r.removeFromRight (20);

    if (strips.isEmpty())
        return;

    const auto gap = 12;
    const auto w = juce::jmin (190, (r.getWidth() - gap * (strips.size() - 1)) / strips.size());

    for (auto* s : strips)
    {
        s->setBounds (r.removeFromLeft (w));
        r.removeFromLeft (gap);
    }
}

} // namespace fermata::ui
