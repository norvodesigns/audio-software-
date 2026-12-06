#pragma once

#include "Controls.h"
#include "LevelMeter.h"

namespace fermata::ui
{

/** One hardware input on the Record workspace: arm, name, a large meter with the gain target
    zone, the held peak in dBFS and plain-language advice for the gain knob on the interface.
*/
class InputCard : public juce::Component
{
public:
    InputCard();

    void setInfo (const InputInfo&);
    void setSource (MeterSource);
    LevelMeter& getMeter() noexcept { return meter; }

    std::function<void (bool)> onArmChanged, onMonitorChanged;
    std::function<void (const juce::String&)> onRenamed;   // double-click the name to rename
    std::function<void()> onMenuRequested;                  // right-click, or click the input's port

    void beginRename();

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseDoubleClick (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;

    static constexpr int preferredHeight = 156;

private:
    void levelsChanged();

    InputInfo info;
    ArmButton arm;
    LevelMeter meter { LevelMeter::Orientation::horizontal };
    juce::TextButton monitor { "Monitor" }, clip { "Clip 0" };
    GainAdvice advice;
    juce::String peakText;

    juce::Rectangle<int> peakArea, adviceArea, ticksArea, nameArea, portArea;
    InlineRename rename;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (InputCard)
};

} // namespace fermata::ui
