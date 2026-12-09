#pragma once

#include <optional>
#include <vector>

#include <juce_data_structures/juce_data_structures.h>
#include <juce_graphics/juce_graphics.h>

#include "Fades.h"
#include "Identifiers.h"

namespace fermata
{

/** Stable identifier for tracks, clips, sources and markers. Never reused within a session. */
using Uid = juce::int64;

/** Positions and lengths on the timeline, in samples at the session sample rate. */
using SampleTime = juce::int64;

inline constexpr int compLane = 0; ///< Lane 0 is the audible comp; lanes 1+ hold takes.

enum class MonitorMode
{
    off  = 0, ///< never pass input through (use the interface's direct monitoring)
    autoMode = 1, ///< pass input through while the track is armed and stopped or recording
    on   = 2  ///< always pass input through, armed or not
};

enum class MarkerKind
{
    marker = 0, ///< a single point
    region = 1, ///< a named range, e.g. a movement
    punch  = 2  ///< punch-in/out range for recording
};

//==============================================================================
/** Plain-value snapshots of session nodes. Read them with fromTree(); change the session
    only through EditOps so that every change is undoable.
*/
struct SourceData
{
    Uid uid = 0;
    juce::String file;           ///< path relative to the project folder, always '/' separated
    int numChannels = 0;
    SampleTime length = 0;
    double sampleRate = 0;
    juce::String origin;         ///< "recorded", "imported" or "rendered"
    int take = 0;                ///< take number for recorded and imported takes, 0 otherwise
    juce::String name;

    static SourceData fromTree (const juce::ValueTree&);
};

struct ClipData
{
    Uid uid = 0;
    Uid source = 0;
    int lane = compLane;
    SampleTime start = 0;   ///< timeline position of the clip's first sample
    SampleTime offset = 0;  ///< position in the source of the clip's first sample
    SampleTime length = 0;
    float gainDb = 0.0f;
    SampleTime fadeIn = 0;
    FadeCurve fadeInCurve = FadeCurve::equalPower;
    SampleTime fadeOut = 0;
    FadeCurve fadeOutCurve = FadeCurve::equalPower;
    int take = 0;
    bool muted = false;
    juce::String name;

    SampleTime end() const noexcept { return start + length; }
    bool contains (SampleTime t) const noexcept { return t >= start && t < end(); }

    static ClipData fromTree (const juce::ValueTree&);
};

struct TrackData
{
    Uid uid = 0;
    juce::String name;
    juce::Colour colour;
    int numChannels = 2;
    int input = 0;           ///< first hardware input channel (0-based)
    float gainDb = 0.0f;
    float pan = 0.0f;        ///< -1 (left) .. +1 (right); balance for stereo tracks
    bool mute = false;
    bool solo = false;
    bool armed = false;
    MonitorMode monitor = MonitorMode::off;
    int auditionLane = -1;   ///< if >= 1, this take lane plays instead of the comp

    static TrackData fromTree (const juce::ValueTree&);
};

struct MarkerData
{
    Uid uid = 0;
    MarkerKind kind = MarkerKind::marker;
    juce::String name;
    SampleTime start = 0;
    SampleTime end = 0;      ///< equals start for point markers

    static MarkerData fromTree (const juce::ValueTree&);
};

/** Source/destination points for classical-style 3- and 4-point editing.
    Source points are timeline positions on the take lanes of `sourceTake`.
    Unset points are -1. */
struct SourceDestPoints
{
    int sourceTake = 0;
    SampleTime sourceIn = -1, sourceOut = -1;
    SampleTime destIn = -1, destOut = -1;

    bool hasSource() const noexcept { return sourceTake > 0 && sourceIn >= 0 && sourceOut > sourceIn; }
    bool hasDestIn() const noexcept { return destIn >= 0; }
    bool hasDestRange() const noexcept { return destIn >= 0 && destOut > destIn; }

    static SourceDestPoints fromTree (const juce::ValueTree&);
};

/**
    Pitch correction state of one source (its PITCH child node).

    `edits` is pitchcore's PitchEdit as JSON (settings plus per-note edits), changed undoably.
    The corrected audio is a cache: `renderedSource` is a source holding the render of the edits
    whose hash is `renderedEditsHash`. Playback uses it only while correction is enabled and the
    hash matches the current edits, so a stale render is never heard.

    Pitch correction reads the repaired audio when the source has repairs (see RepairState), so
    the hash also covers which repairs it was rendered from (`inputKey`).
*/
struct PitchState
{
    bool enabled = false;
    juce::String edits;            ///< JSON (pitchcore::PitchEdit); empty = none
    juce::String analysisFile;     ///< project-relative path of the analysis cache; empty = not analysed
    int analysisVersion = 1;       ///< pitchcore format the cache was written in (absent: 1, as in v0.1)
    Uid renderedSource = 0;
    juce::String renderedEditsHash;
    juce::String inputKey;         ///< hash of the repairs the correction is applied over; empty = the original

    static juce::String hashEdits (const juce::String& editsJson)
    {
        return juce::String::toHexString (static_cast<juce::int64> (editsJson.hashCode64()));
    }

    /** Hash of the edits applied to the current input: what a matching render was made from. */
    juce::String currentHash() const { return hashEdits (inputKey.isEmpty() ? edits : edits + "|" + inputKey); }

    /** True if the rendered source holds the current edits. */
    bool renderIsCurrent() const { return renderedSource != 0 && renderedEditsHash == currentHash(); }

    static PitchState fromTree (const juce::ValueTree& pitchNode);
};

/**
    Noise repair state of one source (its REPAIR child node), kept by RepairService.

    `edits` is repaircore's RepairEdit as JSON, changed undoably; empty means no repairs.
    `ignored` lists detected noises the user chose to keep (JSON array of [start, end] source
    ranges), also undoable. The rest are caches, as for pitch correction.
*/
struct RepairState
{
    juce::String edits;            ///< JSON (repaircore::RepairEdit); empty = none
    juce::String ignored;          ///< JSON [[start, end], ...]
    juce::String analysisFile;     ///< project-relative path of the analysis cache; empty = not analysed
    int analysisVersion = 1;
    Uid renderedSource = 0;
    juce::String renderedEditsHash;

    static juce::String hashEdits (const juce::String& editsJson) { return PitchState::hashEdits (editsJson); }

    bool hasEdits() const { return edits.isNotEmpty(); }

    /** True if the rendered source holds the current edits. */
    bool renderIsCurrent() const { return renderedSource != 0 && renderedEditsHash == hashEdits (edits); }

    static RepairState fromTree (const juce::ValueTree& repairNode);
};

//==============================================================================
/**
    The document: tracks, clips, sources, markers and edit points, held in one juce::ValueTree
    with one juce::UndoManager.

    The session is the single source of truth for the UI and the engine. Attach a
    juce::ValueTree::Listener to getState() to follow changes; make changes through EditOps.

    A session lives in a project folder:
        <Project>/<Name>.fermata    this file (XML)
        <Project>/Audio/            recorded, imported and rendered audio (WAV)
        <Project>/Peaks/            waveform caches (safe to delete)
        <Project>/Analysis/         pitch analysis caches (safe to delete)
        <Project>/Scores/           imported MusicXML scores for the Practice view
        <Project>/Practice/         practice reports (JSON) and history.jsonl
    All file references are relative to the project folder so a project can move between
    macOS and Windows.
*/
class Session
{
public:
    static constexpr int currentFormatVersion = 1;
    static constexpr const char* fileExtension = ".fermata";

    explicit Session (double sampleRate = 96000.0);

    //==============================================================================
    /** Loads a session file. Returns nullptr and fills `error` on failure. */
    static std::unique_ptr<Session> load (const juce::File& sessionFile, juce::String& error);

    /** Writes the session atomically (temp file + rename) to its current file. */
    juce::Result save();

    /** Writes the session to a new file. Audio stays where it is, so `newFile` should be
        in the same project folder unless the caller also copies the audio. */
    juce::Result saveAs (const juce::File& newFile);

    juce::File getFile() const                        { return sessionFile; }
    void setFile (const juce::File& f)                { sessionFile = f; }
    /** The project folder and its subfolders; empty (invalid) files until the session has been saved. */
    juce::File getProjectFolder() const               { return sessionFile == juce::File() ? juce::File() : sessionFile.getParentDirectory(); }
    juce::File getAudioFolder() const                 { return projectSubfolder ("Audio"); }
    juce::File getPeaksFolder() const                 { return projectSubfolder ("Peaks"); }
    juce::File getAnalysisFolder() const              { return projectSubfolder ("Analysis"); }
    juce::File getScoresFolder() const                { return projectSubfolder ("Scores"); }
    juce::File getPracticeFolder() const              { return projectSubfolder ("Practice"); }

    /** Converts between project-relative ('/'-separated) and absolute paths. */
    juce::File resolvePath (const juce::String& relativePath) const;
    juce::String makeRelativePath (const juce::File& file) const;

    /** True if there are changes since the last save or load. What the services cache in the
        session (analysis files, rendered audio) doesn't count. */
    bool hasUnsavedChanges() const;

    /** Saves the session if the only changes since the last save are caches, so that analyses and
        renders are found again next time without asking the user to save. */
    juce::Result saveIfOnlyCachesChanged();

    //==============================================================================
    juce::ValueTree& getState() noexcept              { return state; }
    const juce::ValueTree& getState() const noexcept  { return state; }
    juce::UndoManager& getUndoManager() noexcept      { return undoManager; }

    double getSampleRate() const;

    juce::ValueTree getSourcesTree() const            { return state.getChildWithName (ids::SOURCES); }
    juce::ValueTree getTracksTree() const             { return state.getChildWithName (ids::TRACKS); }
    juce::ValueTree getMarkersTree() const            { return state.getChildWithName (ids::MARKERS); }
    juce::ValueTree getSourceDestTree() const         { return state.getChildWithName (ids::SOURCE_DEST); }

    /** Free-form UI state (zoom, scroll, selected tracks...). Changes here are saved with
        the session but never enter the undo history. */
    juce::ValueTree getUiState()                      { return state.getOrCreateChildWithName (ids::UI_STATE, nullptr); }

    //==============================================================================
    juce::ValueTree findTrack (Uid) const;
    juce::ValueTree findClip (Uid) const;
    juce::ValueTree findSource (Uid) const;
    juce::ValueTree findMarker (Uid) const;

    /** Pitch correction state of a source (defaults if it has none). Its inputKey names the
        repairs it applies over (none while comparing with the original). */
    PitchState getPitchState (Uid source) const;

    /** Noise repair state of a source (defaults if it has none). */
    RepairState getRepairState (Uid source) const;

    /** A/B of repairs: while on, playback leaves them out. Transient: never saved, not undoable,
        doesn't count as an unsaved change. (A property of the root, so listeners hear it.) */
    void setComparingOriginal (bool compare);
    bool isComparingOriginal() const;

    /** The track that owns a clip node. */
    static juce::ValueTree trackOfClip (const juce::ValueTree& clip) { return clip.getParent(); }

    std::vector<TrackData> getTracks() const;
    std::vector<ClipData> getClips (Uid track, std::optional<int> lane = std::nullopt) const;
    std::vector<SourceData> getSources() const;
    std::vector<MarkerData> getMarkers() const;
    SourceDestPoints getSourceDestPoints() const;

    /** Last sample covered by any clip on any lane (0 for an empty session). */
    SampleTime getContentEnd() const;

    /** Highest take number used so far. */
    int getLastTakeNumber() const;

    //==============================================================================
    /** Allocates a new uid. Not undoable on purpose: uids are never reused. */
    Uid allocateUid();

    /** Allocates the next record pass number. */
    int allocateTakeNumber();

private:
    void markSaved();
    juce::File projectSubfolder (const char* name) const { return sessionFile == juce::File() ? juce::File() : getProjectFolder().getChildFile (name); }

    juce::ValueTree state;
    juce::UndoManager undoManager { 0, 500 };
    juce::File sessionFile;
    int savedTransactionMarker = 0;
    juce::String savedXmlHash, savedAllHash;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Session)
};

} // namespace fermata
