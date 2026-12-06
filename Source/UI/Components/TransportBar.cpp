#include "TransportBar.h"
#include "../Model/AudioMath.h"

namespace fermata::ui
{

TransportBar::TransportBar()
{
    for (auto* b : { (juce::Button*) &toStart, (juce::Button*) &stop, (juce::Button*) &play, (juce::Button*) &record, (juce::Button*) &loop })
        addAndMakeVisible (b);

    addAndMakeVisible (status);

    toStart.onClick = [this] { if (onCommand) onCommand (TransportCommand::goToStart); };
    stop.onClick    = [this] { if (onCommand) onCommand (TransportCommand::stop); };
    play.onClick    = [this] { if (onCommand) onCommand (TransportCommand::play); };
    record.onClick  = [this] { if (onCommand) onCommand (TransportCommand::record); };
    loop.onClick    = [this] { if (onCommand) onCommand (TransportCommand::toggleLoop); };

    setState ({});
}

void TransportBar::setState (const TransportState& s)
{
    const auto timeChanged = s.positionSamples != state.positionSamples || s.positionDetail != state.positionDetail;
    state = s;

    record.setToggleState (s.recording, juce::dontSendNotification);
    record.setTitle (s.recording ? "Stop recording" : "Record");
    play.setToggleState (s.playing && ! s.recording, juce::dontSendNotification);
    loop.setToggleState (s.looping, juce::dontSendNotification);

    if (s.recording)
        status.set ("Recording take " + juce::String (s.currentTakeNumber), StatusPill::Tone::recording);
    else if (s.armed)
        status.set (juce::String (juce::CharPointer_UTF8 ("Armed \xc2\xb7 ready for take ")) + juce::String (s.currentTakeNumber + 1), StatusPill::Tone::neutral);
    else
        status.set ("Inputs not armed", StatusPill::Tone::neutral);

    resized();

    if (timeChanged)
        repaint (getLocalBounds().removeFromLeft (260));
}

void TransportBar::paint (juce::Graphics& g)
{
    auto left = getLocalBounds().removeFromLeft (260).reduced (4, 0);
    auto block = left.withSizeKeepingCentre (left.getWidth(), 54);

    g.setColour (palette::text);
    g.setFont (Typography::numeric (34.0f, Weight::light));
    g.drawText (formatTimecode (state.positionSamples, state.sampleRate), block.removeFromTop (36), juce::Justification::centredLeft, false);

    g.setColour (palette::textSubtle);
    g.setFont (Typography::numeric (12.0f));
    g.drawText (state.positionDetail, block, juce::Justification::centredLeft, true);
}

void TransportBar::resized()
{
    auto r = getLocalBounds();
    r.removeFromLeft (260);

    auto right = r.removeFromRight (260);
    const auto pillWidth = juce::jmin (right.getWidth(), status.getIdealWidth());
    status.setBounds (right.removeFromRight (pillWidth).withSizeKeepingCentre (pillWidth, 30));

    const int small = 44, big = 52, rec = 72, gap = 10;
    const auto total = small * 3 + big + rec + gap * 4;
    auto centre = r.withSizeKeepingCentre (total, rec);

    auto place = [&] (juce::Component& c, int size)
    {
        c.setBounds (centre.removeFromLeft (size).withSizeKeepingCentre (size, size));
        centre.removeFromLeft (gap);
    };

    place (toStart, small);
    place (stop, small);
    place (play, big);
    place (record, rec);
    place (loop, small);
}

} // namespace fermata::ui
