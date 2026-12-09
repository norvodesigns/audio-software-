#include "InputCard.h"

namespace fermata::ui
{

InputCard::InputCard()
{
    addAndMakeVisible (arm);
    addAndMakeVisible (meter);
    addAndMakeVisible (monitor);
    addAndMakeVisible (clip);

    meter.setShowsTargetZone (true);
    meter.onLevelsChanged = [this] { levelsChanged(); };

    monitor.setClickingTogglesState (true);
    monitor.setTooltip ("Hear this input through your headphones");
    clip.setTooltip ("Clips detected since you last reset. Click to reset.");
    clip.onClick = [this] { meter.resetClip(); levelsChanged(); };

    arm.onClick = [this] { if (onArmChanged) onArmChanged (arm.getToggleState()); };
    monitor.onClick = [this] { if (onMonitorChanged) onMonitorChanged (monitor.getToggleState()); };

    levelsChanged();
}

void InputCard::setInfo (const InputInfo& i)
{
    if (i.name == info.name && i.port == info.port && i.armed == info.armed && i.monitoring == info.monitoring
         && arm.getToggleState() == i.armed && monitor.getToggleState() == i.monitoring)
        return;

    info = i;
    arm.setToggleState (i.armed, juce::dontSendNotification);
    monitor.setToggleState (i.monitoring, juce::dontSendNotification);
    setTitle (i.name);
    repaint();
}

void InputCard::setSource (MeterSource s)
{
    meter.setSource (std::move (s));
}

void InputCard::levelsChanged()
{
    const auto& b = meter.getBallistics();
    const auto newAdvice = GainAdvice::forPeak (b.getHoldDb(), b.isClipLatched());
    const auto newPeak = formatDb (b.getHoldDb());

    if (newPeak != peakText)
    {
        peakText = newPeak;
        repaint (peakArea);
    }

    if (newAdvice.text != advice.text)
    {
        advice = newAdvice;
        repaint (adviceArea);
    }

    const auto clipLabel = "Clip " + juce::String (b.getClipCount());

    if (clip.getButtonText() != clipLabel)
    {
        clip.setButtonText (clipLabel);
        setVariant (clip, b.getClipCount() > 0 ? ButtonVariant::danger : ButtonVariant::secondary);
    }
}

void InputCard::paint (juce::Graphics& g)
{
    paintCard (g, getLocalBounds().toFloat());

    auto r = getLocalBounds().reduced (18, 16);
    auto top = r.removeFromTop (30);
    top.removeFromLeft (30 + 12);

    // Name and port
    auto names = top.removeFromLeft (top.getWidth() / 2);
    g.setColour (palette::text);
    g.setFont (Typography::ui (13.0f, Weight::medium));
    g.drawText (info.name, names.removeFromTop (16), juce::Justification::centredLeft, true);
    g.setColour (palette::textSubtle);
    g.setFont (Typography::ui (12.0f));
    g.drawText (info.port, names, juce::Justification::centredLeft, true);

    // Peak readout, right aligned: "Peak  −9.4  dBFS"
    {
        auto area = peakArea;
        g.setColour (palette::textSubtle);
        g.setFont (Typography::ui (12.0f));
        g.drawText ("dBFS", area.removeFromRight (32), juce::Justification::bottomRight, false);
        area.removeFromRight (6);
        g.setColour (palette::text);
        g.setFont (Typography::numeric (22.0f, Weight::light));
        const auto w = juce::GlyphArrangement::getStringWidthInt (g.getCurrentFont(), peakText) + 2;
        g.drawText (peakText, area.removeFromRight (w).withTrimmedBottom (-3), juce::Justification::bottomRight, false);
        area.removeFromRight (6);
        g.setColour (palette::textSubtle);
        g.setFont (Typography::ui (12.0f));
        g.drawText ("Peak", area, juce::Justification::bottomRight, false);
    }

    // Meter scale
    g.setColour (palette::textSubtle);
    g.setFont (Typography::numeric (11.0f));
    const juce::String minus (juce::CharPointer_UTF8 ("\xe2\x88\x92"));

    for (auto db : { -60, -36, -24, -18, -12, -6, 0 })
    {
        const auto x = ticksArea.getX() + juce::roundToInt (InputMeterLaw::proportion ((float) db) * (float) ticksArea.getWidth());
        const auto text = db == 0 ? juce::String ("0") : minus + juce::String (-db);
        const auto just = db == -60 ? juce::Justification::centredLeft : (db == 0 ? juce::Justification::centredRight : juce::Justification::centred);
        auto box = db == -60 ? juce::Rectangle<int> (x, ticksArea.getY(), 30, ticksArea.getHeight())
                 : db == 0   ? juce::Rectangle<int> (x - 30, ticksArea.getY(), 30, ticksArea.getHeight())
                             : juce::Rectangle<int> (x - 15, ticksArea.getY(), 30, ticksArea.getHeight());
        g.drawText (text, box, just, false);
    }

    // Advice
    auto adv = adviceArea;
    const auto iconColour = advice.kind == GainAdvice::Kind::healthy ? palette::brass
                          : advice.kind == GainAdvice::Kind::clipping ? palette::record
                          : palette::caution;
    icons::draw (g, icons::check(), adv.removeFromLeft (14).toFloat().withSizeKeepingCentre (14.0f, 14.0f), iconColour);
    adv.removeFromLeft (10);
    g.setColour (palette::textMuted);
    g.setFont (Typography::ui (12.0f));
    g.drawText (advice.text, adv, juce::Justification::centredLeft, true);
}

void InputCard::mouseMove (const juce::MouseEvent& e)
{
    const auto p = e.getPosition();
    setMouseCursor (nameArea.contains (p) ? juce::MouseCursor::IBeamCursor
                                          : (portArea.contains (p) ? juce::MouseCursor::PointingHandCursor
                                                                   : juce::MouseCursor::NormalCursor));
}

void InputCard::mouseDown (const juce::MouseEvent& e)
{
    if ((e.mods.isPopupMenu() || portArea.contains (e.getPosition())) && onMenuRequested)
        onMenuRequested();
}

void InputCard::mouseDoubleClick (const juce::MouseEvent& e)
{
    if (nameArea.contains (e.getPosition()))
        beginRename();
}

void InputCard::beginRename()
{
    if (onRenamed == nullptr)
        return;

    rename.onCommit = [this] (const juce::String& name) { if (onRenamed) onRenamed (name); };
    rename.begin (*this, nameArea, info.name, Typography::ui (13.0f, Weight::medium));
}

void InputCard::resized()
{
    auto r = getLocalBounds().reduced (18, 16);
    auto top = r.removeFromTop (30);
    arm.setBounds (top.removeFromLeft (30));
    peakArea = top.removeFromRight (juce::jmin (220, top.getWidth() / 2)).withTrimmedBottom (4);
    nameArea = top.withTrimmedLeft (12).removeFromTop (16);
    portArea = top.withTrimmedLeft (12).withTrimmedTop (16);

    r.removeFromTop (12);
    meter.setBounds (r.removeFromTop (16));
    r.removeFromTop (4);
    ticksArea = r.removeFromTop (14);
    r.removeFromTop (10);

    auto bottom = r.removeFromTop (26);
    clip.setBounds (bottom.removeFromRight (64));
    bottom.removeFromRight (6);
    monitor.setBounds (bottom.removeFromRight (76));
    bottom.removeFromRight (8);
    adviceArea = bottom;
}

} // namespace fermata::ui
