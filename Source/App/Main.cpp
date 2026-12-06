#include <juce_gui_extra/juce_gui_extra.h>

#include "Engine/Workspace.h"
#include "EngineHarness.h"

#if FERMATA_HAS_UI
 #include "UI/MainComponentFactory.h"
#endif

namespace fermata
{

class MainWindow : public juce::DocumentWindow
{
public:
    MainWindow (const juce::String& name, Workspace& ws)
        : DocumentWindow (name, juce::Colour (0xff15161a), DocumentWindow::allButtons)
    {
        setUsingNativeTitleBar (true);
       #if FERMATA_HAS_UI
        setContentOwned (ui::createMainComponent (ws).release(), true);
       #else
        setContentOwned (new EngineHarness (ws), true);
       #endif
        setResizable (true, true);
        setResizeLimits (900, 560, 10000, 10000);
        centreWithSize (juce::jmin (1600, getParentMonitorArea().getWidth() - 80),
                        juce::jmin (1000, getParentMonitorArea().getHeight() - 80));
        setVisible (true);
    }

    void closeButtonPressed() override
    {
        juce::JUCEApplication::getInstance()->systemRequestedQuit();
    }

private:
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainWindow)
};

class Application : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override    { return JUCE_APPLICATION_NAME_STRING; }
    const juce::String getApplicationVersion() override { return JUCE_APPLICATION_VERSION_STRING; }
    bool moreThanOneInstanceAllowed() override          { return false; }

    void initialise (const juce::String& commandLine) override
    {
        workspace = std::make_unique<Workspace>();
        openFromCommandLine (commandLine);
        mainWindow = std::make_unique<MainWindow> (getApplicationName(), *workspace);
    }

    void shutdown() override
    {
        mainWindow = nullptr;
        workspace = nullptr;
    }

    void anotherInstanceStarted (const juce::String& commandLine) override
    {
        openFromCommandLine (commandLine);
    }

    void systemRequestedQuit() override
    {
        if (workspace == nullptr || ! workspace->getSession().hasUnsavedChanges())
        {
            quit();
            return;
        }

        quitPrompt = juce::AlertWindow::showScopedAsync (
            juce::MessageBoxOptions()
                .withIconType (juce::MessageBoxIconType::QuestionIcon)
                .withTitle ("Save changes before quitting?")
                .withMessage ("Your session has unsaved changes.")
                .withButton ("Save", 1)
                .withButton ("Don't Save", 2)
                .withButton ("Cancel", 0),
            [this] (int result)
            {
                if (result == 1)
                {
                    if (auto r = workspace->saveSession(); r.failed())
                    {
                        juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                                          .withIconType (juce::MessageBoxIconType::WarningIcon)
                                                          .withTitle ("Couldn't save")
                                                          .withMessage (r.getErrorMessage())
                                                          .withButton ("OK", 0),
                                                      nullptr);
                        return;
                    }
                    quit();
                }
                else if (result == 2)
                {
                    quit();
                }
            });
    }

private:
    void openFromCommandLine (const juce::String& commandLine)
    {
        const auto path = commandLine.unquoted().trim();
        if (path.isEmpty() || ! juce::File::isAbsolutePath (path))
            return;

        const juce::File file (path);
        if (file.hasFileExtension (Session::fileExtension) && file.existsAsFile())
            workspace->openSession (file);
    }

    std::unique_ptr<Workspace> workspace;
    std::unique_ptr<MainWindow> mainWindow;
    juce::ScopedMessageBox quitPrompt;
};

} // namespace fermata

START_JUCE_APPLICATION (fermata::Application)
