#pragma once

#include "Session.h"

namespace fermata
{

/** How a source/destination edit places the source range on the destination. */
enum class SourceDestMode
{
    overwrite, ///< 3-point: source in/out placed at dest in, covering what is there
    insert,    ///< 3-point: material from dest in onward moves later to make room
    replace    ///< 4-point: dest in..out is replaced by source in..out; later material moves by the length difference
};

/**
    Every change to a Session goes through here, so that it lands in the session's undo history
    with a readable name ("Split", "Crossfade", ...).

    Each call is its own undo step. For continuous gestures (dragging a fader, a fade handle),
    hold a Gesture for the duration: all calls made while it is alive merge into one step.

    All functions run on the message thread. They validate their arguments and do nothing
    (returning false / 0 / empty) when an edit is impossible, e.g. trimming past the start of
    the source file.
*/
class EditOps
{
public:
    explicit EditOps (Session& s) : session (s) {}

    //==============================================================================
    class Gesture
    {
    public:
        Gesture (EditOps& o, const juce::String& name) : ops (o)
        {
            if (ops.gestureDepth++ == 0)
                ops.session.getUndoManager().beginNewTransaction (name);
        }
        ~Gesture() { --ops.gestureDepth; }

    private:
        EditOps& ops;
        JUCE_DECLARE_NON_COPYABLE (Gesture)
    };

    //==============================================================================
    // Tracks
    Uid addTrack (const juce::String& name, int numChannels = 2, int firstInput = 0);
    void removeTrack (Uid track);
    void moveTrack (Uid track, int newIndex);
    void setTrackName (Uid track, const juce::String& name);
    void setTrackColour (Uid track, juce::Colour colour);
    void setTrackGain (Uid track, float gainDb);
    void setTrackPan (Uid track, float pan);
    void setTrackMute (Uid track, bool mute);
    void setTrackSolo (Uid track, bool solo);
    void setTrackArmed (Uid track, bool armed);
    void setTrackMonitor (Uid track, MonitorMode mode);
    void setTrackInput (Uid track, int firstInput, int numChannels);
    void setTrackAuditionLane (Uid track, int lane);
    void setMasterGain (float gainDb);

    //==============================================================================
    // Sources and clips
    /** Adds a source node. If data.uid is 0 a new uid is allocated. Returns the uid. */
    Uid addSource (SourceData data);

    /** Adds a clip on top of the given track's z-order. Returns its uid, or 0 if invalid. */
    Uid addClip (Uid track, ClipData data);

    /** Moves clips in time by `delta` samples (clamped so none starts before 0), optionally to another track. */
    bool moveClips (const juce::Array<Uid>& clips, SampleTime delta, Uid targetTrack = 0);

    /** Moves a clip's start edge, keeping its audio in place (changes offset and length). */
    bool trimClipStart (Uid clip, SampleTime newStart);

    /** Moves a clip's end edge. */
    bool trimClipEnd (Uid clip, SampleTime newEnd);

    /** Splits every clip on `lane` of the given tracks (all tracks if empty) that spans `time`.
        Returns the uids of the new right-hand clips. */
    juce::Array<Uid> splitAt (SampleTime time, const juce::Array<Uid>& tracks = {}, int lane = compLane);

    void deleteClips (const juce::Array<Uid>& clips);

    /** Removes [start, end) from the comp lane of the given tracks (all if empty).
        With ripple, later material moves earlier to close the gap (and markers move with it
        when all tracks are affected); a crossfade of `xfadeLength` is then made at the join. */
    bool deleteRange (SampleTime start, SampleTime end, const juce::Array<Uid>& tracks = {},
                      bool ripple = false, SampleTime xfadeLength = 0,
                      FadeCurve curve = FadeCurve::equalPower);

    void setClipGain (Uid clip, float gainDb);
    void setClipMuted (Uid clip, bool muted);
    void setClipName (Uid clip, const juce::String& name);

    enum class Edge { in, out };
    /** Sets a fade length (clamped to the clip) and curve. */
    void setClipFade (Uid clip, Edge edge, SampleTime length, FadeCurve curve);

    /** Crossfades two clips on the same track and lane.
        - If they overlap, the top clip's fade over the overlap becomes the crossfade
          (`length` 0 means "the whole overlap").
        - If they butt together, both are extended into each other by up to length/2, using
          audio beyond their edges in the source files, and the later clip fades in on top.
        Returns false if no crossfade is possible (gap between clips, or no source handles). */
    bool crossfade (Uid clipA, Uid clipB, SampleTime length, FadeCurve curve = FadeCurve::equalPower);

    /** Moves a clip to the top of its track's z-order. */
    void bringToFront (Uid clip);

    //==============================================================================
    // Takes and comping
    /** Copies [start, end) of record pass `take` from the take lanes onto the comp lane of every
        track that has that take (or only `tracks`), on top, with crossfades of `xfadeLength`
        into the comp material at both ends. Comp clips that become completely hidden are removed.
        Returns the new comp clips. */
    juce::Array<Uid> promoteTake (int take, SampleTime start, SampleTime end, SampleTime xfadeLength,
                                  const juce::Array<Uid>& tracks = {}, FadeCurve curve = FadeCurve::equalPower);

    /** Puts `takeClip` (a clip on a take lane of `track`) onto the comp lane wherever the comp
        lane has nothing within the clip's time range, crossfading by `xfadeLength` into comp
        material at the joins. What the comp already holds is left alone. Returns the new comp clips. */
    juce::Array<Uid> fillCompGaps (Uid track, const ClipData& takeClip, SampleTime xfadeLength,
                                   FadeCurve curve = FadeCurve::equalPower);

    void setSourceDestPoints (const SourceDestPoints& points);

    /** Performs a 3- or 4-point edit from the session's SourceDestPoints. */
    juce::Array<Uid> sourceDestEdit (SourceDestMode mode, SampleTime xfadeLength,
                                     const juce::Array<Uid>& tracks = {}, FadeCurve curve = FadeCurve::equalPower);

    //==============================================================================
    // Pitch correction
    /** Turns correction of a source on or off and/or replaces its edits (pitchcore PitchEdit JSON).
        One undo step named `undoName`. Rendering is PitchService's job. */
    void setSourcePitch (Uid source, bool enabled, const juce::String& editsJson, const juce::String& undoName = "Pitch Edit");

    // Noise repair
    /** Replaces a source's repairs (repaircore RepairEdit JSON, empty = none) and its list of
        detected noises to keep (JSON). One undo step named `undoName`; several sources can share
        one step inside a Gesture. Rendering is RepairService's job. */
    void setSourceRepair (Uid source, const juce::String& editsJson, const juce::String& ignoredJson, const juce::String& undoName = "Repair");

    //==============================================================================
    // Markers
    Uid addMarker (MarkerKind kind, const juce::String& name, SampleTime start, SampleTime end = -1);
    void updateMarker (const MarkerData& marker);
    void removeMarker (Uid marker);

    //==============================================================================
    bool canUndo() const   { return session.getUndoManager().canUndo(); }
    bool canRedo() const   { return session.getUndoManager().canRedo(); }
    bool undo()            { return session.getUndoManager().undo(); }
    bool redo()            { return session.getUndoManager().redo(); }
    juce::String getUndoDescription() const { return session.getUndoManager().getUndoDescription(); }
    juce::String getRedoDescription() const { return session.getUndoManager().getRedoDescription(); }

    //==============================================================================
    /** Writes all fields of `data` to a clip node (undoable). Exposed for engine internals such as the recorder. */
    void writeClip (juce::ValueTree& clip, const ClipData& data);

private:
    /** Keeps helper calls inside the caller's transaction without renaming it. */
    struct Nesting
    {
        explicit Nesting (EditOps& o) : ops (o) { ++ops.gestureDepth; }
        ~Nesting() { --ops.gestureDepth; }
        EditOps& ops;
    };

    void beginTransaction (const juce::String& name);
    juce::UndoManager* um() { return &session.getUndoManager(); }
    SampleTime sourceLength (Uid source) const;
    juce::Array<juce::ValueTree> tracksOrAll (const juce::Array<Uid>& tracks) const;
    void setTrackProperty (Uid track, const juce::Identifier& id, const juce::var& value, const juce::String& undoName);

    /** Crossfades the comp-lane clip ending exactly at `t` with the one starting exactly at `t`. */
    bool crossfadeAtJoin (juce::ValueTree& track, SampleTime t, SampleTime length, FadeCurve curve);

    /** Shifts every comp-lane clip starting at or after `from` by `delta`. Splits a clip spanning `from` first. */
    void rippleCompLane (juce::ValueTree& track, SampleTime from, SampleTime delta);

    /** Places [srcStart, srcStart+len) of a source on top of the comp lane at `destStart`,
        extending into handles by up to xfade/2 each side where comp material lies underneath. */
    Uid overlayOnComp (juce::ValueTree& track, const ClipData& takeClip, SampleTime timelineStart, SampleTime timelineEnd,
                       SampleTime destStart, SampleTime xfadeLength, FadeCurve curve, bool withHandles);

    void removeHiddenCompClips (juce::ValueTree& track, const ClipData& top);

    Session& session;
    int gestureDepth = 0;
};

} // namespace fermata
