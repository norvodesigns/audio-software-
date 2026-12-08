#include "Session.h"

namespace fermata
{

namespace
{
    juce::int64 asInt64 (const juce::var& v, juce::int64 fallback = 0)
    {
        if (v.isVoid())
            return fallback;
        return static_cast<juce::int64> (v);
    }

    juce::ValueTree findChildWithUid (const juce::ValueTree& parent, Uid uid)
    {
        for (auto child : parent)
            if (asInt64 (child[ids::uid]) == uid)
                return child;
        return {};
    }

    /** Leaves out what the services cache in the session (analysis files, renders): finding or
        rebuilding them is not a change the user made. */
    void removeCaches (juce::ValueTree& state)
    {
        auto sources = state.getChildWithName (ids::SOURCES);
        for (int i = sources.getNumChildren(); --i >= 0;)
        {
            auto src = sources.getChild (i);
            if (src.hasProperty (ids::renderOf))
            {
                sources.removeChild (i, nullptr);
                continue;
            }
            for (const auto& node : { ids::PITCH, ids::REPAIR })
            {
                auto n = src.getChildWithName (node);
                if (! n.isValid())
                    continue;
                for (const auto& p : { ids::analysisFile, ids::analysisVersion, ids::renderedSource, ids::renderedEditsHash })
                    n.removeProperty (p, nullptr);
                if (n.getNumProperties() == 0 && n.getNumChildren() == 0)
                    src.removeChild (n, nullptr);
            }
        }
    }

    juce::String hashOfContent (const juce::ValueTree& state)
    {
        auto copy = state.createCopy();
        copy.removeChild (copy.getChildWithName (ids::UI_STATE), nullptr);
        copy.removeProperty (ids::nextUid, nullptr); // allocation alone isn't a user-visible change
        copy.removeProperty (ids::compareOriginal, nullptr); // transient A/B switch
        removeCaches (copy);
        return juce::String (copy.toXmlString().hashCode64());
    }

    juce::String hashOfAll (const juce::ValueTree& state)
    {
        auto copy = state.createCopy();
        copy.removeProperty (ids::compareOriginal, nullptr);
        return juce::String (copy.toXmlString().hashCode64());
    }
}

//==============================================================================
SourceData SourceData::fromTree (const juce::ValueTree& t)
{
    SourceData d;
    d.uid = asInt64 (t[ids::uid]);
    d.file = t[ids::file].toString();
    d.numChannels = static_cast<int> (t[ids::numChannels]);
    d.length = asInt64 (t[ids::length]);
    d.sampleRate = static_cast<double> (t[ids::sampleRate]);
    d.origin = t[ids::origin].toString();
    d.take = static_cast<int> (t[ids::take]);
    d.name = t[ids::name].toString();
    return d;
}

ClipData ClipData::fromTree (const juce::ValueTree& t)
{
    ClipData d;
    d.uid = asInt64 (t[ids::uid]);
    d.source = asInt64 (t[ids::source]);
    d.lane = static_cast<int> (t[ids::lane]);
    d.start = asInt64 (t[ids::start]);
    d.offset = asInt64 (t[ids::offset]);
    d.length = asInt64 (t[ids::length]);
    d.gainDb = static_cast<float> (t.getProperty (ids::gainDb, 0.0));
    d.fadeIn = asInt64 (t[ids::fadeIn]);
    d.fadeInCurve = fadeCurveFromInt (static_cast<int> (t.getProperty (ids::fadeInCurve, 1)));
    d.fadeOut = asInt64 (t[ids::fadeOut]);
    d.fadeOutCurve = fadeCurveFromInt (static_cast<int> (t.getProperty (ids::fadeOutCurve, 1)));
    d.take = static_cast<int> (t[ids::take]);
    d.muted = static_cast<bool> (t[ids::muted]);
    d.name = t[ids::name].toString();
    return d;
}

TrackData TrackData::fromTree (const juce::ValueTree& t)
{
    TrackData d;
    d.uid = asInt64 (t[ids::uid]);
    d.name = t[ids::name].toString();
    d.colour = juce::Colour::fromString (t.getProperty (ids::colour, "ff8a8a8a").toString());
    d.numChannels = juce::jlimit (1, 2, static_cast<int> (t.getProperty (ids::numChannels, 2)));
    d.input = juce::jmax (0, static_cast<int> (t[ids::input]));
    d.gainDb = static_cast<float> (t.getProperty (ids::gainDb, 0.0));
    d.pan = juce::jlimit (-1.0f, 1.0f, static_cast<float> (t.getProperty (ids::pan, 0.0)));
    d.mute = static_cast<bool> (t[ids::mute]);
    d.solo = static_cast<bool> (t[ids::solo]);
    d.armed = static_cast<bool> (t[ids::armed]);
    d.monitor = static_cast<MonitorMode> (juce::jlimit (0, 2, static_cast<int> (t[ids::monitor])));
    d.auditionLane = static_cast<int> (t.getProperty (ids::auditionLane, -1));
    return d;
}

MarkerData MarkerData::fromTree (const juce::ValueTree& t)
{
    MarkerData d;
    d.uid = asInt64 (t[ids::uid]);
    d.kind = static_cast<MarkerKind> (juce::jlimit (0, 2, static_cast<int> (t[ids::kind])));
    d.name = t[ids::name].toString();
    d.start = asInt64 (t[ids::start]);
    d.end = juce::jmax (d.start, asInt64 (t[ids::end], d.start));
    return d;
}

SourceDestPoints SourceDestPoints::fromTree (const juce::ValueTree& t)
{
    SourceDestPoints p;
    p.sourceTake = static_cast<int> (t[ids::sourceTake]);
    p.sourceIn = asInt64 (t[ids::sourceIn], -1);
    p.sourceOut = asInt64 (t[ids::sourceOut], -1);
    p.destIn = asInt64 (t[ids::destIn], -1);
    p.destOut = asInt64 (t[ids::destOut], -1);
    return p;
}

//==============================================================================
Session::Session (double sampleRate)
    : state (ids::SESSION)
{
    state.setProperty (ids::formatVersion, currentFormatVersion, nullptr);
    state.setProperty (ids::sampleRate, sampleRate, nullptr);
    state.setProperty (ids::nextUid, 1, nullptr);
    state.setProperty (ids::nextTake, 1, nullptr);
    state.setProperty (ids::recordBitDepth, 24, nullptr);
    state.setProperty (ids::masterGainDb, 0.0, nullptr);
    state.appendChild (juce::ValueTree (ids::SOURCES), nullptr);
    state.appendChild (juce::ValueTree (ids::TRACKS), nullptr);
    state.appendChild (juce::ValueTree (ids::MARKERS), nullptr);

    juce::ValueTree sd (ids::SOURCE_DEST);
    sd.setProperty (ids::sourceTake, 0, nullptr);
    sd.setProperty (ids::sourceIn, -1, nullptr);
    sd.setProperty (ids::sourceOut, -1, nullptr);
    sd.setProperty (ids::destIn, -1, nullptr);
    sd.setProperty (ids::destOut, -1, nullptr);
    state.appendChild (sd, nullptr);

    markSaved();
}

std::unique_ptr<Session> Session::load (const juce::File& file, juce::String& error)
{
    auto xml = juce::XmlDocument::parse (file);

    if (xml == nullptr || ! xml->hasTagName (ids::SESSION.toString()))
    {
        error = "Not a Fermata session: " + file.getFullPathName();
        return nullptr;
    }

    auto tree = juce::ValueTree::fromXml (*xml);
    const int version = static_cast<int> (tree[ids::formatVersion]);

    if (version > currentFormatVersion)
    {
        error = "This session was saved by a newer version of the app (format " + juce::String (version) + ").";
        return nullptr;
    }

    auto session = std::make_unique<Session> (static_cast<double> (tree.getProperty (ids::sampleRate, 96000.0)));

    // Ensure required children exist, so older or hand-edited files still load.
    for (auto& required : { ids::SOURCES, ids::TRACKS, ids::MARKERS, ids::SOURCE_DEST })
        if (! tree.getChildWithName (required).isValid())
            tree.appendChild (session->state.getChildWithName (required).createCopy(), nullptr);

    session->state = tree;
    session->sessionFile = file;
    session->markSaved();
    return session;
}

juce::Result Session::save()
{
    if (sessionFile == juce::File())
        return juce::Result::fail ("The session has no file yet; use Save As.");

    return saveAs (sessionFile);
}

juce::Result Session::saveAs (const juce::File& newFile)
{
    auto xml = state.createXml();
    if (xml == nullptr)
        return juce::Result::fail ("Could not serialise the session.");
    xml->removeAttribute (ids::compareOriginal.toString()); // transient A/B switch

    if (auto r = newFile.getParentDirectory().createDirectory(); r.failed())
        return r;

    juce::TemporaryFile temp (newFile);

    if (! xml->writeTo (temp.getFile()))
        return juce::Result::fail ("Could not write " + temp.getFile().getFullPathName());

    if (! temp.overwriteTargetFileWithTemporary())
        return juce::Result::fail ("Could not replace " + newFile.getFullPathName());

    sessionFile = newFile;
    markSaved();
    return juce::Result::ok();
}

juce::File Session::resolvePath (const juce::String& relativePath) const
{
    if (juce::File::isAbsolutePath (relativePath))
        return juce::File (relativePath);

    return getProjectFolder().getChildFile (relativePath.replaceCharacter ('\\', '/'));
}

juce::String Session::makeRelativePath (const juce::File& file) const
{
    if (sessionFile == juce::File() || ! file.isAChildOf (getProjectFolder()))
        return file.getFullPathName();

    return file.getRelativePathFrom (getProjectFolder()).replaceCharacter ('\\', '/');
}

bool Session::hasUnsavedChanges() const
{
    return hashOfContent (state) != savedXmlHash;
}

juce::Result Session::saveIfOnlyCachesChanged()
{
    if (sessionFile == juce::File() || hasUnsavedChanges() || hashOfAll (state) == savedAllHash)
        return juce::Result::ok();
    return save();
}

void Session::markSaved()
{
    savedXmlHash = hashOfContent (state);
    savedAllHash = hashOfAll (state);
}

double Session::getSampleRate() const
{
    return static_cast<double> (state.getProperty (ids::sampleRate, 96000.0));
}

//==============================================================================
juce::ValueTree Session::findTrack (Uid uid) const   { return findChildWithUid (getTracksTree(), uid); }
juce::ValueTree Session::findSource (Uid uid) const  { return findChildWithUid (getSourcesTree(), uid); }
juce::ValueTree Session::findMarker (Uid uid) const  { return findChildWithUid (getMarkersTree(), uid); }

juce::ValueTree Session::findClip (Uid uid) const
{
    for (auto track : getTracksTree())
        if (auto clip = findChildWithUid (track, uid); clip.isValid())
            return clip;
    return {};
}

std::vector<TrackData> Session::getTracks() const
{
    std::vector<TrackData> result;
    for (auto t : getTracksTree())
        result.push_back (TrackData::fromTree (t));
    return result;
}

std::vector<ClipData> Session::getClips (Uid trackUid, std::optional<int> lane) const
{
    std::vector<ClipData> result;
    for (auto c : findTrack (trackUid))
    {
        if (! c.hasType (ids::CLIP))
            continue;
        auto d = ClipData::fromTree (c);
        if (! lane.has_value() || d.lane == *lane)
            result.push_back (d);
    }
    return result;
}

std::vector<SourceData> Session::getSources() const
{
    std::vector<SourceData> result;
    for (auto s : getSourcesTree())
        result.push_back (SourceData::fromTree (s));
    return result;
}

std::vector<MarkerData> Session::getMarkers() const
{
    std::vector<MarkerData> result;
    for (auto m : getMarkersTree())
        result.push_back (MarkerData::fromTree (m));
    std::sort (result.begin(), result.end(), [] (auto& a, auto& b) { return a.start < b.start; });
    return result;
}

SourceDestPoints Session::getSourceDestPoints() const
{
    return SourceDestPoints::fromTree (getSourceDestTree());
}

SampleTime Session::getContentEnd() const
{
    SampleTime end = 0;
    for (auto track : getTracksTree())
        for (auto c : track)
            if (c.hasType (ids::CLIP))
                end = juce::jmax (end, asInt64 (c[ids::start]) + asInt64 (c[ids::length]));
    return end;
}

int Session::getLastTakeNumber() const
{
    return juce::jmax (0, static_cast<int> (state[ids::nextTake]) - 1);
}

Uid Session::allocateUid()
{
    auto next = asInt64 (state[ids::nextUid], 1);

    // Guard against hand-edited files whose counter is behind existing uids.
    std::function<void (const juce::ValueTree&)> scan = [&] (const juce::ValueTree& t)
    {
        next = juce::jmax (next, asInt64 (t[ids::uid]) + 1);
        for (auto c : t)
            scan (c);
    };
    if (next == 1)
        scan (state);

    state.setProperty (ids::nextUid, next + 1, nullptr);
    return next;
}

int Session::allocateTakeNumber()
{
    auto next = juce::jmax (1, static_cast<int> (state[ids::nextTake]));
    state.setProperty (ids::nextTake, next + 1, nullptr);
    return next;
}

//==============================================================================
PitchState PitchState::fromTree (const juce::ValueTree& t)
{
    PitchState p;
    if (! t.isValid())
        return p;
    p.enabled = static_cast<bool> (t.getProperty (ids::enabled, false));
    p.edits = t[ids::edits].toString();
    p.analysisFile = t[ids::analysisFile].toString();
    p.analysisVersion = static_cast<int> (t.getProperty (ids::analysisVersion, 1));
    p.renderedSource = static_cast<juce::int64> (t.getProperty (ids::renderedSource, 0));
    p.renderedEditsHash = t[ids::renderedEditsHash].toString();
    return p;
}

PitchState Session::getPitchState (Uid source) const
{
    const auto src = findSource (source);
    auto p = PitchState::fromTree (src.getChildWithName (ids::PITCH));
    if (! isComparingOriginal())
        if (const auto r = RepairState::fromTree (src.getChildWithName (ids::REPAIR)); r.hasEdits())
            p.inputKey = RepairState::hashEdits (r.edits);
    return p;
}

RepairState RepairState::fromTree (const juce::ValueTree& t)
{
    RepairState r;
    if (! t.isValid())
        return r;
    r.edits = t[ids::edits].toString();
    r.ignored = t[ids::ignored].toString();
    r.analysisFile = t[ids::analysisFile].toString();
    r.analysisVersion = static_cast<int> (t.getProperty (ids::analysisVersion, 1));
    r.renderedSource = static_cast<juce::int64> (t.getProperty (ids::renderedSource, 0));
    r.renderedEditsHash = t[ids::renderedEditsHash].toString();
    return r;
}

RepairState Session::getRepairState (Uid source) const
{
    return RepairState::fromTree (findSource (source).getChildWithName (ids::REPAIR));
}

void Session::setComparingOriginal (bool compare)
{
    if (compare)
        state.setProperty (ids::compareOriginal, true, nullptr);
    else
        state.removeProperty (ids::compareOriginal, nullptr);
}

bool Session::isComparingOriginal() const
{
    return static_cast<bool> (state.getProperty (ids::compareOriginal, false));
}

} // namespace fermata
