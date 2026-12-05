#include "EngineHarness.h"

namespace fermata
{

namespace
{
    juce::String formatTime (SampleTime samples, double rate)
    {
        const double secs = samples / juce::jmax (1.0, rate);
        const int h = static_cast<int> (secs / 3600.0);
        const int m = static_cast<int> (std::fmod (secs / 60.0, 60.0));
        const double s = std::fmod (secs, 60.0);
        return juce::String (h) + ":" + juce::String (m).paddedLeft ('0', 2) + ":" + juce::String (s, 3).paddedLeft ('0', 6);
    }

    juce::String dbText (float linear)
    {
        return linear > 0.0f ? juce::String (juce::Decibels::gainToDecibels (linear), 1) : juce::String ("-inf");
    }
}

//==============================================================================
class EngineHarness::TrackRow : public juce::Component
{
public:
    TrackRow (EngineHarness& o, Uid uidIn) : owner (o), uid (uidIn)
    {
        for (auto* b : { &arm, &mute, &solo })
        {
            b->setClickingTogglesState (false);
            addAndMakeVisible (*b);
        }
        addAndMakeVisible (input);
        addAndMakeVisible (remove);

        arm.onClick  = [this] { ops().setTrackArmed (uid, ! data().armed); };
        mute.onClick = [this] { ops().setTrackMute (uid, ! data().mute); };
        solo.onClick = [this] { ops().setTrackSolo (uid, ! data().solo); };
        remove.onClick = [this] { ops().removeTrack (uid); };
        input.onChange = [this]
        {
            if (input.getSelectedId() > 0)
                ops().setTrackInput (uid, input.getSelectedId() - 1, data().numChannels);
        };
        refresh();
    }

    void refresh()
    {
        const auto d = data();
        arm.setToggleState (d.armed, juce::dontSendNotification);
        mute.setToggleState (d.mute, juce::dontSendNotification);
        solo.setToggleState (d.solo, juce::dontSendNotification);
        arm.setColour (juce::TextButton::buttonOnColourId, juce::Colours::darkred);

        input.clear (juce::dontSendNotification);
        const auto names = owner.workspace.getEngine().getInputChannelNames();
        for (int i = 0; i < names.size(); ++i)
        {
            auto label = d.numChannels == 2 && i + 1 < names.size() ? names[i] + " + " + names[i + 1] : names[i];
            input.addItem ("In: " + label, i + 1);
        }
        input.setSelectedId (d.input + 1, juce::dontSendNotification);
        repaint();
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (6).withWidth (headerWidth - 12);
        r.removeFromTop (22);
        auto buttons = r.removeFromTop (24);
        arm.setBounds (buttons.removeFromLeft (44));
        mute.setBounds (buttons.removeFromLeft (30).translated (4, 0));
        solo.setBounds (buttons.removeFromLeft (30).translated (8, 0));
        remove.setBounds (buttons.removeFromRight (24));
        r.removeFromTop (6);
        input.setBounds (r.removeFromTop (24));
    }

    void paint (juce::Graphics& g) override
    {
        const auto d = data();
        auto& session = owner.workspace.getSession();
        auto& engine = owner.workspace.getEngine();
        const auto bounds = getLocalBounds();

        g.setColour (juce::Colour (0xff1d1f24));
        g.fillRect (bounds);
        g.setColour (d.colour);
        g.fillRect (bounds.withWidth (4));
        g.setColour (juce::Colours::white);
        g.setFont (juce::FontOptions (14.0f, juce::Font::bold));
        g.drawText (d.name + (d.numChannels == 1 ? "  (mono)" : "  (stereo)"), 10, 4, headerWidth - 20, 18, juce::Justification::left);

        // Post-fader meter
        if (auto rt = engine.getTrackRuntime (uid))
        {
            auto meterArea = bounds.withX (headerWidth - 16).withWidth (10).reduced (0, 6);
            for (int ch = 0; ch < 2; ++ch)
            {
                const float level = juce::jlimit (0.0f, 1.0f, (juce::Decibels::gainToDecibels (rt->meters[(size_t) ch].getPeak()) + 60.0f) / 60.0f);
                auto bar = meterArea.withWidth (4).translated (ch * 5, 0);
                g.setColour (juce::Colours::black);
                g.fillRect (bar);
                g.setColour (rt->meters[(size_t) ch].getPeak() >= ChannelMeter::clipThreshold ? juce::Colours::red : juce::Colour (0xff5fd38a));
                g.fillRect (bar.withTop (bar.getBottom() - juce::roundToInt (level * bar.getHeight())));
            }
        }

        // Lanes: comp on top (tall), takes beneath (thin)
        auto lanes = bounds.withTrimmedLeft (headerWidth);
        const double spp = owner.samplesPerPixel();
        auto clips = session.getClips (uid);
        int maxLane = 0;
        for (auto& c : clips)
            maxLane = juce::jmax (maxLane, c.lane);

        const int compHeight = maxLane > 0 ? getHeight() * 2 / 3 : getHeight();
        const int takeHeight = maxLane > 0 ? (getHeight() - compHeight) / maxLane : 0;

        for (auto& c : clips)
        {
            const int x0 = lanes.getX() + static_cast<int> (c.start / spp);
            const int x1 = lanes.getX() + static_cast<int> (c.end() / spp);
            if (x1 < lanes.getX() || x0 > lanes.getRight())
                continue;

            juce::Rectangle<int> box (x0, c.lane == 0 ? 2 : compHeight + (c.lane - 1) * takeHeight + 1,
                                      juce::jmax (2, x1 - x0), c.lane == 0 ? compHeight - 4 : takeHeight - 2);
            g.setColour (d.colour.withAlpha (c.lane == 0 ? 0.30f : 0.15f));
            g.fillRect (box);

            // Waveform (first channel)
            std::vector<PeakBin> bins ((size_t) box.getWidth());
            if (owner.workspace.getWaveforms().getBins (c.source, 0, c.offset, spp, box.getWidth(), bins.data()))
            {
                g.setColour (d.colour.brighter (0.4f).withAlpha (c.lane == 0 ? 0.9f : 0.5f));
                const float mid = box.getCentreY(), half = box.getHeight() * 0.5f;
                for (int i = 0; i < box.getWidth(); ++i)
                    g.drawVerticalLine (box.getX() + i, mid - bins[(size_t) i].max * half, mid - bins[(size_t) i].min * half);
            }

            // Fades
            g.setColour (juce::Colours::white.withAlpha (0.6f));
            if (c.fadeIn > 0)
                g.drawLine ((float) box.getX(), (float) box.getBottom(), (float) (box.getX() + c.fadeIn / spp), (float) box.getY());
            if (c.fadeOut > 0)
                g.drawLine ((float) (box.getRight() - c.fadeOut / spp), (float) box.getY(), (float) box.getRight(), (float) box.getBottom());

            g.setColour (juce::Colours::white.withAlpha (0.8f));
            g.setFont (juce::FontOptions (11.0f));
            g.drawText (c.name, box.reduced (3), juce::Justification::topLeft);
        }

        // Live recording waveform
        if (auto live = engine.getLivePeaks (uid))
        {
            const auto status = engine.getRecordingStatus();
            const int n = live->getNumBins();
            const double binsPerPixel = spp / LivePeaks::samplesPerBin;
            g.setColour (juce::Colours::red.withAlpha (0.7f));
            const float mid = compHeight * 0.5f;
            PeakBin b;
            for (int px = 0; px < static_cast<int> (n / juce::jmax (1.0, binsPerPixel)); ++px)
            {
                if (live->read (0, static_cast<int> (px * binsPerPixel), 1, &b) == 1)
                    g.drawVerticalLine (lanes.getX() + static_cast<int> (status.startPosition / spp) + px,
                                        mid - b.max * mid, mid - b.min * mid);
            }
        }

        g.setColour (juce::Colours::black);
        g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());
    }

    TrackData data() const { return TrackData::fromTree (owner.workspace.getSession().findTrack (uid)); }
    EditOps& ops() { return owner.workspace.getEditOps(); }

    EngineHarness& owner;
    const Uid uid;
    juce::TextButton arm { "Arm" }, mute { "M" }, solo { "S" }, remove { "x" };
    juce::ComboBox input;
};

//==============================================================================
EngineHarness::EngineHarness (Workspace& ws) : workspace (ws)
{
    for (auto* b : { &newButton, &openButton, &saveButton, &saveAsButton, &settingsButton, &addMonoButton,
                     &addStereoButton, &importButton, &exportButton, &playButton, &recordButton })
        addAndMakeVisible (*b);

    zoom.setSliderStyle (juce::Slider::LinearHorizontal);
    zoom.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
    zoom.setRange (0.0, 1.0);
    zoom.setValue (0.5);
    zoom.onValueChange = [this] { repaint(); for (auto* r : rows) r->repaint(); };
    addAndMakeVisible (zoom);

    status.setFont (juce::FontOptions (13.0f));
    levels.setFont (juce::FontOptions (13.0f));
    status.setColour (juce::Label::textColourId, juce::Colours::lightgrey);
    levels.setColour (juce::Label::textColourId, juce::Colours::lightgrey);
    addAndMakeVisible (status);
    addAndMakeVisible (levels);

    newButton.onClick = [this] { workspace.newUntitledSession(); };
    openButton.onClick = [this] { chooseAndOpen(); };
    saveButton.onClick = [this] { if (auto r = workspace.saveSession(); r.failed()) showError (r.getErrorMessage()); };
    saveAsButton.onClick = [this] { chooseAndSaveAs(); };
    settingsButton.onClick = [this] { showAudioSettings(); };
    addMonoButton.onClick = [this] { workspace.getEditOps().addTrack ({}, 1, 0); };
    addStereoButton.onClick = [this] { workspace.getEditOps().addTrack ({}, 2, 0); };
    importButton.onClick = [this] { chooseAndImport(); };
    exportButton.onClick = [this] { chooseAndExport(); };
    playButton.onClick = [this] { workspace.getEngine().togglePlayStop(); };
    recordButton.onClick = [this]
    {
        if (workspace.getEngine().isRecording())
            workspace.getEngine().stop();
        else if (auto r = workspace.startRecording(); r.failed())
            showError (r.getErrorMessage());
    };

    workspace.addChangeListener (this);
    workspace.getEngine().addChangeListener (this);
    workspace.getWaveforms().addChangeListener (this);
    workspace.getEngine().onError = [this] (const juce::String& m) { showError (m); };

    setWantsKeyboardFocus (true);
    rebuildRows();
    startTimerHz (30);
}

EngineHarness::~EngineHarness()
{
    workspace.getEngine().onError = nullptr;
    workspace.removeChangeListener (this);
    workspace.getEngine().removeChangeListener (this);
    workspace.getWaveforms().removeChangeListener (this);
    workspace.getDeviceManager().removeChangeListener (this);
    if (observedTracks.isValid())
        observedTracks.removeListener (this);
}

void EngineHarness::changeListenerCallback (juce::ChangeBroadcaster* source)
{
    if (source == &workspace)
        rebuildRows();

    if (source == &workspace.getDeviceManager())
    {
        workspace.saveDeviceSettings();
        for (auto* r : rows)
            r->refresh();
    }

    playButton.setButtonText (workspace.getEngine().isPlaying() ? "Stop" : "Play");
    recordButton.setButtonText (workspace.getEngine().isRecording() ? "Stop Rec" : "Record");
    repaint();
    for (auto* r : rows)
        r->repaint();
}

void EngineHarness::valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&)
{
    for (auto* r : rows)
        r->refresh();
    repaint();
}

void EngineHarness::rebuildRows()
{
    if (observedTracks.isValid())
        observedTracks.removeListener (this);

    observedTracks = workspace.getSession().getTracksTree();
    observedTracks.addListener (this);

    rows.clear();
    for (auto& t : workspace.getSession().getTracks())
        addAndMakeVisible (rows.add (new TrackRow (*this, t.uid)));

    resized();
    repaint();
}

void EngineHarness::timerCallback()
{
    auto& engine = workspace.getEngine();
    const auto rate = workspace.getSession().getSampleRate();
    const auto dev = engine.getDeviceStatus();

    juce::String s;
    s << formatTime (engine.getPosition(), rate) << "    ";
    if (dev.open)
        s << dev.deviceName << " (" << dev.typeName << "), " << juce::String (dev.sampleRate / 1000.0, 1) << " kHz, "
          << dev.bufferSize << " samples, latency " << juce::String ((dev.inputLatency + dev.outputLatency) * 1000.0 / juce::jmax (1.0, dev.sampleRate), 1)
          << " ms, dropouts " << dev.xruns + dev.engineOverloads;
    else
        s << "No audio device: open Audio Settings";
    if (dev.sessionRateMismatch)
        s << "    RATE MISMATCH: session is " << juce::String (rate / 1000.0, 1) << " kHz";
    if (dev.recordSecondsAvailable >= 0)
        s << "    disk: " << juce::String (dev.recordSecondsAvailable / 3600.0, 1) << " h";
    s << "    " << (workspace.sessionHasFile() ? workspace.getSession().getFile().getFileNameWithoutExtension() : juce::String ("Untitled"))
      << (workspace.getSession().hasUnsavedChanges() ? " *" : "");
    status.setText (s, juce::dontSendNotification);

    const auto loud = engine.getMasterLoudness();
    juce::String l;
    l << "Master " << dbText (engine.getMasterMeter (0).getPeak()) << " / " << dbText (engine.getMasterMeter (1).getPeak()) << " dBFS"
      << "    M " << juce::String (loud.momentary, 1) << "  S " << juce::String (loud.shortTerm, 1)
      << "  I " << juce::String (loud.integrated, 1) << " LUFS   TP " << juce::String (loud.truePeakDb, 1)
      << " dBTP   corr " << juce::String (loud.correlation, 2) << "    Inputs:";
    const auto names = engine.getInputChannelNames();
    for (int i = 0; i < juce::jmin (8, names.size()); ++i)
        l << "  " << names[i] << " " << dbText (engine.getInputMeter (i).getPeak()) << (engine.getInputMeter (i).hasClipped() ? "!" : "");
    levels.setText (l, juce::dontSendNotification);

    for (auto* r : rows)
        r->repaint();
    repaint (timelineArea());
}

juce::Rectangle<int> EngineHarness::timelineArea() const
{
    return getLocalBounds().withTrimmedTop (toolbarHeight).withTrimmedLeft (headerWidth);
}

double EngineHarness::samplesPerPixel() const
{
    // zoom 0 = 10 samples/px, 1 = 100k samples/px
    return std::pow (10.0, 1.0 + 4.0 * (1.0 - zoom.getValue()));
}

void EngineHarness::resized()
{
    auto r = getLocalBounds();
    auto bar = r.removeFromTop (34).reduced (4);
    for (auto* b : { &newButton, &openButton, &saveButton, &saveAsButton, &settingsButton, &addMonoButton,
                     &addStereoButton, &importButton, &exportButton })
        b->setBounds (bar.removeFromLeft (b->getBestWidthForHeight (26) + 16).reduced (2, 0));
    recordButton.setBounds (bar.removeFromRight (90).reduced (2, 0));
    playButton.setBounds (bar.removeFromRight (70).reduced (2, 0));
    zoom.setBounds (bar.removeFromRight (160));

    status.setBounds (r.removeFromTop (24).reduced (6, 0));
    levels.setBounds (r.removeFromTop (26).reduced (6, 0));

    for (auto* row : rows)
        row->setBounds (r.removeFromTop (rowHeight));
}

void EngineHarness::paint (juce::Graphics& g)
{
    g.fillAll (juce::Colour (0xff15161a));
}

void EngineHarness::paintOverChildren (juce::Graphics& g)
{
    auto area = timelineArea();
    const int x = area.getX() + static_cast<int> (workspace.getEngine().getPosition() / samplesPerPixel());
    g.setColour (juce::Colours::orange);
    g.drawVerticalLine (x, (float) area.getY(), (float) area.getBottom());
}

void EngineHarness::mouseDown (const juce::MouseEvent& e)
{
    if (timelineArea().contains (e.getPosition()))
        workspace.getEngine().setPosition (static_cast<SampleTime> ((e.x - timelineArea().getX()) * samplesPerPixel()));
}

bool EngineHarness::keyPressed (const juce::KeyPress& key)
{
    auto& engine = workspace.getEngine();
    auto& ops = workspace.getEditOps();

    if (key == juce::KeyPress::spaceKey)                        { engine.togglePlayStop(); return true; }
    if (key == juce::KeyPress::homeKey)                         { engine.setPosition (0); return true; }
    if (key.getTextCharacter() == 'r')                          { recordButton.triggerClick(); return true; }
    if (key.getTextCharacter() == 's')                          { ops.splitAt (engine.getPosition()); return true; }
    if (key == juce::KeyPress ('z', juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier, 0)) { ops.redo(); return true; }
    if (key == juce::KeyPress ('z', juce::ModifierKeys::commandModifier, 0)) { ops.undo(); return true; }
    return false;
}

//==============================================================================
void EngineHarness::showAudioSettings()
{
    auto* selector = new juce::AudioDeviceSelectorComponent (workspace.getDeviceManager(), 0, 32, 2, 2, false, false, false, false);
    selector->setSize (560, 460);

    juce::DialogWindow::LaunchOptions o;
    o.content.setOwned (selector);
    o.dialogTitle = "Audio Settings";
    o.dialogBackgroundColour = juce::Colour (0xff22242a);
    o.escapeKeyTriggersCloseButton = true;
    o.useNativeTitleBar = true;
    o.resizable = true;
    settingsWindow = o.launchAsync();

    // Persist whatever the user chooses (the device manager broadcasts on every change).
    workspace.getDeviceManager().addChangeListener (this);
}

void EngineHarness::showError (const juce::String& message)
{
    messageBox = juce::AlertWindow::showScopedAsync (juce::MessageBoxOptions()
                                                         .withIconType (juce::MessageBoxIconType::WarningIcon)
                                                         .withTitle ("Fermata")
                                                         .withMessage (message)
                                                         .withButton ("OK", 0),
                                                     nullptr);
}

void EngineHarness::chooseAndOpen()
{
    chooser = std::make_unique<juce::FileChooser> ("Open session", Workspace::getDefaultProjectsFolder(), "*.fermata");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this] (const juce::FileChooser& fc)
                          {
                              if (fc.getResult() != juce::File())
                                  if (auto r = workspace.openSession (fc.getResult()); r.failed())
                                      showError (r.getErrorMessage());
                          });
}

void EngineHarness::chooseAndSaveAs()
{
    chooser = std::make_unique<juce::FileChooser> ("Save session as", Workspace::getDefaultProjectsFolder(), "*.fermata");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this] (const juce::FileChooser& fc)
                          {
                              if (fc.getResult() != juce::File())
                                  if (auto r = workspace.saveSessionAs (fc.getResult()); r.failed())
                                      showError (r.getErrorMessage());
                          });
}

void EngineHarness::chooseAndImport()
{
    chooser = std::make_unique<juce::FileChooser> ("Import audio", juce::File(), workspace.getFormatManager().getWildcardForAllFormats());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                              | juce::FileBrowserComponent::canSelectMultipleItems,
                          [this] (const juce::FileChooser& fc)
                          {
                              if (! fc.getResults().isEmpty())
                                  workspace.importFiles (fc.getResults(), 0, workspace.getEngine().getPosition(),
                                                         [this] (juce::Result r) { if (r.failed()) showError (r.getErrorMessage()); });
                          });
}

void EngineHarness::chooseAndExport()
{
    chooser = std::make_unique<juce::FileChooser> ("Export mix (WAV 24-bit)", Workspace::getDefaultProjectsFolder().getChildFile ("Mix.wav"), "*.wav");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting,
                          [this] (const juce::FileChooser& fc)
                          {
                              if (fc.getResult() == juce::File())
                                  return;
                              ExportSettings s;
                              s.file = fc.getResult().withFileExtension (".wav");
                              s.bitDepth = 24;
                              workspace.exportMix (s, [this] (juce::Result r, ExportReport report)
                              {
                                  if (r.failed())
                                      showError (r.getErrorMessage());
                                  else
                                      showError ("Exported. Integrated loudness " + juce::String (report.loudness.integrated, 1)
                                                 + " LUFS, true peak " + juce::String (report.loudness.truePeakDb, 1) + " dBTP.");
                              });
                          });
}

} // namespace fermata
