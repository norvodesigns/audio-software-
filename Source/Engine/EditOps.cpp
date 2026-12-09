#include "EditOps.h"

#include <algorithm>

namespace fermata
{

namespace
{
    const juce::Colour trackPalette[] = {
        juce::Colour (0xffc8a165), juce::Colour (0xff6f9fd8), juce::Colour (0xff8cbf7a), juce::Colour (0xffd07a7a),
        juce::Colour (0xffa58bd6), juce::Colour (0xff5fb8b0), juce::Colour (0xffd6a04f), juce::Colour (0xffb0b0b0)
    };

    SampleTime asTime (const juce::var& v, SampleTime fallback = 0)
    {
        return v.isVoid() ? fallback : static_cast<juce::int64> (v);
    }

    std::vector<juce::ValueTree> clipsOnLane (const juce::ValueTree& track, int lane)
    {
        std::vector<juce::ValueTree> result;
        for (auto c : track)
            if (c.hasType (ids::CLIP) && static_cast<int> (c[ids::lane]) == lane)
                result.push_back (c);
        return result;
    }
}

//==============================================================================
void EditOps::beginTransaction (const juce::String& name)
{
    if (gestureDepth == 0)
        session.getUndoManager().beginNewTransaction (name);
}

SampleTime EditOps::sourceLength (Uid source) const
{
    return asTime (session.findSource (source)[ids::length]);
}

juce::Array<juce::ValueTree> EditOps::tracksOrAll (const juce::Array<Uid>& tracks) const
{
    juce::Array<juce::ValueTree> result;

    if (tracks.isEmpty())
    {
        for (auto t : session.getTracksTree())
            result.add (t);
    }
    else
    {
        for (auto uid : tracks)
            if (auto t = session.findTrack (uid); t.isValid())
                result.add (t);
    }

    return result;
}

void EditOps::writeClip (juce::ValueTree& clip, const ClipData& d)
{
    clip.setProperty (ids::uid, d.uid, um());
    clip.setProperty (ids::source, d.source, um());
    clip.setProperty (ids::lane, d.lane, um());
    clip.setProperty (ids::start, d.start, um());
    clip.setProperty (ids::offset, d.offset, um());
    clip.setProperty (ids::length, d.length, um());
    clip.setProperty (ids::gainDb, d.gainDb, um());
    clip.setProperty (ids::fadeIn, d.fadeIn, um());
    clip.setProperty (ids::fadeInCurve, static_cast<int> (d.fadeInCurve), um());
    clip.setProperty (ids::fadeOut, d.fadeOut, um());
    clip.setProperty (ids::fadeOutCurve, static_cast<int> (d.fadeOutCurve), um());
    clip.setProperty (ids::take, d.take, um());
    clip.setProperty (ids::muted, d.muted, um());
    clip.setProperty (ids::name, d.name, um());
}

//==============================================================================
Uid EditOps::addTrack (const juce::String& name, int numChannels, int firstInput)
{
    beginTransaction ("Add Track");

    auto tracks = session.getTracksTree();
    juce::ValueTree t (ids::TRACK);
    const auto uid = session.allocateUid();
    const auto index = tracks.getNumChildren();

    t.setProperty (ids::uid, uid, nullptr);
    t.setProperty (ids::name, name.isNotEmpty() ? name : "Track " + juce::String (index + 1), nullptr);
    t.setProperty (ids::colour, trackPalette[index % juce::numElementsInArray (trackPalette)].toString(), nullptr);
    t.setProperty (ids::numChannels, juce::jlimit (1, 2, numChannels), nullptr);
    t.setProperty (ids::input, juce::jmax (0, firstInput), nullptr);
    t.setProperty (ids::gainDb, 0.0, nullptr);
    t.setProperty (ids::pan, 0.0, nullptr);
    t.setProperty (ids::mute, false, nullptr);
    t.setProperty (ids::solo, false, nullptr);
    t.setProperty (ids::armed, false, nullptr);
    t.setProperty (ids::monitor, static_cast<int> (MonitorMode::off), nullptr);
    t.setProperty (ids::auditionLane, -1, nullptr);

    tracks.appendChild (t, um());
    return uid;
}

void EditOps::removeTrack (Uid uid)
{
    if (auto t = session.findTrack (uid); t.isValid())
    {
        beginTransaction ("Delete Track");
        session.getTracksTree().removeChild (t, um());
    }
}

void EditOps::moveTrack (Uid uid, int newIndex)
{
    auto tracks = session.getTracksTree();
    auto t = session.findTrack (uid);
    if (! t.isValid())
        return;

    const auto oldIndex = tracks.indexOf (t);
    newIndex = juce::jlimit (0, tracks.getNumChildren() - 1, newIndex);
    if (oldIndex == newIndex)
        return;

    beginTransaction ("Move Track");
    tracks.moveChild (oldIndex, newIndex, um());
}

void EditOps::setTrackProperty (Uid uid, const juce::Identifier& id, const juce::var& value, const juce::String& undoName)
{
    if (auto t = session.findTrack (uid); t.isValid())
    {
        if (t[id] == value)
            return;
        beginTransaction (undoName);
        t.setProperty (id, value, um());
    }
}

void EditOps::setTrackName (Uid t, const juce::String& n)         { setTrackProperty (t, ids::name, n, "Rename Track"); }
void EditOps::setTrackColour (Uid t, juce::Colour c)               { setTrackProperty (t, ids::colour, c.toString(), "Track Colour"); }
void EditOps::setTrackGain (Uid t, float db)                       { setTrackProperty (t, ids::gainDb, juce::jlimit (-144.0f, 24.0f, db), "Track Gain"); }
void EditOps::setTrackPan (Uid t, float p)                         { setTrackProperty (t, ids::pan, juce::jlimit (-1.0f, 1.0f, p), "Track Pan"); }
void EditOps::setTrackMute (Uid t, bool m)                         { setTrackProperty (t, ids::mute, m, m ? "Mute" : "Unmute"); }
void EditOps::setTrackSolo (Uid t, bool s)                         { setTrackProperty (t, ids::solo, s, s ? "Solo" : "Unsolo"); }
void EditOps::setTrackArmed (Uid t, bool a)                        { setTrackProperty (t, ids::armed, a, a ? "Arm Track" : "Disarm Track"); }
void EditOps::setTrackMonitor (Uid t, MonitorMode m)               { setTrackProperty (t, ids::monitor, static_cast<int> (m), "Input Monitoring"); }
void EditOps::setTrackAuditionLane (Uid t, int lane)               { setTrackProperty (t, ids::auditionLane, lane >= 1 ? lane : -1, "Audition Take Lane"); }

void EditOps::setTrackInput (Uid uid, int firstInput, int numChannels)
{
    if (auto t = session.findTrack (uid); t.isValid())
    {
        beginTransaction ("Track Input");
        t.setProperty (ids::input, juce::jmax (0, firstInput), um());
        t.setProperty (ids::numChannels, juce::jlimit (1, 2, numChannels), um());
    }
}

void EditOps::setMasterGain (float gainDb)
{
    beginTransaction ("Master Gain");
    session.getState().setProperty (ids::masterGainDb, juce::jlimit (-144.0f, 24.0f, gainDb), um());
}

//==============================================================================
Uid EditOps::addSource (SourceData d)
{
    beginTransaction ("Add Audio");

    if (d.uid == 0)
        d.uid = session.allocateUid();

    juce::ValueTree s (ids::SOURCE);
    s.setProperty (ids::uid, d.uid, nullptr);
    s.setProperty (ids::file, d.file, nullptr);
    s.setProperty (ids::numChannels, d.numChannels, nullptr);
    s.setProperty (ids::length, d.length, nullptr);
    s.setProperty (ids::sampleRate, d.sampleRate, nullptr);
    s.setProperty (ids::origin, d.origin, nullptr);
    s.setProperty (ids::take, d.take, nullptr);
    s.setProperty (ids::name, d.name, nullptr);
    s.setProperty (ids::createdAt, juce::Time::getCurrentTime().toISO8601 (true), nullptr);

    session.getSourcesTree().appendChild (s, um());
    return d.uid;
}

Uid EditOps::addClip (Uid trackUid, ClipData d)
{
    auto track = session.findTrack (trackUid);
    const auto srcLen = sourceLength (d.source);

    if (! track.isValid() || srcLen <= 0 || d.length <= 0 || d.offset < 0 || d.offset + d.length > srcLen)
        return 0;

    beginTransaction ("Add Clip");

    d.uid = session.allocateUid();
    d.start = juce::jmax<SampleTime> (0, d.start);
    d.fadeIn = juce::jlimit<SampleTime> (0, d.length, d.fadeIn);
    d.fadeOut = juce::jlimit<SampleTime> (0, d.length - d.fadeIn, d.fadeOut);

    juce::ValueTree clip (ids::CLIP);
    writeClip (clip, d);
    track.appendChild (clip, um());
    return d.uid;
}

bool EditOps::moveClips (const juce::Array<Uid>& uids, SampleTime delta, Uid targetTrackUid)
{
    juce::Array<juce::ValueTree> clips;
    for (auto uid : uids)
        if (auto c = session.findClip (uid); c.isValid())
            clips.add (c);

    if (clips.isEmpty())
        return false;

    // Clamp so the earliest clip doesn't move before zero; relative spacing is preserved.
    SampleTime earliest = std::numeric_limits<SampleTime>::max();
    for (auto& c : clips)
        earliest = juce::jmin (earliest, asTime (c[ids::start]));
    delta = juce::jmax (delta, -earliest);

    auto target = targetTrackUid != 0 ? session.findTrack (targetTrackUid) : juce::ValueTree();
    if (delta == 0 && ! target.isValid())
        return false;

    beginTransaction (clips.size() == 1 ? "Move Clip" : "Move Clips");

    for (auto& c : clips)
    {
        c.setProperty (ids::start, asTime (c[ids::start]) + delta, um());

        if (target.isValid() && c.getParent() != target)
        {
            c.getParent().removeChild (c, um());
            target.appendChild (c, um());
        }
    }

    return true;
}

bool EditOps::trimClipStart (Uid uid, SampleTime newStart)
{
    auto c = session.findClip (uid);
    if (! c.isValid())
        return false;

    auto d = ClipData::fromTree (c);
    newStart = juce::jlimit (juce::jmax<SampleTime> (0, d.start - d.offset), d.end() - 1, newStart);
    if (newStart == d.start)
        return false;

    const auto shift = newStart - d.start;
    d.start = newStart;
    d.offset += shift;
    d.length -= shift;
    d.fadeIn = juce::jlimit<SampleTime> (0, d.length, d.fadeIn - juce::jmax<SampleTime> (0, shift));
    d.fadeOut = juce::jmin (d.fadeOut, d.length - d.fadeIn);

    beginTransaction ("Trim Clip Start");
    writeClip (c, d);
    return true;
}

bool EditOps::trimClipEnd (Uid uid, SampleTime newEnd)
{
    auto c = session.findClip (uid);
    if (! c.isValid())
        return false;

    auto d = ClipData::fromTree (c);
    const auto maxEnd = d.start + (sourceLength (d.source) - d.offset);
    newEnd = juce::jlimit (d.start + 1, maxEnd, newEnd);
    if (newEnd == d.end())
        return false;

    d.length = newEnd - d.start;
    d.fadeOut = juce::jlimit<SampleTime> (0, d.length, d.fadeOut);
    d.fadeIn = juce::jmin (d.fadeIn, d.length - d.fadeOut);

    beginTransaction ("Trim Clip End");
    writeClip (c, d);
    return true;
}

juce::Array<Uid> EditOps::splitAt (SampleTime time, const juce::Array<Uid>& trackUids, int lane)
{
    juce::Array<Uid> created;
    bool begun = false;

    for (auto track : tracksOrAll (trackUids))
    {
        for (auto c : clipsOnLane (track, lane))
        {
            auto left = ClipData::fromTree (c);
            if (! (time > left.start && time < left.end()))
                continue;

            if (! begun)
            {
                beginTransaction ("Split");
                begun = true;
            }

            auto right = left;
            right.uid = session.allocateUid();
            right.start = time;
            right.offset = left.offset + (time - left.start);
            right.length = left.end() - time;
            right.fadeIn = 0;
            right.fadeOut = juce::jmin (left.fadeOut, right.length);

            left.length = time - left.start;
            left.fadeOut = 0;
            left.fadeIn = juce::jmin (left.fadeIn, left.length);

            writeClip (c, left);

            juce::ValueTree rightTree (ids::CLIP);
            writeClip (rightTree, right);
            track.addChild (rightTree, track.indexOf (c) + 1, um()); // same layer as the original
            created.add (right.uid);
        }
    }

    return created;
}

void EditOps::deleteClips (const juce::Array<Uid>& uids)
{
    bool begun = false;
    for (auto uid : uids)
    {
        if (auto c = session.findClip (uid); c.isValid())
        {
            if (! begun)
            {
                beginTransaction (uids.size() == 1 ? "Delete Clip" : "Delete Clips");
                begun = true;
            }
            c.getParent().removeChild (c, um());
        }
    }
}

void EditOps::rippleCompLane (juce::ValueTree& track, SampleTime from, SampleTime delta)
{
    if (delta == 0)
        return;

    splitAt (from, { static_cast<Uid> (static_cast<juce::int64> (track[ids::uid])) }, compLane);

    for (auto c : clipsOnLane (track, compLane))
    {
        const auto s = asTime (c[ids::start]);
        if (s >= from)
            c.setProperty (ids::start, juce::jmax<SampleTime> (0, s + delta), um());
    }
}

bool EditOps::deleteRange (SampleTime start, SampleTime end, const juce::Array<Uid>& trackUids,
                           bool ripple, SampleTime xfadeLength, FadeCurve curve)
{
    if (end <= start)
        return false;

    auto tracks = tracksOrAll (trackUids);
    if (tracks.isEmpty())
        return false;

    beginTransaction (ripple ? "Ripple Delete" : "Delete Range");
    Nesting nesting (*this); // helpers called below must not start their own transactions

    for (auto track : tracks)
    {
        const juce::Array<Uid> just { static_cast<Uid> (static_cast<juce::int64> (track[ids::uid])) };
        splitAt (start, just, compLane);
        splitAt (end, just, compLane);

        for (auto c : clipsOnLane (track, compLane))
        {
            const auto d = ClipData::fromTree (c);
            if (d.start >= start && d.end() <= end)
                track.removeChild (c, um());
        }

        if (ripple)
        {
            for (auto c : clipsOnLane (track, compLane))
                if (const auto s = asTime (c[ids::start]); s >= end)
                    c.setProperty (ids::start, s - (end - start), um());

            if (xfadeLength > 0)
                crossfadeAtJoin (track, start, xfadeLength, curve);
        }
    }

    if (ripple && trackUids.isEmpty())
    {
        for (auto m : session.getMarkersTree())
        {
            auto d = MarkerData::fromTree (m);
            if (d.start >= end)
            {
                m.setProperty (ids::start, d.start - (end - start), um());
                m.setProperty (ids::end, d.end - (end - start), um());
            }
        }
    }

    return true;
}

void EditOps::setClipGain (Uid uid, float gainDb)
{
    if (auto c = session.findClip (uid); c.isValid())
    {
        beginTransaction ("Clip Gain");
        c.setProperty (ids::gainDb, juce::jlimit (-144.0f, 24.0f, gainDb), um());
    }
}

void EditOps::setClipMuted (Uid uid, bool muted)
{
    if (auto c = session.findClip (uid); c.isValid())
    {
        beginTransaction (muted ? "Mute Clip" : "Unmute Clip");
        c.setProperty (ids::muted, muted, um());
    }
}

void EditOps::setClipName (Uid uid, const juce::String& name)
{
    if (auto c = session.findClip (uid); c.isValid())
    {
        beginTransaction ("Rename Clip");
        c.setProperty (ids::name, name, um());
    }
}

void EditOps::setClipFade (Uid uid, Edge edge, SampleTime length, FadeCurve curve)
{
    auto c = session.findClip (uid);
    if (! c.isValid())
        return;

    auto d = ClipData::fromTree (c);
    beginTransaction (edge == Edge::in ? "Fade In" : "Fade Out");

    if (edge == Edge::in)
    {
        d.fadeIn = juce::jlimit<SampleTime> (0, d.length - d.fadeOut, length);
        d.fadeInCurve = curve;
    }
    else
    {
        d.fadeOut = juce::jlimit<SampleTime> (0, d.length - d.fadeIn, length);
        d.fadeOutCurve = curve;
    }

    writeClip (c, d);
}

void EditOps::bringToFront (Uid uid)
{
    auto c = session.findClip (uid);
    if (! c.isValid())
        return;

    auto track = c.getParent();
    const auto index = track.indexOf (c);
    if (index == track.getNumChildren() - 1)
        return;

    beginTransaction ("Bring Clip to Front");
    track.moveChild (index, track.getNumChildren() - 1, um());
}

bool EditOps::crossfade (Uid uidA, Uid uidB, SampleTime length, FadeCurve curve)
{
    auto treeA = session.findClip (uidA);
    auto treeB = session.findClip (uidB);

    if (! treeA.isValid() || ! treeB.isValid() || treeA == treeB || treeA.getParent() != treeB.getParent())
        return false;

    auto a = ClipData::fromTree (treeA);
    auto b = ClipData::fromTree (treeB);
    if (a.lane != b.lane)
        return false;

    // x starts first, y second.
    auto& xTree = a.start <= b.start ? treeA : treeB;
    auto& yTree = a.start <= b.start ? treeB : treeA;
    auto x = ClipData::fromTree (xTree);
    auto y = ClipData::fromTree (yTree);
    auto track = xTree.getParent();

    if (y.start < x.end())
    {
        // Overlapping: the top clip's fade over the overlap is the crossfade.
        const auto overlap = juce::jmin (x.end(), y.end()) - y.start;
        const auto len = length > 0 ? juce::jmin (length, overlap) : overlap;
        const bool yOnTop = track.indexOf (yTree) > track.indexOf (xTree);

        beginTransaction ("Crossfade");

        if (yOnTop)
        {
            y.fadeIn = juce::jmin (len, y.length - y.fadeOut);
            y.fadeInCurve = curve;
            writeClip (yTree, y);
        }
        else
        {
            // x is on top and covers y's start: x fades out over the end of the overlap.
            x.fadeOut = juce::jmin (len, x.length - x.fadeIn);
            x.fadeOutCurve = curve;
            writeClip (xTree, x);
        }
        return true;
    }

    if (y.start != x.end() || length <= 0)
        return false; // gap between clips

    // Butting: extend both into their source handles around the join.
    const auto join = x.end();
    const auto xTail = sourceLength (x.source) - (x.offset + x.length);
    const auto yHead = y.offset;
    const auto h = juce::jmin (length / 2, xTail, yHead, y.start);
    if (h <= 0)
        return false;

    beginTransaction ("Crossfade");

    x.length += h;
    x.fadeOut = 0;
    writeClip (xTree, x);

    y.start = join - h;
    y.offset -= h;
    y.length += h;
    y.fadeIn = juce::jmin (2 * h, y.length - y.fadeOut);
    y.fadeInCurve = curve;
    writeClip (yTree, y);

    if (track.indexOf (yTree) < track.indexOf (xTree))
        track.moveChild (track.indexOf (yTree), track.getNumChildren() - 1, um());

    return true;
}

bool EditOps::crossfadeAtJoin (juce::ValueTree& track, SampleTime t, SampleTime length, FadeCurve curve)
{
    Uid left = 0, right = 0;
    for (auto c : clipsOnLane (track, compLane))
    {
        const auto d = ClipData::fromTree (c);
        if (d.end() == t)   left = d.uid;
        if (d.start == t)   right = d.uid;
    }

    return left != 0 && right != 0 && crossfade (left, right, length, curve);
}

//==============================================================================
Uid EditOps::overlayOnComp (juce::ValueTree& track, const ClipData& takeClip, SampleTime timelineStart, SampleTime timelineEnd,
                            SampleTime destStart, SampleTime xfadeLength, FadeCurve curve, bool withHandles)
{
    // Portion of the take clip to use, in the take's timeline coordinates.
    const auto a = juce::jmax (timelineStart, takeClip.start);
    const auto b = juce::jmin (timelineEnd, takeClip.end());
    if (b <= a)
        return 0;

    const auto shift = destStart - timelineStart; // take timeline -> destination timeline
    const auto srcLen = sourceLength (takeClip.source);
    const auto srcA = takeClip.offset + (a - takeClip.start);
    const auto srcB = srcA + (b - a);

    // How far existing comp material runs on each side of a point, so handles never fade into silence.
    auto compRunsBefore = [&] (SampleTime t)
    {
        SampleTime best = 0;
        for (auto c : clipsOnLane (track, compLane))
            if (const auto cd = ClipData::fromTree (c); cd.start < t && cd.end() >= t)
                best = juce::jmax (best, t - cd.start);
        return best;
    };
    auto compRunsAfter = [&] (SampleTime t)
    {
        SampleTime best = 0;
        for (auto c : clipsOnLane (track, compLane))
            if (const auto cd = ClipData::fromTree (c); cd.start <= t && cd.end() > t)
                best = juce::jmax (best, cd.end() - t);
        return best;
    };

    ClipData d;
    d.source = takeClip.source;
    d.lane = compLane;
    d.take = takeClip.take;
    d.name = takeClip.name;
    d.gainDb = takeClip.gainDb;
    d.start = a + shift;
    d.offset = srcA;
    d.length = b - a;

    if (withHandles && xfadeLength > 0)
    {
        const auto half = xfadeLength / 2;
        const auto h1 = juce::jmin (half, srcA, d.start, compRunsBefore (d.start));
        const auto h2 = juce::jmin (half, srcLen - srcB, compRunsAfter (d.start + d.length));

        d.start -= h1;
        d.offset -= h1;
        d.length += h1 + h2;
        d.fadeIn = 2 * h1;
        d.fadeOut = 2 * h2;
        d.fadeInCurve = d.fadeOutCurve = curve;
    }

    d.uid = session.allocateUid();
    juce::ValueTree clip (ids::CLIP);
    writeClip (clip, d);
    track.appendChild (clip, um());
    return d.uid;
}

void EditOps::removeHiddenCompClips (juce::ValueTree& track, const ClipData& top)
{
    const auto visibleFrom = top.start + top.fadeIn;
    const auto visibleTo = top.end() - top.fadeOut;

    for (auto c : clipsOnLane (track, compLane))
    {
        const auto d = ClipData::fromTree (c);
        if (d.uid != top.uid && d.start >= visibleFrom && d.end() <= visibleTo)
            track.removeChild (c, um());
    }
}

juce::Array<Uid> EditOps::promoteTake (int take, SampleTime start, SampleTime end, SampleTime xfadeLength,
                                       const juce::Array<Uid>& trackUids, FadeCurve curve)
{
    juce::Array<Uid> created;
    if (take <= 0 || end <= start)
        return created;

    beginTransaction ("Comp Take " + juce::String (take));
    Nesting nesting (*this);

    for (auto track : tracksOrAll (trackUids))
    {
        // Collect first: overlaying adds and removes children of the track.
        std::vector<ClipData> takeClips;
        for (auto c : track)
            if (c.hasType (ids::CLIP))
                if (auto d = ClipData::fromTree (c); d.lane >= 1 && d.take == take)
                    takeClips.push_back (d);

        for (const auto& takeClip : takeClips)
        {
            if (auto uid = overlayOnComp (track, takeClip, start, end, start, xfadeLength, curve, true); uid != 0)
            {
                removeHiddenCompClips (track, ClipData::fromTree (session.findClip (uid)));
                created.add (uid);
            }
        }
    }

    return created;
}

juce::Array<Uid> EditOps::fillCompGaps (Uid trackUid, const ClipData& takeClip, SampleTime xfadeLength, FadeCurve curve)
{
    juce::Array<Uid> created;
    auto track = session.findTrack (trackUid);
    if (! track.isValid() || takeClip.lane < 1 || takeClip.length <= 0)
        return created;

    // The parts of the take's range that no comp clip covers.
    std::vector<std::pair<SampleTime, SampleTime>> covered;
    for (auto c : clipsOnLane (track, compLane))
        if (const auto d = ClipData::fromTree (c); d.start < takeClip.end() && d.end() > takeClip.start)
            covered.emplace_back (d.start, d.end());
    std::sort (covered.begin(), covered.end());

    std::vector<std::pair<SampleTime, SampleTime>> gaps;
    auto cursor = takeClip.start;
    for (const auto& [a, b] : covered)
    {
        if (a > cursor)
            gaps.emplace_back (cursor, a);
        cursor = juce::jmax (cursor, b);
    }
    if (cursor < takeClip.end())
        gaps.emplace_back (cursor, takeClip.end());

    if (gaps.empty())
        return created;

    beginTransaction ("Comp Take " + juce::String (takeClip.take));
    Nesting nesting (*this);

    for (const auto& [a, b] : gaps)
        if (auto uid = overlayOnComp (track, takeClip, a, b, a, xfadeLength, curve, true); uid != 0)
            created.add (uid);

    return created;
}

void EditOps::setSourcePitch (Uid source, bool enabled, const juce::String& editsJson, const juce::String& undoName)
{
    auto src = session.findSource (source);
    if (! src.isValid())
        return;

    beginTransaction (undoName);
    auto pitch = src.getChildWithName (ids::PITCH);
    if (! pitch.isValid())
    {
        // The node itself isn't undoable: it also holds the analysis and render caches.
        pitch = juce::ValueTree (ids::PITCH);
        src.appendChild (pitch, nullptr);
    }
    pitch.setProperty (ids::enabled, enabled, um());
    pitch.setProperty (ids::edits, editsJson, um());
}

void EditOps::setSourceRepair (Uid source, const juce::String& editsJson, const juce::String& ignoredJson, const juce::String& undoName)
{
    auto src = session.findSource (source);
    if (! src.isValid())
        return;

    beginTransaction (undoName);
    auto repair = src.getChildWithName (ids::REPAIR);
    if (! repair.isValid())
    {
        // The node itself isn't undoable: it also holds the analysis and render caches.
        repair = juce::ValueTree (ids::REPAIR);
        src.appendChild (repair, nullptr);
    }
    if (repair[ids::edits].toString() != editsJson)
        repair.setProperty (ids::edits, editsJson, um());
    if (repair[ids::ignored].toString() != ignoredJson)
        repair.setProperty (ids::ignored, ignoredJson, um());
}

void EditOps::setSourceDestPoints (const SourceDestPoints& p)
{
    auto sd = session.getSourceDestTree();
    beginTransaction ("Edit Points");
    sd.setProperty (ids::sourceTake, p.sourceTake, um());
    sd.setProperty (ids::sourceIn, p.sourceIn, um());
    sd.setProperty (ids::sourceOut, p.sourceOut, um());
    sd.setProperty (ids::destIn, p.destIn, um());
    sd.setProperty (ids::destOut, p.destOut, um());
}

juce::Array<Uid> EditOps::sourceDestEdit (SourceDestMode mode, SampleTime xfadeLength,
                                          const juce::Array<Uid>& trackUids, FadeCurve curve)
{
    juce::Array<Uid> created;
    const auto p = session.getSourceDestPoints();

    if (! p.hasSource() || ! p.hasDestIn() || (mode == SourceDestMode::replace && ! p.hasDestRange()))
        return created;

    const auto srcLen = p.sourceOut - p.sourceIn;
    const auto dstLen = mode == SourceDestMode::replace ? p.destOut - p.destIn : 0;

    beginTransaction (mode == SourceDestMode::overwrite ? "Overwrite Edit"
                    : mode == SourceDestMode::insert    ? "Insert Edit"
                                                        : "Replace Edit");
    Nesting nesting (*this);

    for (auto track : tracksOrAll (trackUids))
    {
        // Find the take's clips on this track; tracks without the take are left alone.
        juce::Array<ClipData> takeClips;
        for (auto c : track)
            if (c.hasType (ids::CLIP))
                if (auto d = ClipData::fromTree (c); d.lane >= 1 && d.take == p.sourceTake)
                    takeClips.add (d);

        if (takeClips.isEmpty())
            continue;

        const juce::Array<Uid> just { static_cast<Uid> (static_cast<juce::int64> (track[ids::uid])) };

        if (mode == SourceDestMode::overwrite)
        {
            for (auto& tc : takeClips)
                if (auto uid = overlayOnComp (track, tc, p.sourceIn, p.sourceOut, p.destIn, xfadeLength, curve, true); uid != 0)
                {
                    removeHiddenCompClips (track, ClipData::fromTree (session.findClip (uid)));
                    created.add (uid);
                }
            continue;
        }

        if (mode == SourceDestMode::replace)
        {
            splitAt (p.destIn, just, compLane);
            splitAt (p.destOut, just, compLane);
            for (auto c : clipsOnLane (track, compLane))
                if (auto d = ClipData::fromTree (c); d.start >= p.destIn && d.end() <= p.destOut)
                    track.removeChild (c, um());
        }

        // Open (or resize) the gap at destIn so the source fits exactly.
        rippleCompLane (track, mode == SourceDestMode::replace ? p.destOut : p.destIn, srcLen - dstLen);

        for (auto& tc : takeClips)
            if (auto uid = overlayOnComp (track, tc, p.sourceIn, p.sourceOut, p.destIn, 0, curve, false); uid != 0)
                created.add (uid);

        if (xfadeLength > 0)
        {
            crossfadeAtJoin (track, p.destIn, xfadeLength, curve);
            crossfadeAtJoin (track, p.destIn + srcLen, xfadeLength, curve);
        }
    }

    if (mode != SourceDestMode::overwrite && trackUids.isEmpty())
    {
        // Markers after the edit point move with the material.
        const auto from = mode == SourceDestMode::replace ? p.destOut : p.destIn;
        const auto delta = srcLen - dstLen;
        for (auto m : session.getMarkersTree())
            if (auto d = MarkerData::fromTree (m); d.start >= from)
            {
                m.setProperty (ids::start, d.start + delta, um());
                m.setProperty (ids::end, d.end + delta, um());
            }
    }

    return created;
}

//==============================================================================
Uid EditOps::addMarker (MarkerKind kind, const juce::String& name, SampleTime start, SampleTime end)
{
    beginTransaction ("Add Marker");

    const auto uid = session.allocateUid();
    juce::ValueTree m (ids::MARKER);
    m.setProperty (ids::uid, uid, nullptr);
    m.setProperty (ids::kind, static_cast<int> (kind), nullptr);
    m.setProperty (ids::name, name, nullptr);
    m.setProperty (ids::start, juce::jmax<SampleTime> (0, start), nullptr);
    m.setProperty (ids::end, juce::jmax (start, end), nullptr);
    session.getMarkersTree().appendChild (m, um());
    return uid;
}

void EditOps::updateMarker (const MarkerData& d)
{
    if (auto m = session.findMarker (d.uid); m.isValid())
    {
        beginTransaction ("Edit Marker");
        m.setProperty (ids::kind, static_cast<int> (d.kind), um());
        m.setProperty (ids::name, d.name, um());
        m.setProperty (ids::start, juce::jmax<SampleTime> (0, d.start), um());
        m.setProperty (ids::end, juce::jmax (d.start, d.end), um());
    }
}

void EditOps::removeMarker (Uid uid)
{
    if (auto m = session.findMarker (uid); m.isValid())
    {
        beginTransaction ("Delete Marker");
        session.getMarkersTree().removeChild (m, um());
    }
}

} // namespace fermata
