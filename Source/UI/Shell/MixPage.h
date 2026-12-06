#pragma once

#include "../Components/Controls.h"
#include "../Components/LevelMeter.h"
#include "../Model/UiModel.h"

namespace fermata::ui
{

/** Mix workspace: channel strips on the left, loudness against the delivery target on the right. */
class MixPage : public juce::Component,
                private juce::Timer
{
public:
    explicit MixPage (ShellModel&);
    ~MixPage() override;

    void refresh();
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    class ChannelStrip;
    class LoudnessPanel;

    void timerCallback() override { refresh(); }
    void visibilityChanged() override;
    void rebuildStrips();

    ShellModel& model;
    juce::OwnedArray<ChannelStrip> strips;
    std::unique_ptr<LoudnessPanel> loudness;
    juce::uint32 structureVersion = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MixPage)
};

} // namespace fermata::ui
