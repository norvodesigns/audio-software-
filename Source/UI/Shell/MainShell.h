#pragma once

#include "../Components/HeaderBar.h"
#include "../Theme/FermataLookAndFeel.h"
#include "../Model/UiModel.h"
#include "ShellCommands.h"

namespace fermata::ui
{

class CompPage;
class PitchPage;
class PracticePage;
class EditPage;

/** The whole window: header with workspace switcher, and one page per workspace.

    Commands (menus and keys) live in ShellCommands: Space play/stop, R record, Home go to
    start, L loop, Cmd+0 Practice and Cmd+1..5 the session workspaces, Cmd+Z undo, Cmd+S save and so on. On macOS they form
    the native menu bar; everywhere, clicking the session name in the header opens them.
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

    ShellCommands& getCommands() noexcept { return *commands; }
    CompPage* getCompPage() const;
    PitchPage* getPitchPage() const;
    PracticePage* getPracticePage() const;
    EditPage* getEditPage() const;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;   // keeps the header's session and device current
    void updateHeader();

    juce::SharedResourcePointer<FermataLookAndFeel> lookAndFeel;
    ShellModel& model;
    HeaderBar header;
    std::array<std::unique_ptr<juce::Component>, HeaderBar::numWorkspaces> pages;
    std::unique_ptr<ShellCommands> commands;
    int workspace = HeaderBar::record;
    juce::TooltipWindow tooltips { this, 700 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainShell)
};

} // namespace fermata::ui
