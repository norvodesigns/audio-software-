#pragma once

#include "../Components/HeaderBar.h"
#include "../Theme/FermataLookAndFeel.h"
#include "../Model/UiModel.h"

namespace fermata::ui
{

/** The whole window: header with workspace switcher, and one page per workspace.

    Keyboard: Space play/stop, R record, Home go to start, L loop,
    Ctrl/Cmd+1..5 switch workspace.
*/
class MainShell : public juce::Component,
                  private juce::Timer
{
public:
    explicit MainShell (ShellModel&);
    ~MainShell() override;

    void setWorkspace (int);
    int getWorkspace() const noexcept { return workspace; }

    /** Pulls fresh state from the model into every page (normally done by page timers). */
    void refreshAll();

    bool keyPressed (const juce::KeyPress&) override;
    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;   // keeps the header's session and device current
    void updateHeader();

    juce::SharedResourcePointer<FermataLookAndFeel> lookAndFeel;
    ShellModel& model;
    HeaderBar header;
    std::array<std::unique_ptr<juce::Component>, HeaderBar::numWorkspaces> pages;
    int workspace = HeaderBar::record;
    juce::TooltipWindow tooltips { this, 700 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainShell)
};

} // namespace fermata::ui
