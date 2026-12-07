/*  Fermata UI gallery.

    Runs the real UI shell against a synthetic session so the interface can be developed,
    reviewed and screenshotted without the engine or an audio device.

      FermataUIGallery                     open the window
      FermataUIGallery --snapshot <dir>    write one PNG per workspace (2x) and quit
      FermataUIGallery --test              run the UI unit tests and quit (exit code 1 on failure)
*/

#include "DemoModel.h"
#include "Shell/MainShell.h"
#include "Shell/CompPage.h"
#include "Shell/PitchPage.h"
#include "Shell/PracticePage.h"
#include "Components/LevelMeter.h"

namespace fermata::gallery
{

class GalleryWindow : public juce::DocumentWindow, private juce::Timer
{
public:
    GalleryWindow()
        : juce::DocumentWindow ("Fermata UI Gallery", ui::palette::ground, juce::DocumentWindow::allButtons)
    {
        setUsingNativeTitleBar (true);
        setContentNonOwned (&shell, true);
        setResizable (true, true);
        setResizeLimits (1200, 760, 4000, 3000);
        centreWithSize (1440, 900);
        setVisible (true);
        startTimerHz (30);
    }

    void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }

private:
    void timerCallback() override { model.advance (1.0 / 30.0); }

    DemoModel model;
    ui::MainShell shell { model };
};

static int writeSnapshots (const juce::File& dir)
{
    if (! dir.createDirectory())
        return 1;

    DemoModel model;
    ui::MainShell shell (model);
    shell.setSize (1440, 900);

    const char* names[] = { "practice", "record", "comp", "edit", "pitch", "mix" };
    static_assert (std::size (names) == ui::HeaderBar::numWorkspaces);

    for (int w = 0; w < ui::HeaderBar::numWorkspaces; ++w)
    {
        shell.setWorkspace (w);

        // The Comp board: the arpeggio passage, stopped, with the edit at bar 96 selected
        if (w == ui::HeaderBar::comp)
        {
            model.park (104.2);
            if (auto* page = shell.getCompPage())
            {
                page->setVisibleRange (DemoComp::bar (89) - 48000, DemoComp::bar (121) + 48000);
                page->auditionRow (0);
                page->refresh();
                page->selectEdit (1);
            }
        }
        else if (w == ui::HeaderBar::pitch)
        {
            // The Pitch board: bars 104 to 112, the playhead a third of the way in, the phrase selected
            model.park (DemoComp::bar (106.8) / DemoComp::rate);
            if (auto* page = shell.getPitchPage())
            {
                page->setVisibleRange (DemoComp::bar (104) - 20000, DemoComp::bar (113) - 60000);
                page->refresh();
                page->selectNotes (model.getDemoPitch().correctableNotes());
            }
        }
        else if (w == ui::HeaderBar::practice)
        {
            // The Practice board: pages 5 and 6 after a take, a sharp F# open
            model.park (147.0);
            if (auto* page = shell.getPracticePage())
            {
                page->refresh();
                page->showPage (4);
                page->openNote (model.getDemoPractice().snapshotNote());
            }
        }
        else
        {
            model.unpark();
        }

        shell.refreshAll();

        // Two seconds of simulated time so meters settle with realistic holds and RMS
        for (int frame = 0; frame < 120; ++frame)
        {
            model.advance (1.0 / 60.0);
            ui::LevelMeter::pollAllIn (shell, 1.0 / 60.0);
        }

        shell.refreshAll();

        const auto image = shell.createComponentSnapshot (shell.getLocalBounds(), true, 2.0f);
        const auto file = dir.getChildFile (juce::String ("fermata-") + names[w] + ".png");
        file.deleteFile();
        juce::FileOutputStream out (file);
        juce::PNGImageFormat png;

        if (! out.openedOk() || ! png.writeImageToStream (image, out))
            return 1;

        std::cout << "wrote " << file.getFullPathName() << std::endl;
    }

    return 0;
}

static int runTests()
{
    juce::UnitTestRunner runner;
    runner.setAssertOnFailure (false);
    runner.runTestsInCategory ("Fermata UI");

    int failures = 0;

    for (int i = 0; i < runner.getNumResults(); ++i)
        failures += runner.getResult (i)->failures;

    std::cout << (failures == 0 ? "All UI tests passed" : "UI tests FAILED") << std::endl;
    return failures == 0 ? 0 : 1;
}

class GalleryApplication : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override    { return "Fermata UI Gallery"; }
    const juce::String getApplicationVersion() override { return "0.1.0"; }
    bool moreThanOneInstanceAllowed() override          { return true; }

    void initialise (const juce::String& commandLine) override
    {
        auto args = juce::StringArray::fromTokens (commandLine, true);
        args.removeEmptyStrings();

        if (args.contains ("--test"))
        {
            setApplicationReturnValue (runTests());
            quit();
            return;
        }

        if (const auto i = args.indexOf ("--snapshot"); i >= 0)
        {
            const auto dir = args[i + 1].isNotEmpty() ? juce::File::getCurrentWorkingDirectory().getChildFile (args[i + 1].unquoted())
                                                      : juce::File::getCurrentWorkingDirectory().getChildFile ("snapshots");
            setApplicationReturnValue (writeSnapshots (dir));
            quit();
            return;
        }

        window = std::make_unique<GalleryWindow>();
    }

    void shutdown() override { window.reset(); }

private:
    std::unique_ptr<GalleryWindow> window;
};

} // namespace fermata::gallery

START_JUCE_APPLICATION (fermata::gallery::GalleryApplication)
