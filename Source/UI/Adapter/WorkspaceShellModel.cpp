#include "WorkspaceShellModel.h"
#include "TakeWaveform.h"
#include "../Model/AudioMath.h"
#include "../Theme/FermataTheme.h"

#include <juce_audio_utils/juce_audio_utils.h>

#include <set>

namespace fermata::ui
{

namespace
{
    // Take notes and verdicts are kept in the session's free-form UI state (saved with the
    // session, never in the undo history).
    const juce::Identifier takeNotesType { "TAKE_NOTES" };
    const juce::Identifier takeNoteType  { "TAKE_NOTE" };
    const juce::Identifier noteProperty  { "note" };
    const juce::Identifier verdictProperty { "verdict" };

    // Mix settings kept with the session (UI state)
    const juce::Identifier mixType { "MIX" };
    const juce::Identifier targetLufsProperty { "targetLufs" };
    const juce::Identifier targetTruePeakProperty { "targetTruePeak" };

    const juce::String dot (juce::CharPointer_UTF8 (" \xc2\xb7 "));
    const juce::String enDash (juce::CharPointer_UTF8 ("\xe2\x80\x93"));

    float linearToDb (float linear) noexcept
    {
        return juce::jmax (silenceDb, gainToDb (linear));
    }

    float lufsOrSilence (float v) noexcept
    {
        return std::isfinite (v) ? v : silenceDb;
    }

    juce::String minutesSeconds (double seconds)
    {
        const auto s = juce::jmax (0, (int) std::floor (seconds));
        if (s >= 3600)
            return juce::String (s / 3600) + ":" + juce::String ((s / 60) % 60).paddedLeft ('0', 2) + ":" + juce::String (s % 60).paddedLeft ('0', 2);

        return juce::String (s / 60) + ":" + juce::String (s % 60).paddedLeft ('0', 2);
    }

    juce::String hoursMinutes (double seconds)
    {
        const auto m = juce::jmax (0, (int) (seconds / 60.0));
        return m >= 60 ? juce::String (m / 60) + " h " + juce::String (m % 60) + " min"
                       : juce::String (m) + " min";
    }

    juce::String rateText (double rate)
    {
        const auto k = rate / 1000.0;
        return (juce::approximatelyEqual (k, std::round (k)) ? juce::String ((int) std::round (k)) : juce::String (k, 1)) + " kHz";
    }

    MeterReading readMeter (const ChannelMeter& m) noexcept
    {
        return { linearToDb (m.getPeak()), linearToDb (m.getRms()), m.getPeakHold() >= ChannelMeter::clipThreshold };
    }

    void combine (MeterReading& a, const MeterReading& b) noexcept
    {
        a.peakDb = juce::jmax (a.peakDb, b.peakDb);
        a.rmsDb = juce::jmax (a.rmsDb, b.rmsDb);
        a.clipped = a.clipped || b.clipped;
    }
}

//==============================================================================
/** The take being recorded, from the engine's live peaks (256 samples per bin). */
class WorkspaceShellModel::LiveWaveform : public WaveformSource
{
public:
    explicit LiveWaveform (const WorkspaceShellModel& m) : owner (m) {}

    void setTrack (Uid t) noexcept { track = t; }

    juce::int64 getLengthInSamples() const override { return owner.getTimelineLengthSamples(); }
    double getSampleRate() const override           { return owner.sampleRate(); }
    int getNumChannels() const override             { return 1; }

    juce::uint32 getVersion() const override
    {
        return (juce::uint32) (owner.engine().getRecordingStatus().samplesRecorded / LivePeaks::samplesPerBin);
    }

    void getBins (int channel, juce::int64 startSample, int numBins, double samplesPerBin,
                  std::vector<Bin>& out) const override
    {
        out.assign ((size_t) juce::jmax (0, numBins), {});

        const auto peaks = owner.engine().getLivePeaks (track);

        if (peaks == nullptr || samplesPerBin <= 0.0 || numBins <= 0)
            return;

        const auto origin = owner.engine().getRecordingStatus().startPosition;
        const double perLive = LivePeaks::samplesPerBin;
        const auto firstLive = juce::jmax (0, (int) std::floor ((double) (startSample - origin) / perLive));
        const auto endLive = juce::jmin (peaks->getNumBins(),
                                         (int) std::ceil (((double) startSample + numBins * samplesPerBin - (double) origin) / perLive));

        if (endLive <= firstLive)
            return;

        scratch.resize ((size_t) (endLive - firstLive));
        const auto got = peaks->read (juce::jmin (channel, peaks->getNumChannels() - 1), firstLive, endLive - firstLive, scratch.data());

        if (samplesPerBin <= perLive)
        {
            // Zoomed in further than the live resolution: each output bin looks up one live bin.
            for (int o = 0; o < numBins; ++o)
            {
                const auto live = (int) std::floor (((double) startSample + o * samplesPerBin - (double) origin) / perLive) - firstLive;
                if (live >= 0 && live < got)
                    out[(size_t) o] = { scratch[(size_t) live].min, scratch[(size_t) live].max, scratch[(size_t) live].rms };
            }
            return;
        }

        squares.assign ((size_t) numBins, 0.0f);
        counts.assign ((size_t) numBins, 0);

        for (int j = 0; j < got; ++j)
        {
            const auto t = (double) origin + (firstLive + j) * perLive;
            const auto o = (int) std::floor ((t - (double) startSample) / samplesPerBin);

            if (o < 0 || o >= numBins)
                continue;

            const auto& in = scratch[(size_t) j];
            auto& b = out[(size_t) o];

            if (counts[(size_t) o]++ == 0)
            {
                b.min = in.min;
                b.max = in.max;
            }
            else
            {
                b.min = juce::jmin (b.min, in.min);
                b.max = juce::jmax (b.max, in.max);
            }

            squares[(size_t) o] += in.rms * in.rms;
        }

        for (int o = 0; o < numBins; ++o)
            if (counts[(size_t) o] > 0)
                out[(size_t) o].rms = std::sqrt (squares[(size_t) o] / (float) counts[(size_t) o]);
    }

private:
    const WorkspaceShellModel& owner;
    Uid track = 0;
    mutable std::vector<PeakBin> scratch;
    mutable std::vector<float> squares;
    mutable std::vector<int> counts;
};

//==============================================================================
WorkspaceShellModel::WorkspaceShellModel (Workspace& ws)
    : workspace (ws),
      liveWaveform (std::make_unique<LiveWaveform> (*this))
{
    compWaveform = std::make_unique<TakeWaveform> (*this);
    editWaveform = std::make_unique<HeardWaveform> (*this);

    showError = [] (const juce::String& title, const juce::String& message)
    {
        juce::AlertWindow::showAsync (juce::MessageBoxOptions()
                                          .withIconType (juce::MessageBoxIconType::WarningIcon)
                                          .withTitle (title)
                                          .withMessage (message)
                                          .withButton ("OK", 0),
                                      nullptr);
    };

    workspace.addChangeListener (this);
    workspace.getEngine().addChangeListener (this);
    workspace.getWaveforms().addChangeListener (this);
    workspace.getDeviceManager().addChangeListener (this);
    workspace.getPitch().addChangeListener (this);
    workspace.getPractice().addChangeListener (this);

    workspace.getEngine().onError = [this] (const juce::String& message)
    {
        if (showError)
            showError ("Recording problem", message);
    };

    attachToSession();
    repairModel = createRepairModel (*this);
}

WorkspaceShellModel::~WorkspaceShellModel()
{
    repairModel.reset();

    if (audioSettingsWindow != nullptr)
        delete audioSettingsWindow.getComponent();

    endGesture();

    workspace.getEngine().onError = nullptr;
    workspace.getPractice().removeChangeListener (this);
    workspace.getPitch().removeChangeListener (this);
    workspace.getDeviceManager().removeChangeListener (this);
    workspace.getWaveforms().removeChangeListener (this);
    workspace.getEngine().removeChangeListener (this);
    workspace.removeChangeListener (this);
    attachedState.removeListener (this);
}

//==============================================================================
void WorkspaceShellModel::attachToSession()
{
    selectedTake = 0;

    // A gesture belongs to the EditOps of the session it started in; if that session has gone,
    // its EditOps has too, so the gesture must not touch it again.
    if (gesture != nullptr)
    {
        [[maybe_unused]] auto* abandoned = gesture.release();
        gestureOps = nullptr;
    }

    attachedState.removeListener (this);
    attachedState = session().getState();
    attachedState.addListener (this);
    loudnessHistory.clear();
    clearAudition();   // a session saved mid-audition opens on its comp
    pitchCaches.clear();
    pitchJobs.clear();
    pitchTrack = 0;
    practiceTakeChoice = 0;
    practiceJob = nullptr;
    practiceErrors.clear();
    structureChanged();
}

void WorkspaceShellModel::structureChanged()
{
    ++structureVersion;
    lanesDirty = true;
    compDirty = true;
    ++compVersion;
    ++pitchVersion;
    ++practiceVersion;
    editDirty = true;
    ++editVersion;
}

void WorkspaceShellModel::changeListenerCallback (juce::ChangeBroadcaster* source)
{
    if (source == &workspace)
    {
        attachToSession();   // a new session replaced the old one
    }
    else if (source == &workspace.getWaveforms())
    {
        ++waveformVersion;   // peaks finished building
    }
    else if (source == &workspace.getPitch())
    {
        ++pitchVersion;      // an analysis or render started or finished
        ++editVersion;       // a finished render changes what is heard
    }
    else if (source == &workspace.getPractice())
    {
        ++practiceVersion;   // a score was imported or a report finished
    }
    else if (source == &workspace.getDeviceManager())
    {
        workspace.saveDeviceSettings();
        structureChanged();  // input names and counts may have changed
    }
    else
    {
        lanesDirty = true;   // transport: a recording started or stopped

        if (engine().isRecording())
            selectedTake = 0;  // the inspector follows the new take
    }
}

bool WorkspaceShellModel::isUiState (const juce::ValueTree& tree) const
{
    for (auto t = tree; t.isValid(); t = t.getParent())
        if (t.hasType (ids::UI_STATE))
            return true;

    return false;
}

void WorkspaceShellModel::valueTreePropertyChanged (juce::ValueTree& tree, const juce::Identifier& property)
{
    changedSinceCheck = true;

    if (isPitchSettingsNode (tree))
        ++pitchVersion;      // tuning, key or reference A (also on undo)

    if (isUiState (tree))
        return;

    ++editVersion;   // every session change can be heard, and is a step in the edit history

    if (tree.hasType (ids::PITCH))
    {
        ++pitchVersion;      // a source's corrections
    }
    else if (tree.hasType (ids::TRACK))
    {
        if (property == ids::name || property == ids::colour || property == ids::input || property == ids::numChannels)
            structureChanged();
    }
    else if (tree.hasType (ids::CLIP))
    {
        lanesDirty = true;
        compDirty = true;
        editDirty = true;
        ++compVersion;
        ++pitchVersion;
    }
    else if (tree.hasType (ids::SESSION) && property == ids::sampleRate)
    {
        structureChanged();
    }
}

void WorkspaceShellModel::valueTreeChildAdded (juce::ValueTree& parent, juce::ValueTree& child)
{
    changedSinceCheck = true;

    if (! isUiState (parent) && ! child.hasType (ids::UI_STATE))
        structureChanged();
}

void WorkspaceShellModel::valueTreeChildRemoved (juce::ValueTree& parent, juce::ValueTree& child, int)
{
    changedSinceCheck = true;

    if (! isUiState (parent) && ! child.hasType (ids::UI_STATE))
        structureChanged();
}

void WorkspaceShellModel::valueTreeChildOrderChanged (juce::ValueTree& parent, int, int)
{
    changedSinceCheck = true;

    if (! isUiState (parent))
        structureChanged();
}

void WorkspaceShellModel::valueTreeRedirected (juce::ValueTree&)
{
    changedSinceCheck = true;

    structureChanged();
}

//==============================================================================
double WorkspaceShellModel::sampleRate() const
{
    const auto r = session().getSampleRate();
    return r > 0.0 ? r : 48000.0;
}

void WorkspaceShellModel::report (const juce::String& title, const juce::Result& result)
{
    if (result.failed() && showError)
        showError (title, result.getErrorMessage());
}

//==============================================================================
juce::String WorkspaceShellModel::getSessionTitle() const
{
    const auto file = session().getFile();
    return file == juce::File() ? juce::String ("Untitled session") : file.getFileNameWithoutExtension();
}

juce::String WorkspaceShellModel::getSessionSubtitle() const
{
    const auto takes = session().getLastTakeNumber();
    const auto imported = getImportedFileCount();
    const auto importedText = juce::String (imported) + (imported == 1 ? " imported file" : " imported files");
    juce::String text;

    if (takes > 0)
        text = takes == 1 ? juce::String ("1 take") : juce::String (takes) + " takes";

    if (imported > 0)
        text = text.isEmpty() ? importedText : text + dot + importedText;

    if (text.isEmpty())
        text = "No takes yet";

    if (workspace.sessionHasFile() && hasUnsavedChanges())
        text << dot << "Edited";

    return text;
}

int WorkspaceShellModel::getImportedFileCount() const
{
    std::set<Uid> played;
    for (const auto& t : tracks())
        for (const auto& c : session().getClips (t.uid))
            played.insert (c.source);

    int count = 0;
    for (const auto& s : session().getSources())
        if (s.origin == "imported" && s.take <= 0 && played.count (s.uid) > 0)
            ++count;

    return count;
}

juce::String WorkspaceShellModel::getDeviceName() const
{
    const auto status = engine().getDeviceStatus();
    return status.open ? status.deviceName : juce::String ("No audio device");
}

juce::String WorkspaceShellModel::getDeviceDetail() const
{
    const auto status = engine().getDeviceStatus();

    if (! status.open)
        return "Choose your interface";

    const auto bits = (int) session().getState().getProperty (ids::recordBitDepth, 24);
    auto latency = status.inputLatency + status.outputLatency;
    if (latency <= 0)
        latency = 2 * status.bufferSize;

    const auto ms = status.sampleRate > 0 ? 1000.0 * latency / status.sampleRate : 0.0;

    return rateText (status.sampleRate) + dot + juce::String (bits) + "-bit" + dot
         + juce::String (status.bufferSize) + " smp" + dot + juce::String (ms, 1) + " ms";
}

bool WorkspaceShellModel::isDeviceHealthy() const
{
    const auto status = engine().getDeviceStatus();
    return status.open && ! status.sessionRateMismatch;
}

void WorkspaceShellModel::showAudioSettings()
{
    if (audioSettingsWindow != nullptr)
    {
        audioSettingsWindow->toFront (true);
        return;
    }

    auto selector = std::make_unique<juce::AudioDeviceSelectorComponent> (workspace.getDeviceManager(),
                                                                          0, AudioEngine::maxInputs,
                                                                          0, 2,
                                                                          false, false, false, false);
    selector->setSize (560, 440);

    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned (selector.release());
    options.dialogTitle = "Audio settings";
    options.dialogBackgroundColour = palette::panel;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = false;
    audioSettingsWindow = options.launchAsync();
}

//==============================================================================
bool WorkspaceShellModel::hasUnsavedChanges() const
{
    // Session::hasUnsavedChanges hashes the whole session, so it only runs when something
    // changed, and at most once a second while edits keep coming (they count as unsaved
    // meanwhile; an undo back to the saved state is caught by the next check).
    const auto now = juce::Time::getMillisecondCounterHiRes() * 0.001;

    if (unsavedCheckedAt >= 0.0 && ! changedSinceCheck)
        return unsavedCache;

    if (unsavedCheckedAt >= 0.0 && now - unsavedCheckedAt < 1.0)
        return true;

    unsavedCheckedAt = now;
    changedSinceCheck = false;
    unsavedCache = session().hasUnsavedChanges();
    return unsavedCache;
}

double WorkspaceShellModel::getPreferredSampleRate() const
{
    const auto status = engine().getDeviceStatus();
    return status.open && status.sampleRate > 0 ? status.sampleRate : sampleRate();
}

juce::Result WorkspaceShellModel::newSession (const juce::String& name, double rate)
{
    auto r = workspace.newSession (getProjectsFolder(), name, rate);
    unsavedCheckedAt = -1.0;
    return r;
}

juce::Result WorkspaceShellModel::openSession (const juce::File& file)
{
    auto r = workspace.openSession (file);
    unsavedCheckedAt = -1.0;
    return r;
}

juce::Result WorkspaceShellModel::saveSession()
{
    auto r = workspace.saveSession();
    unsavedCheckedAt = -1.0;
    return r;
}

juce::Result WorkspaceShellModel::saveSessionAs (const juce::File& file)
{
    auto r = workspace.saveSessionAs (file);
    unsavedCheckedAt = -1.0;
    return r;
}

void WorkspaceShellModel::importAudio (const juce::Array<juce::File>& files, std::function<void (juce::Result)> done)
{
    workspace.importFiles (files, 0, engine().getPosition(), std::move (done));
}

void WorkspaceShellModel::undo()
{
    endGesture();
    ops().undo();
    unsavedCheckedAt = -1.0;
}

void WorkspaceShellModel::redo()
{
    endGesture();
    ops().redo();
    unsavedCheckedAt = -1.0;
}

//==============================================================================
void WorkspaceShellModel::beginGesture (const juce::String& name)
{
    endGesture();
    gestureOps = &ops();
    gesture = std::make_unique<EditOps::Gesture> (ops(), name);
}

void WorkspaceShellModel::endGesture()
{
    gesture.reset();
    gestureOps = nullptr;
}

//==============================================================================
std::vector<WorkspaceShellModel::InputSlot> WorkspaceShellModel::getInputSlots() const
{
    std::vector<InputSlot> slots;
    juce::BigInteger used;

    for (const auto& t : tracks())
    {
        slots.push_back ({ t.uid, t.input, t.numChannels });
        used.setRange (t.input, t.numChannels, true);
    }

    const auto hardware = engine().getInputChannelNames();

    for (int ch = 0; ch < hardware.size() && (int) slots.size() < minimumInputCards; ++ch)
        if (! used[ch])
            slots.push_back ({ 0, ch, 1 });

    return slots;
}

juce::String WorkspaceShellModel::portName (int hardwareInput, int numChannels) const
{
    const auto names = engine().getInputChannelNames();

    auto nameOf = [&] (int ch)
    {
        const auto n = names[ch].trim();
        return n.isNotEmpty() ? n : "Input " + juce::String (ch + 1);
    };

    return numChannels >= 2 ? nameOf (hardwareInput) + " + " + nameOf (hardwareInput + 1)
                            : nameOf (hardwareInput);
}

int WorkspaceShellModel::getNumInputs() const
{
    return (int) getInputSlots().size();
}

InputInfo WorkspaceShellModel::getInputInfo (int input) const
{
    const auto slots = getInputSlots();

    if (! juce::isPositiveAndBelow (input, (int) slots.size()))
        return {};

    const auto& slot = slots[(size_t) input];
    InputInfo info;

    info.hasTrack = slot.track != 0;
    info.firstChannel = slot.hardwareInput;
    info.numChannels = slot.numChannels;

    if (slot.track != 0)
    {
        const auto t = TrackData::fromTree (session().findTrack (slot.track));
        info.name = t.name;
        info.port = portName (t.input, t.numChannels) + dot + (t.numChannels >= 2 ? "stereo" : "mono");
        info.armed = t.armed;
        info.monitoring = t.monitor != MonitorMode::off;
    }
    else
    {
        info.name = "Input " + juce::String (slot.hardwareInput + 1);
        info.port = portName (slot.hardwareInput, 1) + dot + "arm to add to the session";
        info.armed = false;
        info.monitoring = false;
    }

    return info;
}

MeterReading WorkspaceShellModel::getInputMeter (int input) const
{
    const auto slots = getInputSlots();

    if (! juce::isPositiveAndBelow (input, (int) slots.size()))
        return {};

    const auto& slot = slots[(size_t) input];
    auto reading = readMeter (engine().getInputMeter (slot.hardwareInput));

    for (int ch = 1; ch < slot.numChannels; ++ch)
        combine (reading, readMeter (engine().getInputMeter (slot.hardwareInput + ch)));

    return reading;
}

Uid WorkspaceShellModel::trackForInput (int input, bool createIfNeeded)
{
    const auto slots = getInputSlots();

    if (! juce::isPositiveAndBelow (input, (int) slots.size()))
        return 0;

    const auto& slot = slots[(size_t) input];

    if (slot.track != 0 || ! createIfNeeded)
        return slot.track;

    return ops().addTrack ("Input " + juce::String (slot.hardwareInput + 1), 1, slot.hardwareInput);
}

void WorkspaceShellModel::setInputArmed (int input, bool on)
{
    EditOps::Gesture g (ops(), on ? "Arm Input" : "Disarm Input");

    if (const auto track = trackForInput (input, on))
        ops().setTrackArmed (track, on);
}

void WorkspaceShellModel::setInputMonitoring (int input, bool on)
{
    EditOps::Gesture g (ops(), on ? "Monitor Input" : "Stop Monitoring");

    if (const auto track = trackForInput (input, on))
        ops().setTrackMonitor (track, on ? MonitorMode::on : MonitorMode::off);
}

void WorkspaceShellModel::setInputName (int input, const juce::String& name)
{
    const auto trimmed = name.trim();

    if (trimmed.isEmpty())
        return;

    EditOps::Gesture g (ops(), "Rename Track");

    if (const auto track = trackForInput (input, true))
        ops().setTrackName (track, trimmed);
}

juce::StringArray WorkspaceShellModel::getHardwareInputNames() const
{
    auto names = engine().getInputChannelNames();

    for (int i = 0; i < names.size(); ++i)
        if (names[i].trim().isEmpty())
            names.set (i, "Input " + juce::String (i + 1));

    return names;
}

void WorkspaceShellModel::addInputTrack (int firstChannel, int numChannels)
{
    numChannels = juce::jlimit (1, 2, numChannels);
    const auto name = numChannels == 1 ? "Input " + juce::String (firstChannel + 1)
                                       : "Inputs " + juce::String (firstChannel + 1) + " + " + juce::String (firstChannel + 2);
    EditOps::Gesture g (ops(), "Add Input");
    ops().addTrack (name, numChannels, juce::jmax (0, firstChannel));
}

void WorkspaceShellModel::setInputSource (int input, int firstChannel, int numChannels)
{
    EditOps::Gesture g (ops(), "Change Input");

    if (const auto track = trackForInput (input, true))
        ops().setTrackInput (track, juce::jmax (0, firstChannel), juce::jlimit (1, 2, numChannels));
}

void WorkspaceShellModel::removeInput (int input)
{
    if (const auto track = trackForInput (input, false))
        ops().removeTrack (track);
}

//==============================================================================
int WorkspaceShellModel::currentTake() const
{
    const auto status = engine().getRecordingStatus();

    if (status.active)
        return status.take;

    const auto last = session().getLastTakeNumber();
    return selectedTake > 0 && selectedTake <= last ? selectedTake : juce::jmax (1, last);
}

void WorkspaceShellModel::selectTakeLane (int lane)
{
    ensureLanes();

    if (juce::isPositiveAndBelow (lane, (int) lanes.size()) && ! lanes[(size_t) lane].live)
        selectedTake = lanes[(size_t) lane].take;
}

void WorkspaceShellModel::addMarkerAtPlayhead()
{
    const auto count = (int) session().getMarkers().size();
    ops().addMarker (MarkerKind::marker, "Marker " + juce::String (count + 1), engine().getPosition());
}

TransportState WorkspaceShellModel::getTransportState() const
{
    auto& e = engine();
    TransportState t;
    t.recording = e.isRecording();
    t.playing = e.isPlaying() && ! t.recording;
    t.looping = e.isLoopEnabled();
    t.positionSamples = e.getPosition();
    t.sampleRate = sampleRate();
    t.currentTakeNumber = currentTake();

    for (const auto& track : tracks())
        t.armed = t.armed || track.armed;

    if (t.recording)
    {
        const auto status = e.getRecordingStatus();
        t.positionDetail = "Take " + juce::String (status.take) + dot
                         + minutesSeconds ((double) status.samplesRecorded / t.sampleRate) + " so far";
    }
    else
    {
        // Name the movement or marker the playhead is in.
        const MarkerData* best = nullptr;
        const auto markers = session().getMarkers();

        for (const auto& m : markers)
        {
            if (m.kind == MarkerKind::punch || m.start > t.positionSamples)
                continue;

            if (m.kind == MarkerKind::region && t.positionSamples >= m.end)
                continue;

            if (best == nullptr || m.start >= best->start)
                best = &m;
        }

        if (best != nullptr)
            t.positionDetail = best->name;
    }

    return t;
}

void WorkspaceShellModel::perform (TransportCommand command)
{
    auto& e = engine();

    switch (command)
    {
        case TransportCommand::goToStart:
            if (! e.isRecording())
                e.setPosition (0);
            break;

        case TransportCommand::stop:
            e.stop();
            break;

        case TransportCommand::play:
            if (! e.isPlaying())
                report ("Couldn't play", e.play());
            break;

        case TransportCommand::record:
        {
            if (e.isRecording())
            {
                e.stop();
                break;
            }

            // Check what the user can fix before Workspace::startRecording, which saves an
            // untitled session into a new project folder before it looks at the device.
            if (! e.getDeviceStatus().open)
            {
                if (showError)
                    showError ("Couldn't start recording",
                               "No audio interface is connected. Choose yours in Audio settings, then press record again.");
                break;
            }

            // A brand-new session: record the first input rather than asking to arm it first.
            if (tracks().empty() && getNumInputs() > 0)
                setInputArmed (0, true);

            if (! getTransportState().armed)
            {
                if (showError)
                    showError ("Nothing to record", "Arm an input first with the round button on its card.");
                break;
            }

            report ("Couldn't start recording", workspace.startRecording());
            break;
        }

        case TransportCommand::toggleLoop:
        {
            if (e.isLoopEnabled())
            {
                e.setLoop (false, e.getLoopStart(), e.getLoopEnd());
                break;
            }

            auto start = e.getLoopStart(), end = e.getLoopEnd();

            if (end <= start)
            {
                // Loop the movement under the playhead, or everything.
                const auto pos = e.getPosition();
                start = 0;
                end = session().getContentEnd();

                for (const auto& m : session().getMarkers())
                    if (m.kind == MarkerKind::region && m.start <= pos && pos < m.end)
                    {
                        start = m.start;
                        end = m.end;
                        break;
                    }
            }

            e.setLoop (true, start, end);
            break;
        }
    }

    lanesDirty = true;
}

//==============================================================================
juce::int64 WorkspaceShellModel::getTimelineLengthSamples() const
{
    const auto rate = sampleRate();
    auto needed = session().getContentEnd();
    const auto status = engine().getRecordingStatus();

    if (status.active)
        needed = juce::jmax (needed, status.startPosition + status.samplesRecorded);

    needed = juce::jmax (needed, engine().getPosition());

    // Whole minutes with a little headroom, so a live take visibly grows into the space ahead
    // and the scale only changes now and then.
    const auto minute = (SampleTime) std::llround (rate * 60.0);
    const auto padded = (SampleTime) ((double) needed * 1.1);
    return juce::jmax (3 * minute, ((padded + minute - 1) / minute) * minute);
}

double WorkspaceShellModel::getTimelineLengthSeconds() const
{
    return (double) getTimelineLengthSamples() / sampleRate();
}

double WorkspaceShellModel::getPlayheadFraction() const
{
    return (double) engine().getPosition() / (double) getTimelineLengthSamples();
}

void WorkspaceShellModel::setPlayheadFraction (double fraction)
{
    if (! engine().isRecording())
        engine().setPosition ((SampleTime) std::llround (juce::jlimit (0.0, 1.0, fraction) * (double) getTimelineLengthSamples()));
}

void WorkspaceShellModel::setPlayheadPosition (juce::int64 samples)
{
    if (! engine().isRecording())
        engine().setPosition (juce::jmax<SampleTime> (0, samples));
}

std::vector<Marker> WorkspaceShellModel::getMarkers() const
{
    std::vector<Marker> result;
    const auto length = (double) getTimelineLengthSamples();

    for (const auto& m : session().getMarkers())
        if (m.kind != MarkerKind::punch && m.start >= 0 && (double) m.start < length)
            result.push_back ({ m.name, (double) m.start / length });

    return result;
}

void WorkspaceShellModel::ensureLanes() const
{
    const auto status = engine().getRecordingStatus();
    const auto wantLive = status.active;
    const auto hasLive = ! lanes.empty() && lanes.front().live;

    if (! lanesDirty && wantLive == hasLive && (! wantLive || lanes.front().take == status.take))
        return;

    lanesDirty = false;
    lanes.clear();

    const auto allTracks = tracks();

    if (wantLive)
    {
        LaneSlot live;
        live.take = status.take;
        live.live = true;

        for (const auto& t : allTracks)
            if (t.armed)
            {
                live.track = t.uid;
                break;
            }

        liveWaveform->setTrack (live.track);
        lanes.push_back (std::move (live));
    }

    // Finished takes, newest first, each drawn from the first track that has it.
    std::map<int, LaneSlot, std::greater<>> byTake;
    std::map<Uid, int> channelsOf;

    for (const auto& t : allTracks)
    {
        channelsOf[t.uid] = t.numChannels;

        for (const auto& c : session().getClips (t.uid))
        {
            if (c.lane < 1 || c.take <= 0 || (wantLive && c.take == status.take))
                continue;

            auto& slot = byTake[c.take];

            if (slot.track == 0)
            {
                slot.take = c.take;
                slot.track = t.uid;
            }

            if (slot.track == t.uid)
                slot.clips.push_back (c);
        }
    }

    for (auto& [take, slot] : byTake)
    {
        if ((int) lanes.size() >= maxTakeLanes)
            break;

        auto& wave = takeWaveforms[take];
        if (wave == nullptr)
            wave = std::make_unique<TakeWaveform> (*this);

        wave->set (slot.clips, channelsOf[slot.track]);
        lanes.push_back (std::move (slot));
    }
}

const std::vector<WorkspaceShellModel::LaneSlot>& WorkspaceShellModel::getLaneSlots() const
{
    ensureLanes();
    return lanes;
}

int WorkspaceShellModel::getNumTakeLanes() const
{
    ensureLanes();
    return (int) lanes.size();
}

juce::String WorkspaceShellModel::takeDurationText (int take) const
{
    SampleTime start = -1, end = -1;

    for (const auto& t : tracks())
    {
        for (const auto& c : session().getClips (t.uid))
        {
            if (c.lane < 1 || c.take != take)
                continue;

            start = start < 0 ? c.start : juce::jmin (start, c.start);
            end = juce::jmax (end, c.end());
        }

        if (end > start)
            break;
    }

    return end > start ? minutesSeconds ((double) (end - start) / sampleRate()) : juce::String ("0:00");
}

TakeLaneInfo WorkspaceShellModel::getTakeLaneInfo (int lane) const
{
    ensureLanes();

    if (! juce::isPositiveAndBelow (lane, (int) lanes.size()))
        return {};

    const auto& slot = lanes[(size_t) lane];
    TakeLaneInfo info;
    info.title = "Take " + juce::String (slot.take);
    info.live = slot.live;
    info.takeIndex = slot.take;
    info.selected = slot.take == currentTake();

    if (slot.live)
    {
        const auto status = engine().getRecordingStatus();
        info.detail = "Recording" + dot + minutesSeconds ((double) status.samplesRecorded / sampleRate());
        info.lengthFraction = juce::jlimit (0.0, 1.0, (double) (status.startPosition + status.samplesRecorded)
                                                       / (double) getTimelineLengthSamples());
        return info;
    }

    info.detail = takeDetail (slot.take);
    info.lengthFraction = 1.0;
    return info;
}

juce::String WorkspaceShellModel::takeDetail (int take) const
{
    auto detail = takeDurationText (take);
    const auto node = takeNotesNode (take, false);
    const auto verdict = static_cast<TakeVerdict> ((int) node.getProperty (verdictProperty, (int) TakeVerdict::none));

    switch (verdict)
    {
        case TakeVerdict::keeper:  detail << dot << "Keeper"; break;
        case TakeVerdict::partial: detail << dot << "Partial"; break;
        case TakeVerdict::discard: detail << dot << "Discard"; break;
        case TakeVerdict::none:
            if (take == session().getLastTakeNumber())
                detail << dot << "New";
            break;
    }

    // Last, so a long file name is what gets cut short.
    if (const auto file = importedTakeName (take); file.isNotEmpty())
        detail << dot << "from " << file;

    return detail;
}

juce::String WorkspaceShellModel::importedTakeName (int take) const
{
    if (take <= 0)
        return {};

    // The engine names an imported source after its file (without the extension).
    for (const auto& s : session().getSources())
        if (s.take == take && s.origin == "imported")
            return s.name;

    return {};
}

const WaveformSource* WorkspaceShellModel::getTakeWaveform (int lane) const
{
    ensureLanes();

    if (! juce::isPositiveAndBelow (lane, (int) lanes.size()))
        return nullptr;

    const auto& slot = lanes[(size_t) lane];

    if (slot.live)
        return liveWaveform.get();

    const auto it = takeWaveforms.find (slot.take);
    return it != takeWaveforms.end() ? it->second.get() : nullptr;
}

//==============================================================================
juce::ValueTree WorkspaceShellModel::takeNotesNode (int take, bool create) const
{
    auto ui = create ? session().getUiState() : session().getState().getChildWithName (ids::UI_STATE);
    auto notes = create ? ui.getOrCreateChildWithName (takeNotesType, nullptr) : ui.getChildWithName (takeNotesType);
    auto node = notes.getChildWithProperty (ids::take, take);

    if (! node.isValid() && create)
    {
        node = juce::ValueTree (takeNoteType);
        node.setProperty (ids::take, take, nullptr);
        notes.appendChild (node, nullptr);
    }

    return node;
}

juce::String WorkspaceShellModel::getTakeNote() const
{
    return takeNotesNode (currentTake(), false).getProperty (noteProperty).toString();
}

void WorkspaceShellModel::setTakeNote (const juce::String& note)
{
    takeNotesNode (currentTake(), true).setProperty (noteProperty, note, nullptr);
}

TakeVerdict WorkspaceShellModel::getTakeVerdict() const
{
    return static_cast<TakeVerdict> ((int) takeNotesNode (currentTake(), false).getProperty (verdictProperty, (int) TakeVerdict::none));
}

void WorkspaceShellModel::setTakeVerdict (TakeVerdict verdict)
{
    takeNotesNode (currentTake(), true).setProperty (verdictProperty, (int) verdict, nullptr);
}

juce::String WorkspaceShellModel::getCurrentTakeDuration() const
{
    const auto status = engine().getRecordingStatus();

    if (status.active)
        return minutesSeconds ((double) status.samplesRecorded / sampleRate());

    return takeDurationText (currentTake());
}

std::vector<HealthItem> WorkspaceShellModel::getSessionHealth() const
{
    const auto status = engine().getDeviceStatus();
    const auto rate = sampleRate();
    const auto bits = (int) session().getState().getProperty (ids::recordBitDepth, 24);
    std::vector<HealthItem> items;

    items.push_back ({ "Format", rateText (rate) + dot + juce::String (bits) + "-bit WAV", false });

    if (status.open)
    {
        auto latency = status.inputLatency + status.outputLatency;
        if (latency <= 0)
            latency = 2 * status.bufferSize;

        items.push_back ({ "Round-trip latency", juce::String (1000.0 * latency / juce::jmax (1.0, status.sampleRate), 1) + " ms", false });
    }

    if (status.sessionRateMismatch)
        items.push_back ({ "Interface rate", rateText (status.sampleRate) + ", session is " + rateText (rate), false });

    items.push_back ({ "Record time left",
                       status.recordSecondsAvailable >= 0 ? hoursMinutes (status.recordSecondsAvailable) : enDash,
                       false });

    const auto dropouts = juce::jmax (0, status.xruns) + status.engineOverloads;
    items.push_back ({ "Dropouts this session", dropouts == 0 ? juce::String ("None") : juce::String (dropouts), dropouts == 0 });

    const auto saved = workspace.sessionHasFile();
    items.push_back ({ "Session file", saved ? juce::String ("Autosaves every minute") : juce::String ("Saved when you record"), saved });

    return items;
}

//==============================================================================
std::optional<TrackData> WorkspaceShellModel::trackForStrip (int strip) const
{
    const auto all = tracks();

    if (juce::isPositiveAndBelow (strip, (int) all.size()))
        return all[(size_t) strip];

    return std::nullopt;
}

int WorkspaceShellModel::getNumStrips() const
{
    return (int) tracks().size() + 1;
}

StripInfo WorkspaceShellModel::getStripInfo (int strip) const
{
    StripInfo info;
    info.hasSend = false;   // the engine has no sends yet

    if (const auto t = trackForStrip (strip))
    {
        info.name = t->name;
        info.source = portName (t->input, t->numChannels) + dot + (t->numChannels >= 2 ? "stereo" : "mono");
        info.gainDb = t->gainDb;
        info.pan = t->pan;
        info.muted = t->mute;
        info.soloed = t->solo;
        return info;
    }

    if (strip == getNumStrips() - 1)
    {
        info.name = "Master";
        info.source = "To delivery";
        info.isMaster = true;
        info.gainDb = (float) session().getState().getProperty (ids::masterGainDb, 0.0);
    }

    return info;
}

MeterReading WorkspaceShellModel::getStripMeter (int strip, int channel) const
{
    if (const auto t = trackForStrip (strip))
    {
        if (const auto runtime = engine().getTrackRuntime (t->uid))
            return readMeter (runtime->meters[(size_t) (t->numChannels >= 2 ? juce::jlimit (0, 1, channel) : 0)]);

        return {};
    }

    return readMeter (engine().getMasterMeter (channel));
}

void WorkspaceShellModel::setStripGain (int strip, float db)
{
    if (const auto t = trackForStrip (strip))
        ops().setTrackGain (t->uid, db);
    else if (strip == getNumStrips() - 1)
        ops().setMasterGain (db);
}

void WorkspaceShellModel::setStripPan (int strip, float pan)
{
    if (const auto t = trackForStrip (strip))
        ops().setTrackPan (t->uid, pan);
}

void WorkspaceShellModel::setStripMute (int strip, bool mute)
{
    if (const auto t = trackForStrip (strip))
        ops().setTrackMute (t->uid, mute);
}

void WorkspaceShellModel::setStripSolo (int strip, bool solo)
{
    if (const auto t = trackForStrip (strip))
        ops().setTrackSolo (t->uid, solo);
}

void WorkspaceShellModel::setStripName (int strip, const juce::String& name)
{
    const auto trimmed = name.trim();

    if (const auto t = trackForStrip (strip); t && trimmed.isNotEmpty())
        ops().setTrackName (t->uid, trimmed);
}

LoudnessReading WorkspaceShellModel::getLoudness() const
{
    const auto r = engine().getMasterLoudness();
    LoudnessReading l;
    l.integratedLufs = lufsOrSilence (r.integrated);
    l.momentaryLufs = lufsOrSilence (r.momentary);
    l.shortTermLufs = lufsOrSilence (r.shortTerm);
    l.truePeakDbtp = lufsOrSilence (r.truePeakDb);
    l.rangeLu = r.loudnessRange;
    l.correlation = r.correlation;

    // One short-term reading a second while audio is running, for the history graph.
    const auto now = juce::Time::getMillisecondCounterHiRes() * 0.001;

    if (now - lastHistorySample >= 1.0)
    {
        lastHistorySample = now;

        if (engine().isPlaying())
        {
            loudnessHistory.push_back (l.shortTermLufs);

            if (loudnessHistory.size() > 300)
                loudnessHistory.erase (loudnessHistory.begin());
        }
    }

    l.shortTermHistory = loudnessHistory;

    const auto mix = session().getState().getChildWithName (ids::UI_STATE).getChildWithName (mixType);
    l.targetLufs = (float) mix.getProperty (targetLufsProperty, -18.0);
    l.targetTruePeak = (float) mix.getProperty (targetTruePeakProperty, -1.0);
    return l;
}

void WorkspaceShellModel::setLoudnessTarget (float lufs, float truePeakDb)
{
    auto mix = session().getUiState().getOrCreateChildWithName (mixType, nullptr);
    mix.setProperty (targetLufsProperty, lufs, nullptr);
    mix.setProperty (targetTruePeakProperty, truePeakDb, nullptr);
}

juce::File WorkspaceShellModel::getDefaultExportFolder() const
{
    return workspace.sessionHasFile() ? session().getProjectFolder().getChildFile ("Exports")
                                      : juce::File::getSpecialLocation (juce::File::userMusicDirectory);
}

bool WorkspaceShellModel::isExporting() const
{
    return exportJob != nullptr && ! exportJob->isFinished();
}

float WorkspaceShellModel::getExportProgress() const
{
    return exportJob != nullptr ? exportJob->getProgress() : 0.0f;
}

void WorkspaceShellModel::exportMix (const ExportOptions& options, std::function<void (juce::Result, juce::String)> done)
{
    if (isExporting())
    {
        if (done) done (juce::Result::fail ("An export is already running."), {});
        return;
    }

    if (session().getContentEnd() <= 0)
    {
        if (done) done (juce::Result::fail ("There's nothing to export yet. Record or import something first."), {});
        return;
    }

    if (auto r = options.file.getParentDirectory().createDirectory(); r.failed())
    {
        if (done) done (r, {});
        return;
    }

    ExportSettings settings;
    settings.file = options.file;
    settings.format = options.format == ExportOptions::Format::aiff ? ExportSettings::Format::aiff
                    : options.format == ExportOptions::Format::flac ? ExportSettings::Format::flac
                                                                    : ExportSettings::Format::wav;
    settings.bitDepth = options.bitDepth == 32 && settings.format != ExportSettings::Format::wav ? 24 : options.bitDepth;
    settings.sampleRate = options.sampleRate;
    settings.dither = settings.bitDepth < 32;

    if (options.normalisePeaks)
        settings.normalizeToTruePeakDb = getLoudness().targetTruePeak;

    const auto file = options.file;
    exportJob = workspace.exportMix (settings, [done, file] (juce::Result r, ExportReport report)
    {
        juce::String summary;

        if (r.wasOk())
            summary << file.getFileName() << dot << formatDb (report.loudness.integrated) << " LUFS" << dot
                    << formatDb (report.loudness.truePeakDb) << " dBTP";

        if (done)
            done (r, summary);
    });
}

} // namespace fermata::ui
