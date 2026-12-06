#pragma once

#include "Controls.h"

namespace fermata::ui
{

/** Wordmark and session on the left, the five workspaces in the centre, the audio device on
    the right. The workspace order follows a real session: Record, Comp, Edit, Pitch, Mix.
*/
class HeaderBar : public juce::Component
{
public:
    enum Workspace { record = 0, comp, edit, pitch, mix, numWorkspaces };

    HeaderBar();
    ~HeaderBar() override;

    void setSession (const juce::String& title, const juce::String& subtitle);
    void setDevice (const juce::String& name, const juce::String& detail, bool healthy);
    void setWorkspace (int, juce::NotificationType);

    std::function<void (int)> onWorkspaceChanged;
    std::function<void()> onDeviceClicked;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    class DeviceChip;
    SegmentedControl workspaces { SegmentedControl::Style::pill };
    std::unique_ptr<DeviceChip> device;
    juce::String sessionTitle, sessionSubtitle;
    juce::String deviceName, deviceDetail;
    bool deviceHealthy = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HeaderBar)
};

} // namespace fermata::ui
