#pragma once

#include "../Model/UiModel.h"
#include "../Theme/FermataTheme.h"

namespace fermata::ui
{

class MainShell;

namespace CommandIDs
{
    enum : juce::CommandID
    {
        newSession = 0x2001,
        openSession,
        saveSession,
        saveSessionAs,
        importAudio,
        exportMix,
        audioSettings,

        undo = 0x2101,
        redo,
        addMarker,

        playStop = 0x2201,
        record,
        goToStart,
        toggleLoop,

        showRecord = 0x2301,
        showComp,
        showEdit,
        showPitch,
        showMix,
        showPractice,

        hearComp = 0x2400,   // Comp workspace: 0 hears the comp, 1 to 9 the take in that row
        hearTake1,
        hearTake9 = hearTake1 + 8,

        selectAllNotes = 0x2500,  // Pitch workspace (notes) and Edit workspace (the whole comp)

        splitAtPlayhead = 0x2601, // Edit workspace
        deleteSelection,
        silenceSelection,
        fadeInSelection,
        fadeOutSelection
    };
}

/**
    The app's commands: one list that drives the menu bar (native on macOS), the menu under the
    session name in the header (Windows and Linux, and as a shortcut on macOS) and the keyboard.

    File commands ask before discarding unsaved changes, and report failures in plain language.
*/
class ShellCommands : public juce::ApplicationCommandTarget,
                      public juce::MenuBarModel
{
public:
    ShellCommands (MainShell&, ShellModel&);
    ~ShellCommands() override;

    juce::ApplicationCommandManager& getManager() noexcept { return manager; }

    /** Shows the File, Edit, Transport and View menus as one popup below `targetArea` (screen coordinates). */
    void showMenu (juce::Rectangle<int> targetArea);

    /** Call when undo history or transport state may have changed, so menus show current names. */
    void refreshCommandStatus();

    /** Saves first (asking where, for an untitled session), then runs `then` if that worked. */
    void saveSessionThen (std::function<void()> then) { saveSession (std::move (then)); }

    /** Shows a failed result as a warning; does nothing when it succeeded. */
    void showProblem (const juce::String& title, const juce::Result& result) { report (title, result); }

    // ApplicationCommandTarget
    juce::ApplicationCommandTarget* getNextCommandTarget() override { return nullptr; }
    void getAllCommands (juce::Array<juce::CommandID>&) override;
    void getCommandInfo (juce::CommandID, juce::ApplicationCommandInfo&) override;
    bool perform (const InvocationInfo&) override;

    // MenuBarModel
    juce::StringArray getMenuBarNames() override;
    juce::PopupMenu getMenuForIndex (int, const juce::String&) override;
    void menuItemSelected (int, int) override {}

private:
    juce::PopupMenu fileMenu();
    juce::PopupMenu editMenu();
    juce::PopupMenu transportMenu();
    juce::PopupMenu viewMenu();

    void runAfterSavingChanges (std::function<void()> action);
    void newSession();
    void openSession();
    void saveSession (std::function<void()> then = {});
    void saveSessionAs (std::function<void()> then = {});
    void importAudio();
    void exportMix();
    void chooseExportFile (ExportOptions);
    void transport (TransportCommand);
    void report (const juce::String& title, const juce::Result&);

    MainShell& shell;
    ShellModel& model;
    juce::ApplicationCommandManager manager;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::ScopedMessageBox messageBox;
    juce::String lastUndo, lastRedo;
    bool lastLooping = false;
    juce::uint32 lastStructure = 0;

    JUCE_DECLARE_WEAK_REFERENCEABLE (ShellCommands)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ShellCommands)
};

} // namespace fermata::ui
