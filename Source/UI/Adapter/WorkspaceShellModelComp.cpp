// The Comp workspace side of WorkspaceShellModel (see the class comment in the header).

#include "WorkspaceShellModel.h"
#include "TakeWaveform.h"

#include <algorithm>

namespace fermata::ui
{

namespace
{
    // Crossfade used for new edits, kept with the session (UI state, not undoable)
    const juce::Identifier compType { "COMP" };
    const juce::Identifier crossfadeMsProperty { "crossfadeMs" };
    const juce::Identifier fadeShapeProperty { "fadeShape" };
    constexpr double defaultCrossfadeMs = 20.0;
    constexpr double maxCrossfadeMs = 1000.0;

    FadeCurve toCurve (CompFadeShape s) noexcept
    {
        switch (s)
        {
            case CompFadeShape::linear: return FadeCurve::linear;
            case CompFadeShape::sCurve: return FadeCurve::sCurve;
            case CompFadeShape::equalPower: break;
        }

        return FadeCurve::equalPower;
    }

    CompFadeShape toShape (FadeCurve c) noexcept
    {
        switch (c)
        {
            case FadeCurve::linear: return CompFadeShape::linear;
            case FadeCurve::sCurve: return CompFadeShape::sCurve;
            case FadeCurve::equalPower:
            case FadeCurve::exponential: break;
        }

        return CompFadeShape::equalPower;
    }

    juce::String clipLabel (const ClipData& c)
    {
        if (c.take > 0)
            return "Take " + juce::String (c.take);

        return c.name.isNotEmpty() ? c.name : juce::String ("Imported audio");
    }

    bool isTwin (const ClipData& a, const ClipData& b) noexcept
    {
        return a.lane == b.lane && a.take == b.take && a.start == b.start && a.length == b.length && a.offset == b.offset;
    }
}

//==============================================================================
juce::uint32 WorkspaceShellModel::getCompVersion() const
{
    return compVersion;
}

juce::int64 WorkspaceShellModel::getCompLength() const
{
    const auto minimum = (SampleTime) std::llround (sampleRate() * 30.0);
    return juce::jmax (minimum, (SampleTime) ((double) session().getContentEnd() * 1.02));
}

juce::String WorkspaceShellModel::getPassageName (juce::int64 position) const
{
    for (const auto& m : session().getMarkers())
        if (m.kind == MarkerKind::region && m.start <= position && position < m.end)
            return m.name;

    return {};
}

Uid WorkspaceShellModel::getCompTrack() const
{
    ensureComp();
    return compTrack;
}

void WorkspaceShellModel::ensureComp() const
{
    if (! compDirty)
        return;

    compDirty = false;
    compTakes.clear();
    compSegments.clear();
    compEdits.clear();
    compTrack = 0;

    const auto allTracks = tracks();

    // Takes, each drawn from the first track that has it (like the Record lanes).
    std::map<int, TakeSlot> byTake;
    std::map<Uid, int> channelsOf;

    for (const auto& t : allTracks)
    {
        channelsOf[t.uid] = t.numChannels;

        for (const auto& c : session().getClips (t.uid))
        {
            if (c.lane < 1 || c.take <= 0 || c.length <= 0)
                continue;

            auto& slot = byTake[c.take];

            if (slot.track == 0)
            {
                slot.take = c.take;
                slot.track = t.uid;
                slot.start = c.start;
                slot.end = c.end();
            }

            if (slot.track == t.uid)
            {
                slot.clips.push_back (c);
                slot.start = juce::jmin (slot.start, c.start);
                slot.end = juce::jmax (slot.end, c.end());
            }
        }
    }

    for (auto& [take, slot] : byTake)
    {
        auto& wave = takeWaveforms[take];
        if (wave == nullptr)
            wave = std::make_unique<TakeWaveform> (*this);

        wave->set (slot.clips, channelsOf[slot.track]);
        compTakes.push_back (std::move (slot));
    }

    // The comp: the first track with anything on its comp lane, in z-order (top last).
    std::vector<ClipData> clips;

    for (const auto& t : allTracks)
    {
        for (const auto& c : session().getClips (t.uid, compLane))
            if (! c.muted && c.length > 0)
                clips.push_back (c);

        if (! clips.empty())
        {
            compTrack = t.uid;
            break;
        }
    }

    if (clips.empty())
    {
        compWaveform->set ({}, 1);
        return;
    }

    // What you hear: the topmost clip between each pair of clip edges, merged into pieces.
    std::vector<SampleTime> edges;
    for (const auto& c : clips)
    {
        edges.push_back (c.start);
        edges.push_back (c.end());
    }

    std::sort (edges.begin(), edges.end());
    edges.erase (std::unique (edges.begin(), edges.end()), edges.end());

    struct Piece { SampleTime start, end; size_t clip; };
    std::vector<Piece> pieces;

    for (size_t i = 0; i + 1 < edges.size(); ++i)
    {
        const auto a = edges[i], b = edges[i + 1];

        for (size_t j = clips.size(); j-- > 0;)
        {
            if (clips[j].start <= a && clips[j].end() >= b)
            {
                if (! pieces.empty() && pieces.back().clip == j && pieces.back().end == a)
                    pieces.back().end = b;
                else
                    pieces.push_back ({ a, b, j });

                break;
            }
        }
    }

    // The comp's waveform shows exactly those pieces.
    std::vector<ClipData> visible;
    for (const auto& p : pieces)
    {
        auto c = clips[p.clip];
        c.offset += p.start - c.start;
        c.start = p.start;
        c.length = p.end - p.start;
        c.fadeIn = c.fadeOut = 0;
        visible.push_back (c);
    }

    compWaveform->set (visible, channelsOf[compTrack]);

    // Edits: where two pieces meet. The upper clip's fade over the lower one is the crossfade,
    // and the edit sits at its centre.
    std::vector<SampleTime> segStart, segEnd;
    for (const auto& p : pieces)
    {
        segStart.push_back (p.start);
        segEnd.push_back (p.end);
    }

    for (size_t k = 0; k + 1 < pieces.size(); ++k)
    {
        const auto& p = pieces[k];
        const auto& q = pieces[k + 1];

        if (p.end != q.start)
            continue;   // a gap, not an edit

        const auto& cp = clips[p.clip];
        const auto& cq = clips[q.clip];
        EditSlot slot;

        if (q.clip > p.clip)
        {
            slot.top = cq;
            slot.under = cp;
            slot.topFadesIn = true;
            slot.edit.fadeLength = cq.fadeIn;
            slot.edit.shape = toShape (cq.fadeInCurve);
            slot.edit.position = juce::jlimit (q.start, q.end, q.start + cq.fadeIn / 2);
        }
        else
        {
            slot.top = cp;
            slot.under = cq;
            slot.topFadesIn = false;
            slot.edit.fadeLength = cp.fadeOut;
            slot.edit.shape = toShape (cp.fadeOutCurve);
            slot.edit.position = juce::jlimit (p.start, p.end, p.end - cp.fadeOut / 2);
        }

        slot.edit.fromTake = cp.take;
        slot.edit.toTake = cq.take;
        slot.edit.fromLabel = clipLabel (cp);
        slot.edit.toLabel = clipLabel (cq);

        segEnd[k] = slot.edit.position;
        segStart[k + 1] = slot.edit.position;
        compEdits.push_back (std::move (slot));
    }

    // Where each piece's audio sits in its take (moved by source-to-destination edits)
    const auto takeLaneClips = session().getClips (compTrack);

    for (size_t k = 0; k < pieces.size(); ++k)
    {
        const auto& c = clips[pieces[k].clip];
        SampleTime shift = 0;

        for (const auto& t : takeLaneClips)
            if (t.lane >= 1 && t.source == c.source)
            {
                shift = (c.start - c.offset) - (t.start - t.offset);
                break;
            }

        compSegments.push_back ({ segStart[k], segEnd[k], c.take, clipLabel (c), shift });
    }
}

int WorkspaceShellModel::getNumCompTakes() const
{
    ensureComp();
    return (int) compTakes.size();
}

CompTakeInfo WorkspaceShellModel::getCompTake (int index) const
{
    ensureComp();

    if (! juce::isPositiveAndBelow (index, (int) compTakes.size()))
        return {};

    const auto& slot = compTakes[(size_t) index];
    return { slot.take, "Take " + juce::String (slot.take), takeDetail (slot.take), slot.start, slot.end };
}

const WaveformSource* WorkspaceShellModel::getCompTakeWaveform (int index) const
{
    ensureComp();

    if (! juce::isPositiveAndBelow (index, (int) compTakes.size()))
        return nullptr;

    const auto it = takeWaveforms.find (compTakes[(size_t) index].take);
    return it != takeWaveforms.end() ? it->second.get() : nullptr;
}

std::vector<CompSegment> WorkspaceShellModel::getCompSegments() const
{
    ensureComp();
    return compSegments;
}

const WaveformSource* WorkspaceShellModel::getCompWaveform() const
{
    ensureComp();
    return compWaveform.get();
}

std::vector<CompEdit> WorkspaceShellModel::getCompEdits() const
{
    ensureComp();
    std::vector<CompEdit> result;

    for (const auto& e : compEdits)
        result.push_back (e.edit);

    return result;
}

const std::vector<WorkspaceShellModel::EditSlot>& WorkspaceShellModel::getEditSlots() const
{
    ensureComp();
    return compEdits;
}

//==============================================================================
SampleTime WorkspaceShellModel::msToSamples (double ms) const
{
    return (SampleTime) std::llround (ms * sampleRate() / 1000.0);
}

juce::ValueTree WorkspaceShellModel::compSettings (bool create) const
{
    if (create)
        return session().getUiState().getOrCreateChildWithName (compType, nullptr);

    return session().getState().getChildWithName (ids::UI_STATE).getChildWithName (compType);
}

double WorkspaceShellModel::getDefaultCrossfadeMs() const
{
    return juce::jlimit (0.0, maxCrossfadeMs, (double) compSettings (false).getProperty (crossfadeMsProperty, defaultCrossfadeMs));
}

CompFadeShape WorkspaceShellModel::getDefaultFadeShape() const
{
    const auto v = (int) compSettings (false).getProperty (fadeShapeProperty, (int) CompFadeShape::equalPower);
    return juce::isPositiveAndNotGreaterThan (v, (int) CompFadeShape::sCurve) ? static_cast<CompFadeShape> (v) : CompFadeShape::equalPower;
}

void WorkspaceShellModel::setDefaultCrossfade (double ms, CompFadeShape shape)
{
    auto node = compSettings (true);
    node.setProperty (crossfadeMsProperty, juce::jlimit (0.0, maxCrossfadeMs, ms), nullptr);
    node.setProperty (fadeShapeProperty, (int) shape, nullptr);
}

//==============================================================================
void WorkspaceShellModel::useTake (int take, juce::int64 start, juce::int64 end)
{
    if (take <= 0 || end - start < msToSamples (5.0) || engine().isRecording())
        return;

    clearAudition();   // so the change is heard straight away
    ops().promoteTake (take, start, end, msToSamples (getDefaultCrossfadeMs()), {}, toCurve (getDefaultFadeShape()));
}

void WorkspaceShellModel::clearAudition()
{
    auditionedTake = 0;

    for (auto track : session().getTracksTree())
        if ((int) track.getProperty (ids::auditionLane, -1) >= 1)
            track.setProperty (ids::auditionLane, -1, nullptr);
}

void WorkspaceShellModel::auditionTake (int take)
{
    if (take <= 0)
    {
        clearAudition();
        return;
    }

    const auto position = engine().getPosition();

    for (auto track : session().getTracksTree())
    {
        // The lane holding this take at the playhead, else the nearest part of it.
        int lane = -1;
        SampleTime nearest = std::numeric_limits<SampleTime>::max();

        for (const auto& c : session().getClips (static_cast<Uid> (static_cast<juce::int64> (track[ids::uid]))))
        {
            if (c.lane < 1 || c.take != take)
                continue;

            const auto distance = c.contains (position) ? 0 : juce::jmin (std::abs (c.start - position), std::abs (c.end() - position));

            if (distance < nearest)
            {
                nearest = distance;
                lane = c.lane;
            }
        }

        // Directly, not through EditOps: listening is not an edit and must not enter the undo history.
        if ((int) track.getProperty (ids::auditionLane, -1) != lane)
            track.setProperty (ids::auditionLane, lane, nullptr);
    }

    auditionedTake = take;
}

//==============================================================================
void WorkspaceShellModel::setEditFade (int edit, juce::int64 length, CompFadeShape shape)
{
    ensureComp();

    if (! juce::isPositiveAndBelow (edit, (int) compEdits.size()) || engine().isRecording())
        return;

    const auto slot = compEdits[(size_t) edit];   // a copy: editing rebuilds the list
    const auto& top = slot.top;
    const auto& under = slot.under;
    const auto centre = slot.edit.position;
    const auto curve = toCurve (shape);

    auto sourceLength = [this] (Uid source) { return SourceData::fromTree (session().findSource (source)).length; };

    // Keep the edit where it is: the crossfade grows or shrinks around its centre, as far as both
    // takes have audio to give and without reaching past either clip.
    auto half = juce::jmax<SampleTime> (0, length / 2);

    if (slot.topFadesIn)
    {
        half = std::min ({ half, centre - (top.start - top.offset), top.end() - top.fadeOut - centre,
                             (under.start - under.offset + sourceLength (under.source)) - centre,
                             centre - under.start, centre });
    }
    else
    {
        half = std::min ({ half, (top.start - top.offset + sourceLength (top.source)) - centre, centre - (top.start + top.fadeIn),
                             centre - (under.start - under.offset), under.end() - centre });
    }

    half = juce::jmax<SampleTime> (0, half);
    const auto fadeStart = centre - half, fadeEnd = centre + half;

    // Map each track's twin of `under` by track, then work track by track.
    std::map<Uid, ClipData> unders;
    for (const auto& t : tracks())
        for (const auto& c : session().getClips (t.uid, compLane))
            if (isTwin (c, under)) { unders[t.uid] = c; break; }

    EditOps::Gesture step (ops(), "Crossfade");

    for (const auto& t : tracks())
    {
        std::optional<ClipData> topTwin;
        for (const auto& c : session().getClips (t.uid, compLane))
            if (isTwin (c, top)) { topTwin = c; break; }

        if (! topTwin)
            continue;

        const auto underIt = unders.find (t.uid);

        if (slot.topFadesIn)
        {
            if (underIt != unders.end() && underIt->second.end() < fadeEnd)
            {
                ops().trimClipEnd (underIt->second.uid, fadeEnd);
                ops().setClipFade (underIt->second.uid, EditOps::Edge::out, 0, underIt->second.fadeOutCurve);
            }

            ops().trimClipStart (topTwin->uid, fadeStart);
            ops().setClipFade (topTwin->uid, EditOps::Edge::in, fadeEnd - fadeStart, curve);
        }
        else
        {
            if (underIt != unders.end() && underIt->second.start > fadeStart)
            {
                ops().trimClipStart (underIt->second.uid, fadeStart);
                ops().setClipFade (underIt->second.uid, EditOps::Edge::in, 0, underIt->second.fadeInCurve);
            }

            ops().trimClipEnd (topTwin->uid, fadeEnd);
            ops().setClipFade (topTwin->uid, EditOps::Edge::out, fadeEnd - fadeStart, curve);
        }
    }
}

bool WorkspaceShellModel::slideEdit (int edit, juce::int64 delta)
{
    ensureComp();

    if (! juce::isPositiveAndBelow (edit, (int) compEdits.size()) || delta == 0 || engine().isRecording())
        return false;

    const auto slot = compEdits[(size_t) edit];
    const auto& top = slot.top;
    const auto& under = slot.under;
    const auto fade = slot.edit.fadeLength;

    auto sourceLength = [this] (Uid source) { return SourceData::fromTree (session().findSource (source)).length; };

    // Stay between the neighbouring edits, and within the audio both takes have.
    SampleTime lo = 0, hi = std::numeric_limits<SampleTime>::max();
    const auto margin = msToSamples (1.0);

    for (size_t i = 0; i < compEdits.size(); ++i)
    {
        const auto& other = compEdits[i].edit;
        if ((int) i < edit) lo = juce::jmax (lo, other.position + other.fadeLength / 2 + margin);
        if ((int) i > edit) hi = juce::jmin (hi, other.position - other.fadeLength / 2 - margin);
    }

    SampleTime fadeStart, newFadeStart;

    if (slot.topFadesIn)
    {
        fadeStart = top.start;
        lo = std::max ({ lo, top.start - top.offset, under.start });
        hi = std::min ({ hi, top.end() - top.fadeOut, under.start - under.offset + sourceLength (under.source) });
    }
    else
    {
        fadeStart = top.end() - fade;
        lo = std::max ({ lo, top.start + top.fadeIn, under.start - under.offset });
        hi = std::min ({ hi, top.start - top.offset + sourceLength (top.source), under.end() });
    }

    if (hi - fade < lo)
        return false;

    newFadeStart = juce::jlimit (lo, hi - fade, fadeStart + delta);

    if (newFadeStart == fadeStart)
        return false;

    const auto newFadeEnd = newFadeStart + fade;

    std::map<Uid, ClipData> unders;
    for (const auto& t : tracks())
        for (const auto& c : session().getClips (t.uid, compLane))
            if (isTwin (c, under)) { unders[t.uid] = c; break; }

    EditOps::Gesture step (ops(), "Slide Edit");

    for (const auto& t : tracks())
    {
        std::optional<ClipData> topTwin;
        for (const auto& c : session().getClips (t.uid, compLane))
            if (isTwin (c, top)) { topTwin = c; break; }

        if (! topTwin)
            continue;

        const auto underIt = unders.find (t.uid);

        if (slot.topFadesIn)
        {
            if (underIt != unders.end() && underIt->second.end() < newFadeEnd)
                ops().trimClipEnd (underIt->second.uid, newFadeEnd);

            ops().trimClipStart (topTwin->uid, newFadeStart);
            ops().setClipFade (topTwin->uid, EditOps::Edge::in, fade, topTwin->fadeInCurve);
        }
        else
        {
            if (underIt != unders.end() && underIt->second.start > newFadeStart)
                ops().trimClipStart (underIt->second.uid, newFadeStart);

            ops().trimClipEnd (topTwin->uid, newFadeEnd);
            ops().setClipFade (topTwin->uid, EditOps::Edge::out, fade, topTwin->fadeOutCurve);
        }
    }

    return true;
}

//==============================================================================
CompSourceDest WorkspaceShellModel::getSourceDest() const
{
    const auto p = session().getSourceDestPoints();
    return { p.sourceTake, p.sourceIn, p.sourceOut, p.destIn, p.destOut };
}

void WorkspaceShellModel::setSourceDest (const CompSourceDest& p)
{
    SourceDestPoints points;
    points.sourceTake = p.sourceTake;
    points.sourceIn = p.sourceIn;
    points.sourceOut = p.sourceOut;
    points.destIn = p.destIn;
    points.destOut = p.destOut;
    ops().setSourceDestPoints (points);
}

bool WorkspaceShellModel::performSourceDestEdit (CompEditMode mode)
{
    if (engine().isRecording())
        return false;

    const auto m = mode == CompEditMode::insert  ? SourceDestMode::insert
                 : mode == CompEditMode::replace ? SourceDestMode::replace
                                                 : SourceDestMode::overwrite;

    clearAudition();
    return ! ops().sourceDestEdit (m, msToSamples (getDefaultCrossfadeMs()), {}, toCurve (getDefaultFadeShape())).isEmpty();
}

} // namespace fermata::ui
