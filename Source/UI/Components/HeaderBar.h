#pragma once

#include "Controls.h"

namespace fermata::ui
{

/** Wordmark and session on the left, the workspaces in the centre, the audio device on the
    right. Practice comes first, set apart by a thin rule; then the order of a real session:
    Record, Comp, Edit, Pitch, Mix.
*/
class HeaderBar : public juce::Component
{
public:
    enum Workspace { practice = 0, record, comp, edit, pitch, mix, numWorkspaces };

    HeaderBar();
    ~HeaderBar() override;

    void setSession (const juce::String& title, const juce::String& subtitle);
    void setDevice (const juce::String& name, const juce::String& detail, bool healthy);
    void setWorkspace (int, juce::NotificationType);

    std::function<void (int)> onWorkspaceChanged;
    std::function<void()> onDeviceClicked;

    /** Clicking the wordmark and session name opens the app's menus below this screen area. */
    std::function<void (juce::Rectangle<int> screenArea)> onMenuRequested;

    void paint (juce::Graphics&) override;
    void resized() override;
    void mouseMove (const juce::MouseEvent&) override;
    void mouseExit (const juce::MouseEvent&) override;
    void mouseDown (const juce::MouseEvent&) override;

private:
    class DeviceChip;
    SegmentedControl workspaces { SegmentedControl::Style::pill };
    std::unique_ptr<DeviceChip> device;
    juce::String sessionTitle, sessionSubtitle;
    juce::String deviceName, deviceDetail;
    bool deviceHealthy = false;
    bool menuHover = false;

    juce::Rectangle<int> getMenuArea() const;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HeaderBar)
};

} // namespace fermata::ui
