#pragma once

#include <map>
#include <optional>

#include <juce_gui_basics/juce_gui_basics.h>

#include "Engine/Workspace.h"
#include "../Model/CompModel.h"
#include "../Model/PitchModel.h"
#include "../Model/PracticeModel.h"
#include "../Model/EditModel.h"
#include "Engine/RenderGraph.h"

namespace fermata::ui
{

/**
    Presents a fermata::Workspace to the UI as a ShellModel.

    The engine stays the source of truth: every getter reads the live Session, AudioEngine and
    WaveformCache, and every change goes through EditOps so it lands in the undo history.
    The adapter only caches what is expensive to rebuild (the take lanes) and invalidates
    that cache from the Session's ValueTree, the engine's transport broadcasts and the
    Workspace's "session replaced" broadcast.

    How the Record workspace maps onto the session:
      - Inputs: one card per track. Hardware inputs that no track uses are offered too while
        there are fewer than two cards, so a new session on a 2-input Scarlett shows both inputs.
        Arming (or monitoring) such an input creates a mono track for it.
      - Take lanes: one lane per take (a record pass or an imported file), newest first, drawn
        from the first track that has that take, on a shared timeline. A take being recorded is
        drawn live. An imported take's detail line names its file.
      - Take notes and verdicts live in the session's UI state (saved, not undoable).

    How the Comp workspace maps onto it (WorkspaceShellModelComp.cpp):
      - The comp is the comp lane (lane 0) of the first track that has one; every comp change
        is made on all tracks alike, so a multi-mic recording stays in step.
      - Segments are what you hear: the topmost clip at each moment. Edits sit at the centre of
        the crossfade between two segments; the fade belongs to whichever clip is on top.
      - Auditioning a take switches each track's audition lane directly, outside the undo
        history, and is cleared when another session is opened.

    How the Edit workspace maps onto it (WorkspaceShellModelEdit.cpp):
      - Pieces are the comp's clips in time order as heard (the topmost clip at each moment),
        with their gains and outer fades. Like the Comp page, every edit is made on the comp
        lane of every track, and each one is a single undo step named "what at m:ss.s".
      - A range gain splits at the range edges (snapped to an existing join when close), with
        a 10 ms crossfade, then changes the gain of the clips inside. Silence removes the range
        without moving what follows; delete closes the gap with the comp's default crossfade.
      - Joins between clips of the same source and alignment are inaudible, so the Comp page
        does not show them as comp edits.
      - The heard audio (spectrogram, selection levels) is the mixer's own render of a snapshot
        of the session, so pitch and repair renders are included. The waveform is drawn from
        the waveform cache's peaks with the same gains, fades and complements as the mixer.

    How the Pitch workspace maps onto it (WorkspaceShellModelPitch.cpp):
      - It shows the comp of one track (the comp track unless another is chosen): the notes of
        each source the comp uses, from that source's pitchcore analysis, placed where the
        comp plays them.
      - Targets and the in-tune judgement are pitchcore's (detectedNoteTargets and
        classifyIntonation), the same rule the Practice view uses.
      - A source's PitchEdit starts with amount 0, so nothing moves until notes are given a
        correction; each change is one undo step through PitchService::setEdit. Tuning, key and
        reference A are kept for the session in UI_STATE and copied into every edit.
      - A double stop (Note::secondCents) is two notes, one per string. Both strings fixed
        together are a note edit without targets, moved by CorrectionSettings::correctDoubleStops
        (always on in edits written here) to the main target and the pure interval from it;
        moving, fixing or resetting one string gives both explicit targets at amount 1, the
        other kept where it sounds.

    How the Practice workspace maps onto it (WorkspaceShellModelPractice.cpp):
      - The score and the reports are PracticeService's. Practice takes are the session's takes,
        newest first, each analysed from its source on the first track that has it.
      - A note's judgement is its latest performance in the take shown; listening back plays
        that take's lane (an audition, like the Comp page's) from the note or the bars.

    Message thread only.
*/
class WorkspaceShellModel : public ShellModel,
                            public CompModel,
                            public PitchModel,
                            public PracticeModel,
                            public EditModel,
                            private juce::ChangeListener,
                            private juce::ValueTree::Listener
{
public:
    explicit WorkspaceShellModel (Workspace&);
    ~WorkspaceShellModel() override;

    // Header
    juce::String getSessionTitle() const override;
    juce::String getSessionSubtitle() const override;
    int getImportedFileCount() const override;
    juce::String getDeviceName() const override;
    juce::String getDeviceDetail() const override;
    bool isDeviceHealthy() const override;
    void showAudioSettings() override;

    juce::uint32 getStructureVersion() const override { return structureVersion; }
    void beginGesture (const juce::String& name) override;
    void endGesture() override;

    // Project
    bool sessionHasFile() const override { return workspace.sessionHasFile(); }
    bool hasUnsavedChanges() const override;
    juce::File getProjectsFolder() const override { return Workspace::getDefaultProjectsFolder(); }
    double getPreferredSampleRate() const override;
    juce::Result newSession (const juce::String& name, double sampleRate) override;
    juce::Result openSession (const juce::File&) override;
    juce::Result saveSession() override;
    juce::Result saveSessionAs (const juce::File&) override;
    void importAudio (const juce::Array<juce::File>&, std::function<void (juce::Result)> done) override;

    bool canUndo() const override                      { return ops().canUndo(); }
    bool canRedo() const override                      { return ops().canRedo(); }
    juce::String getUndoDescription() const override   { return ops().getUndoDescription(); }
    juce::String getRedoDescription() const override   { return ops().getRedoDescription(); }
    void undo() override;
    void redo() override;

    // Inputs
    int getNumInputs() const override;
    InputInfo getInputInfo (int) const override;
    MeterReading getInputMeter (int) const override;
    void setInputArmed (int, bool) override;
    void setInputMonitoring (int, bool) override;
    void setInputName (int, const juce::String&) override;
    juce::StringArray getHardwareInputNames() const override;
    void addInputTrack (int firstChannel, int numChannels) override;
    void setInputSource (int input, int firstChannel, int numChannels) override;
    void removeInput (int) override;

    // Transport
    TransportState getTransportState() const override;
    void perform (TransportCommand) override;

    // Takes
    int getNumTakeLanes() const override;
    TakeLaneInfo getTakeLaneInfo (int) const override;
    const WaveformSource* getTakeWaveform (int) const override;
    double getPlayheadFraction() const override;
    void setPlayheadFraction (double) override;
    void setPlayheadPosition (juce::int64) override;
    void selectTakeLane (int) override;
    void addMarkerAtPlayhead() override;
    double getTimelineLengthSeconds() const override;
    std::vector<Marker> getMarkers() const override;
    juce::String getTakeNote() const override;
    void setTakeNote (const juce::String&) override;
    TakeVerdict getTakeVerdict() const override;
    void setTakeVerdict (TakeVerdict) override;
    juce::String getCurrentTakeDuration() const override;
    int getRetroCaptureSeconds() const override { return 0; }   // the engine has no rolling buffer yet

    std::vector<HealthItem> getSessionHealth() const override;

    CompModel* getComp() override { return this; }
    PitchModel* getPitchModel() override { return this; }
    PracticeModel* getPracticeModel() override { return this; }
    EditModel* getEditModel() override { return this; }
    RepairModel* getRepair() override { return repairModel.get(); }

    // Mixer: one strip per track, then the master
    int getNumStrips() const override;
    StripInfo getStripInfo (int) const override;
    MeterReading getStripMeter (int strip, int channel) const override;
    void setStripGain (int, float) override;
    void setStripPan (int, float) override;
    void setStripMute (int, bool) override;
    void setStripSolo (int, bool) override;
    void setStripName (int, const juce::String&) override;
    LoudnessReading getLoudness() const override;
    void setLoudnessTarget (float lufs, float truePeakDb) override;

    juce::File getDefaultExportFolder() const override;
    bool isExporting() const override;
    float getExportProgress() const override;
    void exportMix (const ExportOptions&, std::function<void (juce::Result, juce::String)> done) override;

    // Comp (CompModel)
    juce::uint32 getCompVersion() const override;
    double getCompSampleRate() const override { return sampleRate(); }
    juce::int64 getCompLength() const override;
    juce::String getPassageName (juce::int64 position) const override;
    int getNumCompTakes() const override;
    CompTakeInfo getCompTake (int) const override;
    const WaveformSource* getCompTakeWaveform (int) const override;
    std::vector<CompSegment> getCompSegments() const override;
    const WaveformSource* getCompWaveform() const override;
    std::vector<CompEdit> getCompEdits() const override;
    void useTake (int take, juce::int64 start, juce::int64 end) override;
    void auditionTake (int take) override;
    int getAuditionedTake() const override { return auditionedTake; }
    void setEditFade (int edit, juce::int64 length, CompFadeShape) override;
    bool slideEdit (int edit, juce::int64 delta) override;
    double getDefaultCrossfadeMs() const override;
    CompFadeShape getDefaultFadeShape() const override;
    void setDefaultCrossfade (double ms, CompFadeShape) override;
    CompSourceDest getSourceDest() const override;
    void setSourceDest (const CompSourceDest&) override;
    bool performSourceDestEdit (CompEditMode) override;

    // Pitch (PitchModel)
    juce::uint32 getPitchVersion() const override { return pitchVersion; }
    double getPitchSampleRate() const override { return sampleRate(); }
    juce::int64 getPitchLength() const override { return getCompLength(); }
    juce::StringArray getPitchTracks() const override;
    int getPitchTrack() const override;
    void setPitchTrack (int) override;
    PitchStatus getPitchStatus (juce::Range<juce::int64>) const override;
    juce::String describePitchSources (juce::Range<juce::int64>) const override;
    void analysePitch (juce::Range<juce::int64>) override;
    float getPitchAnalysisProgress() const override;
    std::vector<PitchNote> getPitchNotes (juce::Range<juce::int64>) const override;
    void getPitchCurves (juce::int64 start, juce::int64 end, int numPoints, PitchCurves&) const override;
    PitchSettings getPitchSettings() const override;
    void setPitchSettings (const PitchSettings&) override;
    juce::StringArray getTuningNames() const override;
    juce::StringArray getKeyNames() const override;
    void correctNotes (const std::vector<PitchNoteRef>&, const NoteCorrection&) override;
    void retargetNotes (const std::vector<std::pair<PitchNoteRef, double>>&) override;
    void resetNotes (const std::vector<PitchNoteRef>&) override;
    NoteCorrection getCorrectionDefaults() const override;
    void setCorrectionDefaults (const NoteCorrection&) override;
    bool isCorrectionOn (juce::Range<juce::int64>) const override;
    void setCorrectionOn (juce::Range<juce::int64>, bool) override;

    // Practice (PracticeModel)
    juce::uint32 getPracticeVersion() const override { return practiceVersion; }
    PracticeStatus getPracticeStatus() const override;
    juce::String getPracticeError() const override;
    juce::Result importScore (const juce::File&) override;
    juce::String getScoreTitle() const override;
    juce::String getScoreFileName() const override;
    int getScorePageCount() const override;
    std::vector<ScoreMeasureView> getScoreMeasures() const override;
    std::vector<ScoreNoteView> getScoreNotes() const override;
    int getNumPracticeTakes() const override;
    juce::String getPracticeTakeName (int) const override;
    int getPracticeTake() const override;
    void setPracticeTake (int) override;
    void analysePracticeTake() override;
    float getPracticeProgress() const override;
    PracticeSummaryView getPracticeSummary() const override;
    std::vector<PracticeFindingView> getPracticeFindings() const override;
    juce::String getCoachingText() const override;
    double getPracticeReferenceHz() const override;
    void setPracticeReferenceHz (double) override;
    juce::Range<juce::int64> getScoreNoteAudio (int scoreNote) const override;
    juce::Range<juce::int64> getBarsAudio (int fromMeasure, int toMeasure) const override;
    void playPracticeTake (juce::int64 start, juce::int64 loopEnd) override;
    void endPracticePlayback() override;

    // Edit (EditModel)
    juce::uint32 getEditVersion() const override { return editVersion; }
    double getEditSampleRate() const override { return sampleRate(); }
    juce::int64 getEditLength() const override;
    juce::String getEditPassageName (juce::int64 position) const override { return getPassageName (position); }
    const WaveformSource* getEditWaveform() const override;
    std::shared_ptr<const HeardAudio> getHeardAudio() const override;
    std::vector<EditPiece> getEditPieces() const override;
    bool splitAt (juce::int64) override;
    bool deleteRange (juce::int64, juce::int64) override;
    bool silenceRange (juce::int64, juce::int64) override;
    bool fadeIn (juce::int64, juce::int64, EditFadeShape) override;
    bool fadeOut (juce::int64, juce::int64, EditFadeShape) override;
    bool changeGain (juce::int64, juce::int64, float) override;
    std::optional<float> getRangeGain (juce::int64, juce::int64) const override;
    void setPieceFade (int, bool, juce::int64) override;
    EditFadeShape getEditFadeShape() const override;
    void setEditFadeShape (EditFadeShape) override;
    std::vector<EditHistoryEntry> getEditHistory (int) const override;
    void goToHistoryEntry (int) override;

    /** Shows an engine error to the user. Replaceable for tests. */
    std::function<void (const juce::String& title, const juce::String& message)> showError;

    //==============================================================================
    /** One input card: a track, or a hardware input no track uses yet. */
    struct InputSlot
    {
        Uid track = 0;            // 0 for an unassigned hardware input
        int hardwareInput = 0;    // first hardware channel
        int numChannels = 1;
    };

    /** One take lane, newest first. */
    struct LaneSlot
    {
        int take = 0;
        bool live = false;
        Uid track = 0;
        std::vector<ClipData> clips;   // that take's clips on the track's take lanes
    };

    /** One join in the comp, with the clips that make it (on the comp's reference track). */
    struct EditSlot
    {
        CompEdit edit;
        ClipData top, under;      // `top` owns the fade; `under` continues beneath it
        bool topFadesIn = true;   // true: `top` is the later segment and fades in over `under`
    };

    /** Exposed for tests. */
    std::vector<InputSlot> getInputSlots() const;
    const std::vector<EditSlot>& getEditSlots() const;
    Uid getCompTrack() const;
    Uid getPitchTrackUid() const;
    const std::vector<LaneSlot>& getLaneSlots() const;
    juce::int64 getTimelineLengthSamples() const;

    static constexpr int maxTakeLanes = 5;
    static constexpr int minimumInputCards = 2;

private:
    class TakeWaveform;
    class LiveWaveform;
    class HeardWaveform;
    class RepairAdapter;   // WorkspaceShellModelRepair.cpp, only built with repaircore

    static std::unique_ptr<RepairModel> createRepairModel (WorkspaceShellModel&);

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void valueTreePropertyChanged (juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeChildAdded (juce::ValueTree&, juce::ValueTree&) override;
    void valueTreeChildRemoved (juce::ValueTree&, juce::ValueTree&, int) override;
    void valueTreeChildOrderChanged (juce::ValueTree&, int, int) override;
    void valueTreeRedirected (juce::ValueTree&) override;

    void attachToSession();
    void structureChanged();
    bool isUiState (const juce::ValueTree&) const;

    Session& session() const noexcept     { return workspace.getSession(); }
    EditOps& ops() const noexcept         { return workspace.getEditOps(); }
    AudioEngine& engine() const noexcept  { return workspace.getEngine(); }
    double sampleRate() const;

    std::vector<TrackData> tracks() const { return session().getTracks(); }
    std::optional<TrackData> trackForStrip (int strip) const;
    Uid trackForInput (int input, bool createIfNeeded);
    juce::String portName (int hardwareInput, int numChannels) const;

    int currentTake() const;
    juce::ValueTree takeNotesNode (int take, bool create) const;
    juce::String takeDurationText (int take) const;
    juce::String importedTakeName (int take) const;
    void report (const juce::String& title, const juce::Result&);

    void ensureLanes() const;

    // Comp
    struct TakeSlot
    {
        int take = 0;
        Uid track = 0;
        std::vector<ClipData> clips;
        SampleTime start = 0, end = 0;
    };

    void ensureComp() const;
    juce::String takeDetail (int take) const;
    juce::ValueTree compSettings (bool create) const;
    SampleTime msToSamples (double ms) const;
    void clearAudition();

    // Pitch
    struct PitchPiece
    {
        SampleTime start = 0, end = 0;   // timeline
        ClipData clip;
    };

    struct PitchCache;   // per source, defined in WorkspaceShellModelPitch.cpp

    std::vector<PitchPiece> pitchPieces (juce::Range<juce::int64>) const;
    std::vector<Uid> pitchSources (juce::Range<juce::int64>) const;
    std::shared_ptr<PitchCache> pitchCacheFor (Uid source) const;
    juce::ValueTree pitchSettingsNode (bool create) const;
    bool isPitchSettingsNode (const juce::ValueTree&) const;

    // Edit
    /** Where two pieces of a track's comp meet: the crossfade between them (start == end for
        a butt join) and its centre, where the Edit page shows the join. */
    struct EditJoin
    {
        SampleTime start = 0, end = 0, centre = 0;
    };

    void ensureEdit() const;
    std::vector<EditJoin> joinsOf (const std::vector<ClipData>& compClips) const;
    SampleTime snapToJoin (SampleTime) const;
    bool ensureJoinAt (Uid track, SampleTime);
    juce::String placeText (SampleTime) const;
    juce::String lengthText (SampleTime) const;
    void nameStep (const juce::String&);

    // Practice
    struct PracticeTake
    {
        int take = 0;
        Uid track = 0, source = 0;
        std::vector<ClipData> clips;   // the take's clips on that track's take lanes
    };

    std::vector<PracticeTake> practiceTakes() const;   // newest first
    std::optional<PracticeTake> shownPracticeTake() const;
    juce::Range<juce::int64> toTimeline (const PracticeTake&, juce::int64 sourceStart, juce::int64 sourceEnd) const;

    Workspace& workspace;
    juce::ValueTree attachedState;
    juce::uint32 structureVersion = 1;
    juce::uint32 waveformVersion = 1;
    int selectedTake = 0;   // 0 = follow the newest take

    mutable bool lanesDirty = true;
    mutable std::vector<LaneSlot> lanes;
    mutable std::map<int, std::unique_ptr<TakeWaveform>> takeWaveforms;   // by take; never deleted, so views' pointers stay valid
    std::unique_ptr<LiveWaveform> liveWaveform;

    std::shared_ptr<Job> exportJob;

    mutable bool compDirty = true;
    juce::uint32 compVersion = 1;
    mutable std::vector<TakeSlot> compTakes;
    mutable std::vector<CompSegment> compSegments;
    mutable std::vector<EditSlot> compEdits;
    mutable Uid compTrack = 0;
    std::unique_ptr<TakeWaveform> compWaveform;
    int auditionedTake = 0;

    juce::uint32 pitchVersion = 1;
    Uid pitchTrack = 0;   // 0 = the comp track
    mutable std::map<Uid, std::shared_ptr<PitchCache>> pitchCaches;
    std::vector<std::shared_ptr<Job>> pitchJobs;

    juce::uint32 practiceVersion = 1;
    int practiceTakeChoice = 0;   // a take number, 0 = the newest
    bool practicePlayback = false; // playPracticeTake set the audition and loop
    std::shared_ptr<Job> practiceJob;
    std::map<Uid, juce::String> practiceErrors;
    std::shared_ptr<int> lifetime = std::make_shared<int> (0);   // callbacks check it is still here

    mutable bool editDirty = true;
    juce::uint32 editVersion = 1;
    mutable std::vector<EditPiece> editPieces;
    mutable std::vector<EditJoin> editJoins;   // on the comp track
    std::unique_ptr<HeardWaveform> editWaveform;
    mutable TrackRuntimeRegistry heardRuntimes;   // the heard-audio snapshots' own; never the live meters
    mutable std::shared_ptr<const HeardAudio> heardAudio;
    mutable juce::uint32 heardAudioVersion = 0;
    std::unique_ptr<RepairModel> repairModel;   // null without repaircore

    std::unique_ptr<EditOps::Gesture> gesture;
    EditOps* gestureOps = nullptr;

    mutable bool unsavedCache = false, changedSinceCheck = true;
    mutable double unsavedCheckedAt = -1.0;

    mutable std::vector<float> loudnessHistory;
    mutable double lastHistorySample = 0.0;

    juce::Component::SafePointer<juce::DialogWindow> audioSettingsWindow;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (WorkspaceShellModel)
};

} // namespace fermata::ui
