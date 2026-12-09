#include "ShellCommands.h"
#include "MainShell.h"
#include "CompPage.h"
#include "PitchPage.h"
#include "PracticePage.h"
#include "EditPage.h"
#include "InputMenus.h"
#include "../Model/AudioMath.h"

namespace fermata::ui
{

namespace
{
    constexpr auto cmd = juce::ModifierKeys::commandModifier;
    constexpr auto shift = juce::ModifierKeys::shiftModifier;

    const double sampleRates[] = { 44100.0, 48000.0, 88200.0, 96000.0, 192000.0 };

    juce::String rateLabel (double rate)
    {
        const auto k = rate / 1000.0;
        return (juce::approximatelyEqual (k, std::round (k)) ? juce::String ((int) std::round (k)) : juce::String (k, 1)) + " kHz";
    }

    const juce::String audioFilePatterns ("*.wav;*.wave;*.aif;*.aiff;*.flac;*.mp3;*.ogg");

    /** Cmd+0 is Practice, Cmd+1 to 5 the session workspaces, matching the header from left to right. */
    int workspaceFor (juce::CommandID id)
    {
        if (id == CommandIDs::showPractice)
            return HeaderBar::practice;

        return HeaderBar::record + (int) (id - CommandIDs::showRecord);
    }
}

ShellCommands::ShellCommands (MainShell& s, ShellModel& m) : shell (s), model (m)
{
    manager.registerAllCommandsForTarget (this);
    manager.setFirstCommandTarget (this);
    setApplicationCommandManagerToWatch (&manager);
}

ShellCommands::~ShellCommands()
{
    setApplicationCommandManagerToWatch (nullptr);
}

//==============================================================================
void ShellCommands::getAllCommands (juce::Array<juce::CommandID>& ids)
{
    ids.addArray ({ CommandIDs::newSession, CommandIDs::openSession, CommandIDs::saveSession, CommandIDs::saveSessionAs,
                    CommandIDs::importAudio, CommandIDs::exportMix, CommandIDs::audioSettings,
                    CommandIDs::undo, CommandIDs::redo, CommandIDs::addMarker,
                    CommandIDs::playStop, CommandIDs::record, CommandIDs::goToStart, CommandIDs::toggleLoop,
                    CommandIDs::showPractice, CommandIDs::showRecord, CommandIDs::showComp, CommandIDs::showEdit, CommandIDs::showPitch, CommandIDs::showMix,
                    CommandIDs::selectAllNotes,
                    CommandIDs::splitAtPlayhead, CommandIDs::deleteSelection, CommandIDs::silenceSelection,
                    CommandIDs::fadeInSelection, CommandIDs::fadeOutSelection });

    for (int id = CommandIDs::hearComp; id <= CommandIDs::hearTake9; ++id)
        ids.add (id);
}

void ShellCommands::getCommandInfo (juce::CommandID id, juce::ApplicationCommandInfo& info)
{
    const auto t = model.getTransportState();

    switch (id)
    {
        case CommandIDs::newSession:
            info.setInfo ("New Session...", "Starts a new session in its own project folder", "File", 0);
            info.addDefaultKeypress ('n', cmd);
            break;

        case CommandIDs::openSession:
            info.setInfo ("Open...", "Opens a saved session", "File", 0);
            info.addDefaultKeypress ('o', cmd);
            break;

        case CommandIDs::saveSession:
            info.setInfo ("Save", "Saves the session", "File", 0);
            info.addDefaultKeypress ('s', cmd);
            break;

        case CommandIDs::saveSessionAs:
            info.setInfo ("Save As...", "Saves the session under a new name, copying its audio", "File", 0);
            info.addDefaultKeypress ('s', cmd | shift);
            break;

        case CommandIDs::importAudio:
            info.setInfo ("Import Audio...", "Adds audio files at the playhead, each on its own track", "File", 0);
            info.addDefaultKeypress ('i', cmd);
            break;

        case CommandIDs::exportMix:
            info.setInfo ("Export Mix...", "Renders the mix to a WAV, AIFF or FLAC file", "File", 0);
            info.addDefaultKeypress ('e', cmd);
            info.setActive (! model.isExporting() && ! t.recording);
            break;

        case CommandIDs::audioSettings:
            info.setInfo ("Audio Settings...", "Chooses the interface, sample rate and buffer size", "File", 0);
            info.addDefaultKeypress (',', cmd);
            break;

        case CommandIDs::undo:
        {
            const auto name = model.getUndoDescription();
            info.setInfo (name.isNotEmpty() ? "Undo " + name : juce::String ("Undo"), "Undoes the last change", "Edit", 0);
            info.addDefaultKeypress ('z', cmd);
            info.setActive (model.canUndo() && ! t.recording);
            break;
        }

        case CommandIDs::redo:
        {
            const auto name = model.getRedoDescription();
            info.setInfo (name.isNotEmpty() ? "Redo " + name : juce::String ("Redo"), "Redoes the last undone change", "Edit", 0);
            info.addDefaultKeypress ('z', cmd | shift);
           #if ! JUCE_MAC
            info.addDefaultKeypress ('y', cmd);
           #endif
            info.setActive (model.canRedo() && ! t.recording);
            break;
        }

        case CommandIDs::addMarker:
            info.setInfo ("Add Marker", "Marks the playhead position, e.g. a movement or a bar to revisit", "Edit", 0);
            info.addDefaultKeypress ('m', 0);
            break;

        case CommandIDs::playStop:
            info.setInfo (t.playing || t.recording ? "Stop" : "Play", "Starts or stops playback", "Transport", 0);
            info.addDefaultKeypress (juce::KeyPress::spaceKey, 0);
            break;

        case CommandIDs::record:
            info.setInfo (t.recording ? "Stop Recording" : "Record", "Records the armed inputs as a new take", "Transport", 0);
            info.addDefaultKeypress ('r', 0);
            break;

        case CommandIDs::goToStart:
            info.setInfo ("Go to Start", "Moves the playhead to the start", "Transport", 0);
            info.addDefaultKeypress (juce::KeyPress::homeKey, 0);
            info.setActive (! t.recording);
            break;

        case CommandIDs::toggleLoop:
            info.setInfo ("Loop", "Loops the movement under the playhead", "Transport", 0);
            info.addDefaultKeypress ('l', 0);
            info.setTicked (t.looping);
            break;

        case CommandIDs::showPractice:
        case CommandIDs::showRecord:
        case CommandIDs::showComp:
        case CommandIDs::showEdit:
        case CommandIDs::showPitch:
        case CommandIDs::showMix:
        {
            static const char* names[] = { "Practice", "Record", "Comp", "Edit", "Pitch", "Mix" };
            const auto index = workspaceFor (id);
            info.setInfo (names[index], "Shows the " + juce::String (names[index]) + " workspace", "View", 0);
            info.addDefaultKeypress ('0' + index, cmd);
            info.setTicked (shell.getWorkspace() == index);
            break;
        }

        case CommandIDs::selectAllNotes:
            info.setInfo (shell.getWorkspace() == HeaderBar::pitch ? "Select All Notes" : "Select All",
                          "Selects every note in view in the Pitch workspace, or the whole comp in the Edit workspace", "Edit", 0);
            info.addDefaultKeypress ('a', cmd);
            info.setActive (shell.getWorkspace() == HeaderBar::pitch || shell.getWorkspace() == HeaderBar::edit);
            break;

        case CommandIDs::splitAtPlayhead:
            info.setInfo ("Split at Playhead", "Cuts every track's comp at the playhead", "Edit", 0);
            info.addDefaultKeypress ('k', cmd);
            info.setActive (shell.getWorkspace() == HeaderBar::edit && ! t.recording);
            break;

        case CommandIDs::deleteSelection:
        case CommandIDs::silenceSelection:
        case CommandIDs::fadeInSelection:
        case CommandIDs::fadeOutSelection:
        {
            const auto* editPage = shell.getEditPage();
            const auto active = shell.getWorkspace() == HeaderBar::edit && editPage != nullptr && editPage->hasSelection() && ! t.recording;

            if (id == CommandIDs::deleteSelection)
                info.setInfo ("Delete Selection", "Removes the selection and closes the gap with a crossfade", "Edit", 0);
            else if (id == CommandIDs::silenceSelection)
                info.setInfo ("Silence Selection", "Leaves silence in the selection, with short fades either side", "Edit", 0);
            else if (id == CommandIDs::fadeInSelection)
                info.setInfo ("Fade In", "The audio starts at the selection and fades in across it", "Edit", 0);
            else
                info.setInfo ("Fade Out", "The audio fades out across the selection and ends there", "Edit", 0);

            info.setActive (active);
            break;
        }

        default:
            if (id >= CommandIDs::hearComp && id <= CommandIDs::hearTake9)
            {
                const auto row = (int) (id - CommandIDs::hearComp);
                info.setInfo (row == 0 ? juce::String ("Hear the Comp") : "Hear Take in Row " + juce::String (row),
                              row == 0 ? juce::String ("Plays the comp again after listening to a take")
                                       : "Plays the take in that row of the Comp workspace instead of the comp",
                              "Comp", 0);
                info.addDefaultKeypress ('0' + row, 0);

                if (row == 0)
                    info.addDefaultKeypress (juce::KeyPress::escapeKey, 0);
            }
            break;
    }
}

bool ShellCommands::perform (const InvocationInfo& info)
{
    switch (info.commandID)
    {
        case CommandIDs::newSession:     runAfterSavingChanges ([this] { newSession(); }); break;
        case CommandIDs::openSession:    runAfterSavingChanges ([this] { openSession(); }); break;
        case CommandIDs::saveSession:    saveSession(); break;
        case CommandIDs::saveSessionAs:  saveSessionAs(); break;
        case CommandIDs::importAudio:    importAudio(); break;
        case CommandIDs::exportMix:      exportMix(); break;
        case CommandIDs::audioSettings:  model.showAudioSettings(); break;

        case CommandIDs::undo:
            if (! model.getTransportState().recording)
                model.undo();
            shell.refreshAll();
            break;

        case CommandIDs::redo:
            if (! model.getTransportState().recording)
                model.redo();
            shell.refreshAll();
            break;

        case CommandIDs::addMarker:
            model.addMarkerAtPlayhead();
            shell.refreshAll();
            break;

        case CommandIDs::playStop:
        {
            // On the Comp page, Space listens across the selected edit.
            if (shell.getWorkspace() == HeaderBar::comp)
                if (auto* comp = shell.getCompPage(); comp != nullptr && comp->handlePlayStop())
                    break;

            // On the Edit page, Space plays the selection.
            if (shell.getWorkspace() == HeaderBar::edit)
                if (auto* editPage = shell.getEditPage(); editPage != nullptr && editPage->handlePlayStop())
                    break;

            // On the Practice page, Space plays the take shown against the score.
            if (shell.getWorkspace() == HeaderBar::practice)
                if (auto* practicePage = shell.getPracticePage())
                {
                    practicePage->togglePlayback();
                    break;
                }

            const auto t = model.getTransportState();
            transport (t.playing || t.recording ? TransportCommand::stop : TransportCommand::play);
            break;
        }

        case CommandIDs::record:     transport (TransportCommand::record); break;
        case CommandIDs::goToStart:  transport (TransportCommand::goToStart); break;
        case CommandIDs::toggleLoop: transport (TransportCommand::toggleLoop); break;

        case CommandIDs::showPractice:
        case CommandIDs::showRecord:
        case CommandIDs::showComp:
        case CommandIDs::showEdit:
        case CommandIDs::showPitch:
        case CommandIDs::showMix:
            shell.setWorkspace (workspaceFor (info.commandID));
            break;

        case CommandIDs::selectAllNotes:
            if (auto* pitch = shell.getPitchPage(); pitch != nullptr && shell.getWorkspace() == HeaderBar::pitch)
                pitch->selectAllInView();
            else if (auto* editPage = shell.getEditPage(); editPage != nullptr && shell.getWorkspace() == HeaderBar::edit)
                editPage->selectAll();
            break;

        case CommandIDs::splitAtPlayhead:
        case CommandIDs::deleteSelection:
        case CommandIDs::silenceSelection:
        case CommandIDs::fadeInSelection:
        case CommandIDs::fadeOutSelection:
            if (auto* editPage = shell.getEditPage(); editPage != nullptr && shell.getWorkspace() == HeaderBar::edit)
            {
                if (info.commandID == CommandIDs::splitAtPlayhead)        editPage->splitAtPlayhead();
                else if (info.commandID == CommandIDs::deleteSelection)   editPage->deleteSelection();
                else if (info.commandID == CommandIDs::silenceSelection)  editPage->silenceSelection();
                else if (info.commandID == CommandIDs::fadeInSelection)   editPage->fadeInSelection();
                else                                                      editPage->fadeOutSelection();
            }
            break;

        default:
            if (info.commandID >= CommandIDs::hearComp && info.commandID <= CommandIDs::hearTake9)
            {
                // Number keys only mean something on the Comp page; elsewhere they do nothing,
                // except that Escape (and 0) clears the selection of notes on the Pitch page.
                if (shell.getWorkspace() == HeaderBar::comp)
                {
                    if (auto* comp = shell.getCompPage())
                        comp->auditionRow ((int) (info.commandID - CommandIDs::hearComp));
                }
                else if (shell.getWorkspace() == HeaderBar::pitch && info.commandID == CommandIDs::hearComp)
                {
                    if (auto* pitch = shell.getPitchPage())
                        pitch->selectNotes ({});
                }
                break;
            }
            return false;
    }

    refreshCommandStatus();
    return true;
}

void ShellCommands::refreshCommandStatus()
{
    const auto undo = model.getUndoDescription() + (model.canUndo() ? "+" : "-");
    const auto redo = model.getRedoDescription() + (model.canRedo() ? "+" : "-");
    const auto looping = model.getTransportState().looping;
    const auto structure = model.getStructureVersion();

    if (undo != lastUndo || redo != lastRedo || looping != lastLooping || structure != lastStructure)
    {
        lastUndo = undo;
        lastRedo = redo;
        lastLooping = looping;
        lastStructure = structure;
        manager.commandStatusChanged();
        menuItemsChanged();   // the Add Input submenu lists the interface's inputs
    }
}

void ShellCommands::transport (TransportCommand c)
{
    model.perform (c);
    shell.refreshAll();
}

//==============================================================================
juce::StringArray ShellCommands::getMenuBarNames()
{
    return { "File", "Edit", "Transport", "View" };
}

juce::PopupMenu ShellCommands::getMenuForIndex (int index, const juce::String&)
{
    switch (index)
    {
        case 0:  return fileMenu();
        case 1:  return editMenu();
        case 2:  return transportMenu();
        default: return viewMenu();
    }
}

juce::PopupMenu ShellCommands::fileMenu()
{
    juce::PopupMenu m;
    m.addCommandItem (&manager, CommandIDs::newSession);
    m.addCommandItem (&manager, CommandIDs::openSession);
    m.addSeparator();
    m.addCommandItem (&manager, CommandIDs::saveSession);
    m.addCommandItem (&manager, CommandIDs::saveSessionAs);
    m.addSeparator();
    m.addCommandItem (&manager, CommandIDs::importAudio);
    m.addCommandItem (&manager, CommandIDs::exportMix);
    m.addSeparator();
    m.addCommandItem (&manager, CommandIDs::audioSettings);
    return m;
}

juce::PopupMenu ShellCommands::editMenu()
{
    juce::PopupMenu m;
    m.addCommandItem (&manager, CommandIDs::undo);
    m.addCommandItem (&manager, CommandIDs::redo);
    m.addSeparator();
    m.addCommandItem (&manager, CommandIDs::addMarker);
    m.addCommandItem (&manager, CommandIDs::selectAllNotes);
    m.addSeparator();
    m.addCommandItem (&manager, CommandIDs::splitAtPlayhead);
    m.addCommandItem (&manager, CommandIDs::fadeInSelection);
    m.addCommandItem (&manager, CommandIDs::fadeOutSelection);
    m.addCommandItem (&manager, CommandIDs::silenceSelection);
    m.addCommandItem (&manager, CommandIDs::deleteSelection);
    m.addSeparator();

    juce::WeakReference<ShellCommands> weak (this);
    m.addSubMenu ("Add Input", makeInputSourceMenu (model.getHardwareInputNames(), -1, 0, [weak] (int first, int n)
    {
        if (weak != nullptr)
        {
            weak->model.addInputTrack (first, n);
            weak->shell.refreshAll();
        }
    }));
    return m;
}

juce::PopupMenu ShellCommands::transportMenu()
{
    juce::PopupMenu m;
    m.addCommandItem (&manager, CommandIDs::playStop);
    m.addCommandItem (&manager, CommandIDs::record);
    m.addCommandItem (&manager, CommandIDs::goToStart);
    m.addCommandItem (&manager, CommandIDs::toggleLoop);
    m.addSeparator();
    m.addCommandItem (&manager, CommandIDs::hearComp);
    return m;
}

juce::PopupMenu ShellCommands::viewMenu()
{
    juce::PopupMenu m;
    m.addCommandItem (&manager, CommandIDs::showPractice);
    m.addSeparator();

    for (auto id : { CommandIDs::showRecord, CommandIDs::showComp, CommandIDs::showEdit, CommandIDs::showPitch, CommandIDs::showMix })
        m.addCommandItem (&manager, id);
    return m;
}

void ShellCommands::showMenu (juce::Rectangle<int> targetArea)
{
    juce::PopupMenu m;
    m.addSubMenu ("File", fileMenu());
    m.addSubMenu ("Edit", editMenu());
    m.addSubMenu ("Transport", transportMenu());
    m.addSubMenu ("View", viewMenu());
    m.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (targetArea).withMinimumWidth (180));
}

//==============================================================================
void ShellCommands::report (const juce::String& title, const juce::Result& result)
{
    shell.refreshAll();

    if (result.failed())
        messageBox = juce::AlertWindow::showScopedAsync (juce::MessageBoxOptions()
                                                             .withIconType (juce::MessageBoxIconType::WarningIcon)
                                                             .withTitle (title)
                                                             .withMessage (result.getErrorMessage())
                                                             .withButton ("OK", 0),
                                                         nullptr);
}

void ShellCommands::runAfterSavingChanges (std::function<void()> action)
{
    if (model.getTransportState().recording)
    {
        report ("Still recording", juce::Result::fail ("Stop recording first."));
        return;
    }

    if (! model.hasUnsavedChanges())
    {
        action();
        return;
    }

    juce::WeakReference<ShellCommands> weak (this);
    messageBox = juce::AlertWindow::showScopedAsync (
        juce::MessageBoxOptions()
            .withIconType (juce::MessageBoxIconType::QuestionIcon)
            .withTitle ("Save changes to this session?")
            .withMessage ("Your session has changes that aren't saved yet.")
            .withButton ("Save", 1)
            .withButton ("Don't Save", 2)
            .withButton ("Cancel", 0),
        [weak, action] (int result)
        {
            if (weak == nullptr)
                return;

            if (result == 1)
                weak->saveSession (action);
            else if (result == 2)
                action();
        });
}

void ShellCommands::newSession()
{
    auto* dialog = new juce::AlertWindow ("New session",
                                          "It gets its own folder in " + model.getProjectsFolder().getFullPathName()
                                              + ". Takes are recorded there.",
                                          juce::MessageBoxIconType::NoIcon);
    dialog->addTextEditor ("name", "Untitled", "Name");

    juce::StringArray rates;
    int preferred = 3;
    for (int i = 0; i < (int) std::size (sampleRates); ++i)
    {
        rates.add (rateLabel (sampleRates[i]));
        if (juce::approximatelyEqual (sampleRates[i], model.getPreferredSampleRate()))
            preferred = i;
    }

    dialog->addComboBox ("rate", rates, "Sample rate");
    dialog->getComboBoxComponent ("rate")->setSelectedItemIndex (preferred, juce::dontSendNotification);
    // Fields sit a step brighter than the dialog so they read as fields.
    if (auto* name = dialog->getTextEditor ("name"))
    {
        name->setColour (juce::TextEditor::backgroundColourId, palette::control);
        name->setColour (juce::TextEditor::outlineColourId, palette::lineStrong);
        name->setIndents (8, 4);
    }

    dialog->getComboBoxComponent ("rate")->setColour (juce::ComboBox::backgroundColourId, palette::control);
    dialog->getComboBoxComponent ("rate")->setColour (juce::ComboBox::outlineColourId, palette::lineStrong);

    dialog->addButton ("Create", 1, juce::KeyPress (juce::KeyPress::returnKey));
    dialog->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::WeakReference<ShellCommands> weak (this);
    dialog->enterModalState (true, juce::ModalCallbackFunction::create ([weak, dialog] (int result)
    {
        if (weak == nullptr || result != 1)
            return;

        const auto name = dialog->getTextEditorContents ("name").trim();
        const auto rateIndex = juce::jlimit (0, (int) std::size (sampleRates) - 1,
                                             dialog->getComboBoxComponent ("rate")->getSelectedItemIndex());
        weak->report ("Couldn't create the session", weak->model.newSession (name, sampleRates[rateIndex]));
    }), true);

    if (auto* name = dialog->getTextEditor ("name"))
    {
        name->grabKeyboardFocus();
        name->selectAll();
    }
}

void ShellCommands::openSession()
{
    chooser = std::make_unique<juce::FileChooser> ("Open a session", model.getProjectsFolder(), "*.fermata");

    juce::WeakReference<ShellCommands> weak (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [weak] (const juce::FileChooser& fc)
    {
        if (weak == nullptr || fc.getResult() == juce::File())
            return;

        weak->report ("Couldn't open the session", weak->model.openSession (fc.getResult()));
    });
}

void ShellCommands::saveSession (std::function<void()> then)
{
    if (! model.sessionHasFile())
    {
        saveSessionAs (std::move (then));
        return;
    }

    const auto result = model.saveSession();
    report ("Couldn't save the session", result);

    if (result.wasOk() && then)
        then();
}

void ShellCommands::saveSessionAs (std::function<void()> then)
{
    chooser = std::make_unique<juce::FileChooser> ("Save the session as", model.getProjectsFolder().getChildFile ("Untitled.fermata"), "*.fermata");

    juce::WeakReference<ShellCommands> weak (this);
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [weak, then] (const juce::FileChooser& fc)
    {
        if (weak == nullptr || fc.getResult() == juce::File())
            return;

        // Every session lives in its own project folder (session file, Audio, Peaks, Analysis).
        auto file = fc.getResult().withFileExtension ("fermata");
        const auto name = file.getFileNameWithoutExtension();

        if (file.getParentDirectory().getFileName() != name)
            file = file.getParentDirectory().getChildFile (name).getChildFile (name + ".fermata");

        if (auto r = file.getParentDirectory().createDirectory(); r.failed())
        {
            weak->report ("Couldn't save the session", r);
            return;
        }

        const auto result = weak->model.saveSessionAs (file);
        weak->report ("Couldn't save the session", result);

        if (result.wasOk() && then)
            then();
    });
}

void ShellCommands::importAudio()
{
    chooser = std::make_unique<juce::FileChooser> ("Import audio", juce::File::getSpecialLocation (juce::File::userMusicDirectory), audioFilePatterns);

    juce::WeakReference<ShellCommands> weak (this);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::canSelectMultipleItems,
                          [weak] (const juce::FileChooser& fc)
    {
        if (weak == nullptr || fc.getResults().isEmpty())
            return;

        weak->model.importAudio (fc.getResults(), [weak] (juce::Result r)
        {
            if (weak != nullptr)
                weak->report ("Couldn't import", r);
        });
    });
}

//==============================================================================
void ShellCommands::exportMix()
{
    if (model.isExporting())
        return;

    const auto sessionRate = model.getTransportState().sampleRate;
    auto* dialog = new juce::AlertWindow ("Export mix",
                                          "Renders the whole session through the mixer. 16 and 24-bit files are dithered.",
                                          juce::MessageBoxIconType::NoIcon);

    dialog->addComboBox ("format", { "WAV", "AIFF", "FLAC" }, "Format");
    dialog->addComboBox ("bits", { "24-bit", "16-bit (CD)", "32-bit float (WAV only)" }, "Bit depth");

    juce::StringArray rates { "Session rate (" + rateLabel (sessionRate) + ")" };
    for (auto r : sampleRates)
        rates.add (rateLabel (r));
    dialog->addComboBox ("rate", rates, "Sample rate");

    const auto ceiling = formatDb (model.getLoudness().targetTruePeak);
    dialog->addComboBox ("peaks", { "Leave as mixed", "Normalise peaks to " + ceiling + " dBTP" }, "Level");

    for (auto* id : { "format", "bits", "rate", "peaks" })
    {
        auto* combo = dialog->getComboBoxComponent (id);
        combo->setSelectedItemIndex (0, juce::dontSendNotification);
        combo->setColour (juce::ComboBox::backgroundColourId, palette::control);
        combo->setColour (juce::ComboBox::outlineColourId, palette::lineStrong);
    }

    dialog->addButton ("Choose File...", 1, juce::KeyPress (juce::KeyPress::returnKey));
    dialog->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::WeakReference<ShellCommands> weak (this);
    dialog->enterModalState (true, juce::ModalCallbackFunction::create ([weak, dialog] (int result)
    {
        if (weak == nullptr || result != 1)
            return;

        ExportOptions o;
        const auto format = dialog->getComboBoxComponent ("format")->getSelectedItemIndex();
        o.format = format == 1 ? ExportOptions::Format::aiff : (format == 2 ? ExportOptions::Format::flac : ExportOptions::Format::wav);

        const auto bits = dialog->getComboBoxComponent ("bits")->getSelectedItemIndex();
        o.bitDepth = bits == 1 ? 16 : (bits == 2 ? 32 : 24);

        const auto rate = dialog->getComboBoxComponent ("rate")->getSelectedItemIndex();
        o.sampleRate = rate <= 0 ? 0.0 : sampleRates[juce::jlimit (0, (int) std::size (sampleRates) - 1, rate - 1)];

        o.normalisePeaks = dialog->getComboBoxComponent ("peaks")->getSelectedItemIndex() == 1;
        weak->chooseExportFile (o);
    }), true);
}

void ShellCommands::chooseExportFile (ExportOptions options)
{
    const auto extension = options.format == ExportOptions::Format::aiff ? ".aiff"
                         : options.format == ExportOptions::Format::flac ? ".flac" : ".wav";
    const auto folder = model.getDefaultExportFolder();
    const auto name = juce::File::createLegalFileName (model.getSessionTitle());

    chooser = std::make_unique<juce::FileChooser> ("Export the mix as", folder.getChildFile (name + extension), "*" + juce::String (extension));

    juce::WeakReference<ShellCommands> weak (this);
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::warnAboutOverwriting,
                          [weak, options, extension] (const juce::FileChooser& fc) mutable
    {
        if (weak == nullptr || fc.getResult() == juce::File())
            return;

        options.file = fc.getResult().withFileExtension (extension);

        weak->model.exportMix (options, [weak, file = options.file] (juce::Result r, juce::String summary)
        {
            if (weak == nullptr)
                return;

            weak->shell.refreshAll();
            weak->refreshCommandStatus();

            if (r.failed())
            {
                weak->report ("Couldn't export", r);
                return;
            }

            weak->messageBox = juce::AlertWindow::showScopedAsync (
                juce::MessageBoxOptions()
                    .withIconType (juce::MessageBoxIconType::InfoIcon)
                    .withTitle ("Export finished")
                    .withMessage (summary)
                    .withButton ("Show File", 1)
                    .withButton ("OK", 0),
                [file] (int result)
                {
                    if (result == 1)
                        file.revealToUser();
                });
        });

        weak->shell.refreshAll();
        weak->manager.commandStatusChanged();
    });
}

} // namespace fermata::ui
