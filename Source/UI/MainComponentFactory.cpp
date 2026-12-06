#include "MainComponentFactory.h"
#include "Adapter/WorkspaceShellModel.h"
#include "Shell/MainShell.h"

namespace fermata::ui
{

namespace
{
    /** The window's content: owns the Workspace adapter and the shell that draws it.
        The adapter is declared first, so the shell (which reads it) is destroyed first. */
    class AppRoot : public juce::Component
    {
    public:
        explicit AppRoot (Workspace& ws) : model (ws), shell (model)
        {
            setOpaque (true);
            addAndMakeVisible (shell);
            setSize (1440, 900);

            // Give the shell keyboard focus once the window is on screen, so Space, R, Home and
            // L work straight away.
            juce::Timer::callAfterDelay (250, [safe = juce::Component::SafePointer<AppRoot> (this)]
            {
                if (safe != nullptr && safe->isShowing())
                    safe->shell.grabKeyboardFocus();
            });
        }

        void paint (juce::Graphics& g) override { g.fillAll (palette::ground); }
        void resized() override                 { shell.setBounds (getLocalBounds()); }

    private:
        WorkspaceShellModel model;
        MainShell shell;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AppRoot)
    };
}

std::unique_ptr<juce::Component> createMainComponent (Workspace& workspace)
{
    return std::make_unique<AppRoot> (workspace);
}

} // namespace fermata::ui
