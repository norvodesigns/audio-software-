// The Edit workspace side of WorkspaceShellModel (see the class comment in the header).

#include "WorkspaceShellModel.h"
#include "TakeWaveform.h"

#include <algorithm>
#include <cmath>

namespace fermata::ui
{

namespace
{
    const juce::Identifier editType { "EDIT" };
    const juce::Identifier fadeShapeProperty { "fadeShape" };

    constexpr double gainCrossfadeMs = 10.0;    // where a gain change starts and ends
    constexpr double silenceFadeMs = 10.0;      // either side of a silenced range

    FadeCurve toCurve (EditFadeShape s) noexcept
    {
        switch (s)
        {
            case EditFadeShape::natural: return FadeCurve::exponential;
            case EditFadeShape::linear:  return FadeCurve::linear;
            case EditFadeShape::smooth:  break;
        }

        return FadeCurve::sCurve;
    }

    EditFadeShape toEditShape (FadeCurve c) noexcept
    {
        switch (c)
        {
            case FadeCurve::exponential: return EditFadeShape::natural;
            case FadeCurve::linear:      return EditFadeShape::linear;
            case FadeCurve::sCurve:
            case FadeCurve::equalPower:  break;
        }

        return EditFadeShape::smooth;
    }

    juce::String clipLabel (const ClipData& c)
    {
        if (c.take > 0)
            return "Take " + juce::String (c.take);

        return c.name.isNotEmpty() ? c.name : juce::String ("Imported audio");
    }

    std::vector<ClipData> audibleCompClips (const Session& session, Uid track)
    {
        std::vector<ClipData> clips;

        for (const auto& c : session.getClips (track, compLane))
            if (! c.muted && c.length > 0)
                clips.push_back (c);

        return clips;   // z-order, top last
    }

    juce::String gainText (float db)
    {
        if (std::abs (db) < 0.05f)
            return "0 dB";

        return (db > 0 ? "+" : juce::String (juce::CharPointer_UTF8 ("\xe2\x88\x92"))) + juce::String (std::abs (db), 1) + " dB";
    }

    //==============================================================================
    /** The comp as heard, rendered by the engine's own mixer from a snapshot of the session. */
    class GraphAudio final : public HeardAudio
    {
    public:
        explicit GraphAudio (std::shared_ptr<const RenderGraph> g) : graph (std::move (g))
        {
            mixer.prepare (blockSize);
        }

        double getSampleRate() const override    { return graph->sampleRate; }
        juce::int64 getLength() const override   { return graph->contentEnd; }

        void read (float* dest, juce::int64 start, int numSamples) const override
        {
            const juce::ScopedLock sl (lock);
            buffer.setSize (2, juce::jmax (1, numSamples), false, false, true);

            Mixer::Options options;
            options.playing = true;
            mixer.render (*graph, start, numSamples, buffer, options);

            const auto* l = buffer.getReadPointer (0);
            const auto* r = buffer.getReadPointer (1);

            for (int i = 0; i < numSamples; ++i)
                dest[i] = 0.5f * (l[i] + r[i]);
        }

    private:
        static constexpr int blockSize = 8192;
        std::shared_ptr<const RenderGraph> graph;
        mutable Mixer mixer;
        mutable juce::AudioBuffer<float> buffer;
        mutable juce::CriticalSection lock;
    };
}

//==============================================================================
juce::String WorkspaceShellModel::placeText (SampleTime t) const
{
    const auto seconds = juce::jmax (0.0, (double) t / sampleRate());
    const auto tenths = (juce::int64) std::floor (seconds * 10.0 + 1.0e-6);
    const auto minutes = tenths / 600;
    const auto rest = (double) (tenths % 600) / 10.0;

    if (minutes >= 60)
        return juce::String (minutes / 60) + ":" + juce::String (minutes % 60).paddedLeft ('0', 2) + ":"
             + juce::String (rest, 1).paddedLeft ('0', 4);

    return juce::String (minutes) + ":" + juce::String (rest, 1).paddedLeft ('0', 4);
}

juce::String WorkspaceShellModel::lengthText (SampleTime length) const
{
    const auto seconds = (double) length / sampleRate();

    if (seconds < 1.0)
        return juce::String ((int) std::lround (seconds * 1000.0)) + " ms";

    if (seconds < 60.0)
        return juce::String (seconds, seconds < 10.0 ? 2 : 1) + " s";

    return placeText (length);
}

void WorkspaceShellModel::nameStep (const juce::String& name)
{
    session().getUndoManager().setCurrentTransactionName (name);
}

//==============================================================================
void WorkspaceShellModel::ensureEdit() const
{
    if (! editDirty)
        return;

    editDirty = false;
    editPieces.clear();
    editJoins.clear();

    const auto track = getCompTrack();
    const auto clips = track != 0 ? audibleCompClips (session(), track) : std::vector<ClipData> {};
    int channels = 1;

    for (const auto& t : tracks())
        if (t.uid == track)
            channels = t.numChannels;

    editWaveform->set (clips, channels);

    if (clips.empty())
        return;

    const auto pieces = adapter_detail::topmostPieces (clips);
    editJoins = joinsOf (clips);

    for (size_t k = 0; k < pieces.size(); ++k)
    {
        const auto& p = pieces[k];
        const auto& c = clips[p.clip];

        EditPiece e;
        e.start = p.start;
        e.end = p.end;
        e.gainDb = c.gainDb;
        e.label = clipLabel (c);
        e.joinedBefore = k > 0 && pieces[k - 1].end == p.start;
        e.joinedAfter = k + 1 < pieces.size() && pieces[k + 1].start == p.end;

        if (! e.joinedBefore && p.start == c.start)
        {
            e.fadeIn = c.fadeIn;
            e.fadeInShape = toEditShape (c.fadeInCurve);
        }

        if (! e.joinedAfter && p.end == c.end())
        {
            e.fadeOut = c.fadeOut;
            e.fadeOutShape = toEditShape (c.fadeOutCurve);
        }

        editPieces.push_back (e);
    }

    // A join is shown at the centre of its crossfade.
    for (size_t k = 0; k + 1 < editPieces.size(); ++k)
    {
        if (! editPieces[k].joinedAfter)
            continue;

        const auto at = editPieces[k].end;

        for (const auto& j : editJoins)
            if (j.start <= at && at <= j.end)
            {
                editPieces[k].end = juce::jmax (editPieces[k].start + 1, j.centre);
                editPieces[k + 1].start = editPieces[k].end;
                break;
            }
    }
}

std::vector<WorkspaceShellModel::EditJoin> WorkspaceShellModel::joinsOf (const std::vector<ClipData>& clips) const
{
    std::vector<EditJoin> joins;
    const auto pieces = adapter_detail::topmostPieces (clips);

    for (size_t k = 0; k + 1 < pieces.size(); ++k)
    {
        const auto& p = pieces[k];
        const auto& q = pieces[k + 1];

        if (p.end != q.start)
            continue;

        const auto& cp = clips[p.clip];
        const auto& cq = clips[q.clip];
        EditJoin j;

        if (q.clip > p.clip)   // the later clip is on top and fades in over the earlier one
        {
            j.start = q.start;
            j.end = juce::jmin (q.end, q.start + cq.fadeIn);
        }
        else                   // the earlier clip is on top and fades out over the later one
        {
            j.start = juce::jmax (p.start, p.end - cp.fadeOut);
            j.end = p.end;
        }

        j.centre = j.start + (j.end - j.start) / 2;
        joins.push_back (j);
    }

    return joins;
}

SampleTime WorkspaceShellModel::snapToJoin (SampleTime t) const
{
    ensureEdit();

    for (const auto& j : editJoins)
        if (j.start <= t && t <= j.end)
            return j.centre;

    return t;
}

bool WorkspaceShellModel::ensureJoinAt (Uid track, SampleTime t)
{
    const auto clips = audibleCompClips (session(), track);

    for (const auto& c : clips)
        if (c.start == t || c.end() == t)
            return true;

    for (const auto& j : joinsOf (clips))
        if (j.start <= t && t <= j.end)
            return true;

    bool spans = false;
    for (const auto& c : clips)
        spans = spans || (c.start < t && t < c.end());

    if (! spans)
        return false;   // silence here: nothing to join

    ops().splitAt (t, { track }, compLane);

    // A short crossfade between the two halves of the clip on top, so a gain change on one
    // side never clicks. Clips beneath stay butt-joined; they are hidden here.
    const auto after = audibleCompClips (session(), track);
    std::optional<ClipData> left, right;

    for (const auto& c : after)
    {
        if (c.end() == t)  left = c;    // later entries are higher: the last match is the top one
        if (c.start == t)  right = c;
    }

    if (left.has_value() && right.has_value())
        ops().crossfade (left->uid, right->uid, msToSamples (gainCrossfadeMs), FadeCurve::linear);

    return true;
}

//==============================================================================
const WaveformSource* WorkspaceShellModel::getEditWaveform() const
{
    ensureEdit();
    return editWaveform.get();
}

std::shared_ptr<const HeardAudio> WorkspaceShellModel::getHeardAudio() const
{
    if (heardAudio == nullptr || heardAudioVersion != editVersion)
    {
        std::shared_ptr<const RenderGraph> graph (buildRenderGraph (session(), workspace.getSources(), heardRuntimes).release());
        heardAudio = std::make_shared<GraphAudio> (std::move (graph));
        heardAudioVersion = editVersion;
    }

    return heardAudio;
}

std::vector<EditPiece> WorkspaceShellModel::getEditPieces() const
{
    ensureEdit();
    return editPieces;
}

//==============================================================================
bool WorkspaceShellModel::splitAt (juce::int64 position)
{
    if (engine().isRecording() || position <= 0)
        return false;

    EditOps::Gesture step (ops(), "Split at " + placeText (position));
    return ! ops().splitAt (position).isEmpty();
}

bool WorkspaceShellModel::deleteRange (juce::int64 start, juce::int64 end)
{
    if (engine().isRecording() || end <= start)
        return false;

    EditOps::Gesture step (ops(), "Delete " + lengthText (end - start) + " at " + placeText (start));
    return ops().deleteRange (start, end, {}, true, msToSamples (getDefaultCrossfadeMs()), FadeCurve::equalPower);
}

bool WorkspaceShellModel::silenceRange (juce::int64 start, juce::int64 end)
{
    if (engine().isRecording() || end <= start)
        return false;

    bool any = false;
    for (const auto& t : tracks())
        for (const auto& c : audibleCompClips (session(), t.uid))
            any = any || (c.start < end && start < c.end());

    if (! any)
        return false;

    EditOps::Gesture step (ops(), "Silence " + lengthText (end - start) + " at " + placeText (start));
    ops().deleteRange (start, end, {}, false);

    // Short fades into and out of the silence, so its edges don't click.
    const auto fade = msToSamples (silenceFadeMs);

    for (const auto& t : tracks())
        for (const auto& c : audibleCompClips (session(), t.uid))
        {
            if (c.end() == start && c.fadeOut < fade)
                ops().setClipFade (c.uid, EditOps::Edge::out, fade, FadeCurve::sCurve);

            if (c.start == end && c.fadeIn < fade)
                ops().setClipFade (c.uid, EditOps::Edge::in, fade, FadeCurve::sCurve);
        }

    return true;
}

bool WorkspaceShellModel::fadeIn (juce::int64 start, juce::int64 end, EditFadeShape shape)
{
    if (engine().isRecording() || end <= start)
        return false;

    EditOps::Gesture step (ops(), "Fade in " + lengthText (end - start) + " at " + placeText (start));
    bool any = false;

    for (const auto& t : tracks())
    {
        const auto clips = audibleCompClips (session(), t.uid);
        bool spanned = false;

        for (const auto& c : clips)
        {
            if (c.start <= start && start < c.end())
            {
                spanned = true;
                ops().trimClipStart (c.uid, start);
                ops().setClipFade (c.uid, EditOps::Edge::in, end - start, toCurve (shape));
                any = true;
            }
        }

        if (! spanned)   // the range starts in silence: fade in whatever starts inside it
        {
            for (const auto& c : clips)
                if (start < c.start && c.start < end)
                {
                    ops().setClipFade (c.uid, EditOps::Edge::in, end - c.start, toCurve (shape));
                    any = true;
                }
        }
    }

    return any;
}

bool WorkspaceShellModel::fadeOut (juce::int64 start, juce::int64 end, EditFadeShape shape)
{
    if (engine().isRecording() || end <= start)
        return false;

    EditOps::Gesture step (ops(), "Fade out " + lengthText (end - start) + " at " + placeText (start));
    bool any = false;

    for (const auto& t : tracks())
    {
        const auto clips = audibleCompClips (session(), t.uid);
        bool spanned = false;

        for (const auto& c : clips)
        {
            if (c.start < end && end <= c.end())
            {
                spanned = true;
                ops().trimClipEnd (c.uid, end);
                ops().setClipFade (c.uid, EditOps::Edge::out, end - start, toCurve (shape));
                any = true;
            }
        }

        if (! spanned)   // the range ends in silence: fade out whatever ends inside it
        {
            for (const auto& c : clips)
                if (start < c.end() && c.end() < end)
                {
                    ops().setClipFade (c.uid, EditOps::Edge::out, c.end() - start, toCurve (shape));
                    any = true;
                }
        }
    }

    return any;
}

bool WorkspaceShellModel::changeGain (juce::int64 start, juce::int64 end, float deltaDb)
{
    if (engine().isRecording())
        return false;

    start = snapToJoin (start);
    end = snapToJoin (end);

    if (end - start < msToSamples (2.0 * gainCrossfadeMs))
        return false;

    EditOps::Gesture step (ops(), "Gain");
    bool any = false;

    for (const auto& t : tracks())
    {
        ensureJoinAt (t.uid, start);
        ensureJoinAt (t.uid, end);

        // A clip is in the range when most of it is: crossfades reach a little either side.
        for (const auto& c : audibleCompClips (session(), t.uid))
        {
            const auto overlap = juce::jmin (end, c.end()) - juce::jmax (start, c.start);

            if (overlap * 2 > c.length)
            {
                ops().setClipGain (c.uid, c.gainDb + deltaDb);
                any = true;
            }
        }
    }

    if (any)
    {
        const auto now = getRangeGain (start, end);
        nameStep ((now.has_value() ? "Gain " + gainText (*now) : juce::String ("Gain change"))
                  + ", " + lengthText (end - start) + " at " + placeText (start));
    }

    return any;
}

juce::int64 WorkspaceShellModel::getEditLength() const
{
    // Only the comp is edited here, so the span follows the comp rather than
    // the longest take (a delete shortens the comp but not the takes).
    ensureEdit();

    SampleTime end = 0;
    for (const auto& p : editPieces)
        end = juce::jmax (end, p.end);

    const auto minimum = (SampleTime) std::llround (sampleRate() * 30.0);
    return juce::jmax (minimum, (SampleTime) ((double) end * 1.02));
}

std::optional<float> WorkspaceShellModel::getRangeGain (juce::int64 start, juce::int64 end) const
{
    start = snapToJoin (start);
    end = snapToJoin (end);
    ensureEdit();

    std::optional<float> gain;

    for (const auto& p : editPieces)
    {
        const auto overlap = juce::jmin (end, p.end) - juce::jmax (start, p.start);

        if (overlap <= 0)
            continue;

        if (gain.has_value() && std::abs (*gain - p.gainDb) > 0.01f)
            return std::nullopt;

        gain = p.gainDb;
    }

    return gain;
}

void WorkspaceShellModel::setPieceFade (int piece, bool in, juce::int64 length)
{
    ensureEdit();

    if (! juce::isPositiveAndBelow (piece, (int) editPieces.size()) || engine().isRecording())
        return;

    const auto p = editPieces[(size_t) piece];

    if (in ? p.joinedBefore : p.joinedAfter)
        return;   // a join's crossfade belongs to the Comp page

    const auto edge = in ? p.start : p.end;
    const auto existing = in ? p.fadeIn : p.fadeOut;
    const auto curve = existing > 0 ? toCurve (in ? p.fadeInShape : p.fadeOutShape) : toCurve (getEditFadeShape());
    length = juce::jlimit<juce::int64> (0, p.end - p.start, length);

    EditOps::Gesture step (ops(), in ? "Fade in" : "Fade out");

    for (const auto& t : tracks())
        for (const auto& c : audibleCompClips (session(), t.uid))
        {
            if (in && c.start == edge)
                ops().setClipFade (c.uid, EditOps::Edge::in, length, existing > 0 && c.fadeIn > 0 ? c.fadeInCurve : curve);
            else if (! in && c.end() == edge)
                ops().setClipFade (c.uid, EditOps::Edge::out, length, existing > 0 && c.fadeOut > 0 ? c.fadeOutCurve : curve);
        }

    nameStep ((in ? "Fade in " : "Fade out ") + lengthText (length) + " at " + placeText (in ? edge : edge - length));
}

EditFadeShape WorkspaceShellModel::getEditFadeShape() const
{
    const auto node = session().getState().getChildWithName (ids::UI_STATE).getChildWithName (editType);
    const auto v = (int) node.getProperty (fadeShapeProperty, (int) EditFadeShape::smooth);
    return juce::isPositiveAndNotGreaterThan (v, (int) EditFadeShape::linear) ? static_cast<EditFadeShape> (v) : EditFadeShape::smooth;
}

void WorkspaceShellModel::setEditFadeShape (EditFadeShape shape)
{
    session().getUiState().getOrCreateChildWithName (editType, nullptr).setProperty (fadeShapeProperty, (int) shape, nullptr);
}

//==============================================================================
std::vector<EditHistoryEntry> WorkspaceShellModel::getEditHistory (int maxEntries) const
{
    auto& um = session().getUndoManager();
    const auto redo = um.getRedoDescriptions();   // next redo first
    const auto undo = um.getUndoDescriptions();   // latest first

    auto entryFor = [] (const juce::String& name, bool undone)
    {
        EditHistoryEntry e;
        e.what = name;
        e.undone = undone;

        // Our own steps end with " at m:ss.s".
        const auto at = name.lastIndexOf (" at ");
        if (at > 0)
        {
            const auto place = name.substring (at + 4);
            if (place.isNotEmpty() && place.containsOnly ("0123456789:."))
            {
                e.what = name.substring (0, at);
                e.where = place;
            }
        }

        return e;
    };

    std::vector<EditHistoryEntry> entries;

    for (int i = redo.size(); --i >= 0;)
        entries.push_back (entryFor (redo[i], true));

    for (const auto& name : undo)
        entries.push_back (entryFor (name, false));

    if (maxEntries >= 0 && (int) entries.size() > maxEntries)
        entries.resize ((size_t) maxEntries);   // the newest; indices stay those goToHistoryEntry takes

    return entries;
}

void WorkspaceShellModel::goToHistoryEntry (int index)
{
    auto& um = session().getUndoManager();
    const auto redoCount = um.getRedoDescriptions().size();
    const auto undoCount = um.getUndoDescriptions().size();

    if (! juce::isPositiveAndBelow (index, redoCount + undoCount))
        return;

    if (index < redoCount)
    {
        for (int i = 0; i < redoCount - index; ++i)
            redo();
    }
    else
    {
        for (int i = 0; i < index - redoCount; ++i)
            undo();
    }
}

} // namespace fermata::ui
