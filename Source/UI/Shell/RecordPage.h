#pragma once

#include "../Components/InputCard.h"
#include "../Components/TransportBar.h"
#include "../Components/WaveformView.h"

namespace fermata::ui
{

/** Record workspace: input cards across the top, the session's takes as lanes that grow while
    recording, the transport, and an inspector for the current take.
*/
class RecordPage : public juce::Component,
                   private juce::Timer
{
public:
    explicit RecordPage (ShellModel&);
    ~RecordPage() override;

    /** Pulls transport, takes and health from the model. Runs at 15 Hz while visible. */
    void refresh();

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    class TakesPanel;
    class TakeInspector;

    void timerCallback() override { refresh(); }
    void visibilityChanged() override;
    void rebuildInputs();
    void showInputMenu (int input);

    ShellModel& model;
    juce::OwnedArray<InputCard> inputs;
    std::unique_ptr<TakesPanel> takes;
    std::unique_ptr<TakeInspector> inspector;
    TransportBar transport;
    juce::TextButton audioSettings { "Audio settings" };
    juce::Rectangle<int> noInputsCard;
    juce::uint32 structureVersion = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (RecordPage)
};

} // namespace fermata::ui
