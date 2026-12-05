#pragma once

#include <juce_audio_utils/juce_audio_utils.h>

#include "Engine/Workspace.h"

namespace fermata
{

/**
    A deliberately plain window for exercising the engine before the designed UI lands
    (the real interface lives in Source/UI and replaces this automatically when it is built).

    Keys: Space play/stop, R record, S split at playhead, Cmd/Ctrl+Z undo, Shift+Cmd/Ctrl+Z redo,
    Home go to start. Click the timeline to move the playhead.
*/
class EngineHarness : public juce::Component,
                      private juce::ChangeListener,
                      private juce::ValueTree::Listener,
                      private juce::Timer
{
public:
    explicit EngineHarness (Workspace&);
    ~EngineHarness() override;

    void paint (juce::Graphics&) override;
    void paintOverChildren (juce::Graphics&) override;
    void resized() override;
    void mouseDown (const juce::MouseEvent&) override;
    bool keyPressed (const juce::KeyPress&) override;

private:
    class TrackRow;

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override        { rebuildRows(); }
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override  { rebuildRows(); }
    void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override          { rebuildRows(); }
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void timerCallback() override;

    void rebuildRows();
    void showAudioSettings();
    void showError (const juce::String&);
    void chooseAndImport();
    void chooseAndExport();
    void chooseAndOpen();
    void chooseAndSaveAs();
    juce::Rectangle<int> timelineArea() const;
    double samplesPerPixel() const;

    Workspace& workspace;
    juce::TextButton newButton { "New" }, openButton { "Open" }, saveButton { "Save" }, saveAsButton { "Save As" },
                     settingsButton { "Audio Settings" }, addMonoButton { "+ Mono Track" }, addStereoButton { "+ Stereo Track" },
                     importButton { "Import" }, exportButton { "Export" }, playButton { "Play" }, recordButton { "Record" };
    juce::Slider zoom;
    juce::Label status, levels;
    juce::OwnedArray<TrackRow> rows;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Component::SafePointer<juce::DialogWindow> settingsWindow;
    juce::ScopedMessageBox messageBox;
    juce::ValueTree observedTracks;

    static constexpr int toolbarHeight = 84, rowHeight = 96, headerWidth = 260;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EngineHarness)
};

} // namespace fermata
