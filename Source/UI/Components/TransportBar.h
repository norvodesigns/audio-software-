#pragma once

#include "Controls.h"
#include "../Model/UiModel.h"

namespace fermata::ui
{

/** Big timecode on the left, transport in the middle, recording status on the right. */
class TransportBar : public juce::Component
{
public:
    TransportBar();

    void setState (const TransportState&);
    std::function<void (TransportCommand)> onCommand;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    RoundIconButton toStart { "Go to start (Home)", icons::goToStart() },
                    stop    { "Stop (Space)", icons::stop() },
                    play    { "Play (Space)", icons::play(), true },
                    loop    { "Loop (L)", icons::loop() };
    RecordButton record;
    StatusPill status;
    TransportState state;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TransportBar)
};

} // namespace fermata::ui
