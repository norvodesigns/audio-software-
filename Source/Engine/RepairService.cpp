#include "RepairService.h"
#include "MonoDecode.h"

#include <set>

#include <juce_audio_formats/juce_audio_formats.h>

namespace fermata
{

namespace
{
    const juce::String cancelledMessage { "Cancelled" };
    const juce::String renderKindRepair { "repair" };

   #if FERMATA_HAS_REPAIRCORE
    constexpr int analysisFormat = repaircore::Analysis::kFormatVersion;
   #else
    constexpr int analysisFormat = 1;
   #endif

    /** True when playback already reflects the current repairs (or there are none). */
    bool upToDate (const RepairState& r, SourceManager& sources)
    {
        if (! r.hasEdits())
            return true;
        if (r.renderedEditsHash != RepairState::hashEdits (r.edits))
            return false;
        // renderedSource 0 with a matching hash: the repairs change nothing audible.
        return r.renderedSource == 0 || sources.getReader (r.renderedSource) != nullptr;
    }

    bool cacheIsCurrent (const RepairState& r)
    {
        return r.analysisFile.isNotEmpty() && r.analysisVersion >= analysisFormat;
    }

    /** "4:12.6" */
    juce::String formatTime (SampleTime t, double rate)
    {
        const auto tenths = static_cast<juce::int64> (std::floor (static_cast<double> (juce::jmax<SampleTime> (0, t)) / rate * 10.0));
        return juce::String (tenths / 600) + ":" + juce::String ((tenths / 10) % 60).paddedLeft ('0', 2) + "." + juce::String (tenths % 10);
    }

    /** The clips of the comp (lane 0) of `tracks` (empty = all), in track order then time. */
    struct CompClip
    {
        Uid track = 0;
        ClipData clip;

        SampleTime toTimeline (SampleTime sourcePos) const noexcept { return clip.start + (sourcePos - clip.offset); }
        SampleTime toSource (SampleTime timelinePos) const noexcept { return clip.offset + (timelinePos - clip.start); }
        SampleTime sourceEnd() const noexcept { return clip.offset + clip.length; }
    };

    /** What is heard of the comp of `tracks` (empty = all): the parts of the unmuted lane-0 clips
        that no clip above them hides, as the mixer plays them (later clips lie on top; a clip
        hides those below it except under its fades, where a crossfade counts for both). Each
        part is a clip trimmed to it. */
    std::vector<CompClip> compClips (const Session& session, const juce::Array<Uid>& tracks)
    {
        std::vector<CompClip> out;
        for (const auto& t : session.getTracks())
        {
            if (! tracks.isEmpty() && ! tracks.contains (t.uid))
                continue;
            const auto clips = session.getClips (t.uid, compLane);
            for (size_t i = 0; i < clips.size(); ++i)
            {
                const auto& c = clips[i];
                if (c.source == 0 || c.length <= 0 || c.muted)
                    continue;

                std::vector<std::pair<SampleTime, SampleTime>> parts { { c.start, c.end() } };
                for (size_t j = i + 1; j < clips.size() && ! parts.empty(); ++j)
                {
                    const auto& above = clips[j];
                    if (above.source == 0 || above.length <= 0 || above.muted)
                        continue;
                    const auto hs = above.start + above.fadeIn, he = above.end() - above.fadeOut;
                    if (he <= hs)
                        continue;
                    std::vector<std::pair<SampleTime, SampleTime>> left;
                    for (const auto& [a, b] : parts)
                    {
                        if (he <= a || b <= hs) { left.emplace_back (a, b); continue; }
                        if (a < hs) left.emplace_back (a, hs);
                        if (he < b) left.emplace_back (he, b);
                    }
                    parts = std::move (left);
                }
                for (const auto& [a, b] : parts)
                {
                    auto part = c;
                    part.start = a;
                    part.offset = c.offset + (a - c.start);
                    part.length = b - a;
                    out.push_back ({ t.uid, part });
                }
            }
        }
        return out;
    }

    /** Every unmuted clip of `tracks` (empty = all) on any lane, heard or not: the takes that
        track-wide settings (noise reduction) apply to, so that they still hold when the comp
        changes or a take is auditioned. */
    std::vector<CompClip> allTakeClips (const Session& session, const juce::Array<Uid>& tracks)
    {
        std::vector<CompClip> out;
        for (const auto& t : session.getTracks())
        {
            if (! tracks.isEmpty() && ! tracks.contains (t.uid))
                continue;
            for (const auto& c : session.getClips (t.uid, std::nullopt))
                if (c.source != 0 && c.length > 0 && ! c.muted)
                    out.push_back ({ t.uid, c });
        }
        return out;
    }

    std::vector<Uid> uniqueSources (const std::vector<CompClip>& clips)
    {
        std::vector<Uid> out;
        for (const auto& c : clips)
            if (std::find (out.begin(), out.end(), c.clip.source) == out.end())
                out.push_back (c.clip.source);
        return out;
    }

    /** Ignored noises of a source: [[start, end], ...] in source samples. */
    std::vector<std::pair<SampleTime, SampleTime>> parseIgnored (const juce::String& json)
    {
        std::vector<std::pair<SampleTime, SampleTime>> out;
        const auto v = juce::JSON::parse (json);
        if (auto* a = v.getArray())
            for (const auto& item : *a)
                if (auto* pair = item.getArray(); pair != nullptr && pair->size() == 2)
                    out.emplace_back (static_cast<juce::int64> ((*pair)[0]), static_cast<juce::int64> ((*pair)[1]));
        return out;
    }

    juce::String ignoredToJson (const std::vector<std::pair<SampleTime, SampleTime>>& list)
    {
        if (list.empty())
            return {};
        juce::Array<juce::var> a;
        for (const auto& [s, e] : list)
            a.add (juce::Array<juce::var> { static_cast<juce::int64> (s), static_cast<juce::int64> (e) });
        return juce::JSON::toString (a, true);
    }

   #if FERMATA_HAS_REPAIRCORE
    constexpr int chunk = 1 << 16;

    RepairService::NoiseKind toKind (repaircore::EventKind k)
    {
        switch (k)
        {
            case repaircore::EventKind::click:    return RepairService::NoiseKind::click;
            case repaircore::EventKind::pageTurn: return RepairService::NoiseKind::pageTurn;
            case repaircore::EventKind::creak:    return RepairService::NoiseKind::creak;
            case repaircore::EventKind::breath:   return RepairService::NoiseKind::breath;
            case repaircore::EventKind::cough:    return RepairService::NoiseKind::cough;
            case repaircore::EventKind::rumble:   return RepairService::NoiseKind::rumble;
            case repaircore::EventKind::other:    break;
        }
        return RepairService::NoiseKind::other;
    }

    repaircore::EventKind fromKind (RepairService::NoiseKind k)
    {
        switch (k)
        {
            case RepairService::NoiseKind::click:    return repaircore::EventKind::click;
            case RepairService::NoiseKind::pageTurn: return repaircore::EventKind::pageTurn;
            case RepairService::NoiseKind::creak:    return repaircore::EventKind::creak;
            case RepairService::NoiseKind::breath:   return repaircore::EventKind::breath;
            case RepairService::NoiseKind::cough:    return repaircore::EventKind::cough;
            case RepairService::NoiseKind::rumble:   return repaircore::EventKind::rumble;
            case RepairService::NoiseKind::other:    break;
        }
        return repaircore::EventKind::other;
    }

    //==============================================================================
    // JSON for the session (edits) and the analysis cache.
    juce::var profileToVar (const repaircore::NoiseProfile& p)
    {
        juce::Array<juce::var> hz, db;
        for (auto f : p.frequencyHz) hz.add (f);
        for (auto l : p.levelDb) db.add (l);
        auto* o = new juce::DynamicObject();
        o->setProperty ("hz", hz);
        o->setProperty ("db", db);
        return juce::var (o);
    }

    repaircore::NoiseProfile profileFromVar (const juce::var& v)
    {
        repaircore::NoiseProfile p;
        if (auto* hz = v["hz"].getArray())
            for (const auto& f : *hz) p.frequencyHz.push_back (static_cast<float> (static_cast<double> (f)));
        if (auto* db = v["db"].getArray())
            for (const auto& l : *db) p.levelDb.push_back (static_cast<float> (static_cast<double> (l)));
        if (p.frequencyHz.size() != p.levelDb.size())
            p = {};
        return p;
    }

    juce::String editToJson (const repaircore::RepairEdit& e)
    {
        if (e.heals.empty() && ! e.noise.enabled && e.noise.profile.empty())
            return {};

        juce::Array<juce::var> heals;
        for (const auto& h : e.heals)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("id", juce::String::fromUTF8 (h.id.c_str()));
            o->setProperty ("start", static_cast<juce::int64> (h.range.start));
            o->setProperty ("end", static_cast<juce::int64> (h.range.end));
            o->setProperty ("lowHz", h.lowHz);
            o->setProperty ("highHz", h.highHz);
            o->setProperty ("mode", h.mode == repaircore::HealMode::reduce ? "reduce" : "heal");
            o->setProperty ("strength", h.strength);
            o->setProperty ("keepRoomTone", h.keepRoomTone);
            o->setProperty ("reduceDb", h.reduceDb);
            o->setProperty ("kind", repaircore::toString (h.kind));
            heals.add (juce::var (o));
        }

        auto* noise = new juce::DynamicObject();
        noise->setProperty ("enabled", e.noise.enabled);
        noise->setProperty ("reduceDb", e.noise.reduceDb);
        noise->setProperty ("sensitivity", e.noise.sensitivity);
        if (! e.noise.profile.empty())
            noise->setProperty ("profile", profileToVar (e.noise.profile));

        auto* root = new juce::DynamicObject();
        root->setProperty ("version", 1);
        root->setProperty ("heals", heals);
        root->setProperty ("noise", juce::var (noise));
        return juce::JSON::toString (juce::var (root), true);
    }

    repaircore::RepairEdit editFromJson (const juce::String& json)
    {
        repaircore::RepairEdit e;
        if (json.isEmpty())
            return e;
        const auto v = juce::JSON::parse (json);
        if (auto* heals = v["heals"].getArray())
            for (const auto& o : *heals)
            {
                repaircore::HealRegion h;
                h.id = o["id"].toString().toStdString();
                h.range = { static_cast<juce::int64> (o["start"]), static_cast<juce::int64> (o["end"]) };
                h.lowHz = static_cast<float> (static_cast<double> (o["lowHz"]));
                h.highHz = static_cast<float> (static_cast<double> (o["highHz"]));
                h.mode = o["mode"].toString() == "reduce" ? repaircore::HealMode::reduce : repaircore::HealMode::heal;
                h.strength = static_cast<float> (static_cast<double> (o.getProperty ("strength", 1.0)));
                h.keepRoomTone = static_cast<bool> (o.getProperty ("keepRoomTone", true));
                h.reduceDb = static_cast<float> (static_cast<double> (o.getProperty ("reduceDb", 12.0)));
                h.kind = repaircore::eventKindFromString (o["kind"].toString().toStdString());
                if (h.range.end > h.range.start)
                    e.heals.push_back (h);
            }
        const auto n = v["noise"];
        e.noise.enabled = static_cast<bool> (n.getProperty ("enabled", false));
        e.noise.reduceDb = static_cast<float> (static_cast<double> (n.getProperty ("reduceDb", 12.0)));
        e.noise.sensitivity = static_cast<float> (static_cast<double> (n.getProperty ("sensitivity", 0.5)));
        e.noise.profile = profileFromVar (n["profile"]);
        return e;
    }

    juce::String analysisToJson (const repaircore::Analysis& a)
    {
        juce::Array<juce::var> events;
        for (const auto& ev : a.events)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("kind", repaircore::toString (ev.kind));
            o->setProperty ("start", static_cast<juce::int64> (ev.range.start));
            o->setProperty ("end", static_cast<juce::int64> (ev.range.end));
            o->setProperty ("lowHz", ev.lowHz);
            o->setProperty ("highHz", ev.highHz);
            o->setProperty ("confidence", ev.confidence);
            o->setProperty ("levelDb", ev.levelDb);
            events.add (juce::var (o));
        }
        auto* root = new juce::DynamicObject();
        root->setProperty ("format", "fermata.repair-analysis");
        root->setProperty ("version", repaircore::Analysis::kFormatVersion);
        root->setProperty ("sampleRate", a.sampleRate);
        root->setProperty ("numSamples", static_cast<juce::int64> (a.numSamples));
        root->setProperty ("roomTone", profileToVar (a.roomTone));
        root->setProperty ("events", events);
        return juce::JSON::toString (juce::var (root), true);
    }

    bool analysisFromJson (const juce::String& json, repaircore::Analysis& a)
    {
        const auto v = juce::JSON::parse (json);
        if (v["format"].toString() != "fermata.repair-analysis")
            return false;
        a.sampleRate = static_cast<double> (v["sampleRate"]);
        a.numSamples = static_cast<juce::int64> (v["numSamples"]);
        a.roomTone = profileFromVar (v["roomTone"]);
        a.events.clear();
        if (auto* events = v["events"].getArray())
            for (const auto& o : *events)
            {
                repaircore::DetectedEvent ev;
                ev.kind = repaircore::eventKindFromString (o["kind"].toString().toStdString());
                ev.range = { static_cast<juce::int64> (o["start"]), static_cast<juce::int64> (o["end"]) };
                ev.lowHz = static_cast<float> (static_cast<double> (o["lowHz"]));
                ev.highHz = static_cast<float> (static_cast<double> (o["highHz"]));
                ev.confidence = static_cast<float> (static_cast<double> (o["confidence"]));
                ev.levelDb = static_cast<float> (static_cast<double> (o["levelDb"]));
                a.events.push_back (ev);
            }
        return a.sampleRate > 0;
    }

    repaircore::HealRegion toRegion (const juce::String& id, SampleTime start, SampleTime end, float lowHz, float highHz,
                                     const RepairService::HealSettings& s, RepairService::NoiseKind kind)
    {
        repaircore::HealRegion h;
        h.id = id.toStdString();
        h.range = { start, end };
        h.lowHz = juce::jmax (0.0f, lowHz);
        h.highHz = juce::jmax (0.0f, highHz);
        h.mode = s.mode == RepairService::HealMode::reduce ? repaircore::HealMode::reduce : repaircore::HealMode::heal;
        h.strength = juce::jlimit (0.0f, 1.0f, s.strength);
        h.keepRoomTone = s.keepRoomTone;
        h.reduceDb = juce::jlimit (0.0f, 60.0f, s.reduceDb);
        h.kind = fromKind (kind);
        return h;
    }

    RepairService::HealSettings settingsOf (const repaircore::HealRegion& h)
    {
        RepairService::HealSettings s;
        s.mode = h.mode == repaircore::HealMode::reduce ? RepairService::HealMode::reduce : RepairService::HealMode::heal;
        s.strength = h.strength;
        s.keepRoomTone = h.keepRoomTone;
        s.reduceDb = h.reduceDb;
        return s;
    }
   #endif
}

//==============================================================================
RepairService::RepairService (SourceManager& s, JobQueue& j) : sources (s), jobs (j) {}

RepairService::~RepairService()
{
    setSession (nullptr, nullptr);
}

void RepairService::setSession (Session* newSession, EditOps* ops)
{
    if (session != nullptr)
        session->getState().removeListener (this);

    for (auto& [uid, e] : entries)
    {
        if (e.analyseJob != nullptr) e.analyseJob->cancel();
        if (e.renderJob != nullptr)  e.renderJob->cancel();
        for (auto& w : e.renderWaiters)
            if (w) w (juce::Result::fail ("The session was closed."));
    }

    entries.clear();
    stopTimer();
    ++generation;
    session = newSession;
    editOps = ops;

    if (session != nullptr)
    {
        session->getState().addListener (this);
        scheduleAllRenders(); // e.g. a project whose render cache was deleted
    }

    sendChangeMessage();
}

juce::String RepairService::kindName (NoiseKind kind, bool plural)
{
    juce::String s;
    switch (kind)
    {
        case NoiseKind::click:    s = "bow click"; break;
        case NoiseKind::pageTurn: s = "page turn"; break;
        case NoiseKind::creak:    s = "chair creak"; break;
        case NoiseKind::breath:   s = "breath"; break;
        case NoiseKind::cough:    s = "cough"; break;
        case NoiseKind::rumble:   s = "rumble"; break;
        case NoiseKind::other:    s = "noise"; break;
    }
    return plural ? s + "s" : s;
}

//==============================================================================
RepairService::State RepairService::getState (Uid source) const
{
    if (session == nullptr)
        return State::notAnalysed;

    const auto r = session->getRepairState (source);
    bool hasAnalysis = cacheIsCurrent (r);

    if (auto it = entries.find (source); it != entries.end())
    {
        const auto& e = it->second;
        // Cleared only once the result is stored on the message thread.
        if (e.analyseJob != nullptr)
            return State::analysing;
        if (e.error.isNotEmpty())
            return State::failed;
        if ((e.renderJob != nullptr && ! e.renderJob->isFinished()) || e.renderPending)
            return State::rendering;
       #if FERMATA_HAS_REPAIRCORE
        hasAnalysis = hasAnalysis || e.analysis != nullptr;
       #endif
    }

    if (! hasAnalysis)
        return State::notAnalysed;

    return upToDate (r, sources) ? State::analysed : State::rendering;
}

juce::String RepairService::getError (Uid source) const
{
    if (auto it = entries.find (source); it != entries.end())
        return it->second.error;
    return {};
}

RepairService::State RepairService::getCompState (const juce::Array<Uid>& tracks) const
{
    if (session == nullptr)
        return State::notAnalysed;

    bool analysing = false, rendering = false, failed = false, missing = false;
    for (auto source : uniqueSources (compClips (*session, tracks)))
        switch (getState (source))
        {
            case State::analysing:   analysing = true; break;
            case State::rendering:   rendering = true; break;
            case State::failed:      failed = true; break;
            case State::notAnalysed: missing = true; break;
            case State::analysed:    break;
        }

    return analysing ? State::analysing : rendering ? State::rendering : failed ? State::failed
         : missing ? State::notAnalysed : State::analysed;
}

juce::File RepairService::analysisFileFor (Uid source) const
{
    const auto src = SourceData::fromTree (session->findSource (source));
    const auto stem = juce::File::createLegalFileName (juce::File::createFileWithoutCheckingPath (src.file).getFileNameWithoutExtension());
    return session->getAnalysisFolder().getChildFile (stem + "-" + juce::String (source) + ".fra");
}

juce::File RepairService::renderFolder() const
{
    return session->getAudioFolder().getChildFile ("Repair");
}

void RepairService::setCacheProperty (Uid source, const juce::Identifier& property, const juce::var& value)
{
    auto src = session->findSource (source);
    if (! src.isValid())
        return;
    // Caches aren't undoable: undo must not bring back a deleted render or drop an analysis.
    src.getOrCreateChildWithName (ids::REPAIR, nullptr).setProperty (property, value, nullptr);
}

//==============================================================================
std::shared_ptr<Job> RepairService::analyse (Uid source, std::function<void (juce::Result)> done)
{
    auto fail = [this, &done] (const juce::String& message) -> std::shared_ptr<Job>
    {
        if (done)
            done (juce::Result::fail (message));
        return nullptr;
    };

   #if ! FERMATA_HAS_REPAIRCORE
    juce::ignoreUnused (source);
    return fail ("Noise repair isn't part of this build.");
   #else
    if (session == nullptr)
        return fail ("No session.");

    const auto src = SourceData::fromTree (session->findSource (source));
    if (src.length <= 0 || src.numChannels <= 0)
        return fail ("That audio is empty.");

    auto reader = sources.getReader (source);
    if (reader == nullptr)
        return fail ("The audio file is missing: " + src.file);

    auto& e = entries[source];
    if (e.analyseJob != nullptr) e.analyseJob->cancel();
    if (e.renderJob != nullptr)  e.renderJob->cancel();
    e.error = {};

    const auto file = analysisFileFor (source);
    const auto rate = session->getSampleRate();
    const auto channels = src.numChannels;
    const auto length = src.length;
    auto result = std::make_shared<std::shared_ptr<const repaircore::Analysis>>();

    auto work = [reader, channels, length, rate, file, result] (Job& job) -> juce::Result
    {
        std::vector<float> mono;
        if (! decodeMonoAverage (*reader, channels, length, mono, &job.cancelRequested, &job.progress, 0.0f, 0.3f))
            return juce::Result::fail (cancelledMessage);

        try
        {
            auto analysis = std::make_shared<repaircore::Analysis> (
                repaircore::analyse (mono.data(), length, rate, {},
                                     [&job] (double f)
                                     {
                                         job.progress = 0.3f + 0.65f * static_cast<float> (f);
                                         return ! job.cancelRequested.load();
                                     }));
            mono = {};

            if (! ensureDirectory (file.getParentDirectory()))
                return juce::Result::fail ("Can't create " + file.getParentDirectory().getFullPathName());

            juce::TemporaryFile temp (file);
            if (! temp.getFile().replaceWithText (analysisToJson (*analysis)) || ! temp.overwriteTargetFileWithTemporary())
                return juce::Result::fail ("Can't write the analysis to " + file.getFullPathName());

            *result = std::move (analysis);
        }
        catch (const repaircore::Cancelled&)
        {
            return juce::Result::fail (cancelledMessage);
        }
        catch (const std::exception& ex)
        {
            return juce::Result::fail ("Noise analysis failed: " + juce::String (ex.what()));
        }

        job.progress = 1.0f;
        return juce::Result::ok();
    };

    const auto ticket = ++e.analyseTicket;
    auto finished = [weak = juce::WeakReference<RepairService> (this), gen = generation, source, file, result, done, ticket] (juce::Result r)
    {
        auto* self = weak.get();
        if (self == nullptr || self->generation != gen || self->session == nullptr)
            return;

        auto& entry = self->entries[source];
        if (entry.analyseTicket != ticket)
        {
            // Replaced by a newer analyse() call, which will publish its own result.
            if (done)
                done (r.wasOk() ? juce::Result::fail (cancelledMessage) : r);
            return;
        }

        entry.analyseJob = nullptr;
        if (r.wasOk())
        {
            entry.analysis = *result;
            entry.error = {};
            self->setCacheProperty (source, ids::analysisVersion, repaircore::Analysis::kFormatVersion);
            self->setCacheProperty (source, ids::analysisFile, self->session->makeRelativePath (file));

            // Renders made from an earlier analysis (another room tone) no longer apply.
            self->setCacheProperty (source, ids::renderedSource, 0);
            self->setCacheProperty (source, ids::renderedEditsHash, juce::String());
            self->pruneRenders (source, true);
            self->scheduleRender (source);
        }
        else if (r.getErrorMessage() != cancelledMessage)
        {
            entry.error = r.getErrorMessage();
            self->finishRenderWaiters (source, r);
        }

        self->sendChangeMessage();
        if (done)
            done (r);
    };

    e.analyseJob = jobs.run ("Finding noises: " + (src.name.isNotEmpty() ? src.name : src.file), std::move (work), std::move (finished));
    sendChangeMessage();
    return e.analyseJob;
   #endif
}

void RepairService::analyseComp (const juce::Array<Uid>& tracks)
{
    if (session == nullptr || session->getFile() == juce::File())
        return;
    for (auto source : uniqueSources (compClips (*session, tracks)))
        if (getState (source) == State::notAnalysed)
            analyse (source);
}

#if FERMATA_HAS_REPAIRCORE
std::shared_ptr<const repaircore::Analysis> RepairService::getAnalysis (Uid source)
{
    return loadAnalysis (source);
}

std::shared_ptr<const repaircore::Analysis> RepairService::loadAnalysis (Uid source) const
{
    if (session == nullptr)
        return nullptr;

    auto& e = entries[source];
    if (e.analysis != nullptr)
        return e.analysis;

    const auto r = session->getRepairState (source);
    if (! cacheIsCurrent (r))
        return nullptr;

    auto analysis = std::make_shared<repaircore::Analysis>();
    if (! analysisFromJson (session->resolvePath (r.analysisFile).loadFileAsString(), *analysis))
        return nullptr;

    // A cache made for different audio (e.g. a replaced file) is ignored.
    const auto src = SourceData::fromTree (session->findSource (source));
    if (analysis->numSamples != src.length || analysis->sampleRate != session->getSampleRate())
        return nullptr;

    e.analysis = std::move (analysis);
    return e.analysis;
}

repaircore::RepairEdit RepairService::getEdit (Uid source) const
{
    if (session == nullptr)
        return {};
    return editFromJson (session->getRepairState (source).edits);
}
#endif

//==============================================================================
std::vector<RepairService::CompEvent> RepairService::getCompEvents (const juce::Array<Uid>& tracks) const
{
    std::vector<CompEvent> merged;
   #if FERMATA_HAS_REPAIRCORE
    if (session == nullptr)
        return merged;

    // Every detected noise heard through a comp clip, on the timeline.
    struct Raw { CompEvent ev; int trackIndex; };
    std::vector<Raw> raw;
    const auto clips = compClips (*session, tracks);
    std::map<Uid, int> trackIndex;
    for (const auto& c : clips)
        trackIndex.emplace (c.track, static_cast<int> (trackIndex.size()));

    for (const auto& c : clips)
    {
        const auto analysis = loadAnalysis (c.clip.source);
        if (analysis == nullptr)
            continue;
        for (const auto& ev : analysis->events)
        {
            const auto s = juce::jmax<SampleTime> (ev.range.start, c.clip.offset);
            const auto e = juce::jmin<SampleTime> (ev.range.end, c.sourceEnd());
            if (e <= s)
                continue;
            CompEvent ce;
            ce.kind = toKind (ev.kind);
            ce.start = c.toTimeline (s);
            ce.end = c.toTimeline (e);
            ce.lowHz = ev.lowHz;
            ce.highHz = ev.highHz;
            ce.confidence = ev.confidence;
            ce.levelDb = ev.levelDb;
            ce.places.push_back ({ c.track, c.clip.uid, c.clip.source, ev.range.start, ev.range.end });
            raw.push_back ({ ce, trackIndex[c.track] });
        }
    }
    std::stable_sort (raw.begin(), raw.end(), [] (const Raw& a, const Raw& b)
                      { return a.ev.start != b.ev.start ? a.ev.start < b.ev.start : a.trackIndex < b.trackIndex; });

    // The same noise on several mics is one event: merge what overlaps in time across tracks.
    std::vector<float> bestConfidence;
    for (const auto& r : raw)
    {
        CompEvent* into = nullptr;
        for (size_t i = merged.size(); i-- > 0;)
        {
            auto& m = merged[i];
            if (m.end <= r.ev.start || r.ev.end <= m.start)
                continue;
            const bool sameTrack = std::any_of (m.places.begin(), m.places.end(),
                                                [&] (const Placement& p) { return p.track == r.ev.places[0].track; });
            if (! sameTrack)
            {
                into = &m;
                if (r.ev.confidence > bestConfidence[i])
                {
                    bestConfidence[i] = r.ev.confidence;
                    m.kind = r.ev.kind;
                }
                break;
            }
        }
        if (into == nullptr)
        {
            merged.push_back (r.ev);
            bestConfidence.push_back (r.ev.confidence);
            continue;
        }
        into->start = juce::jmin (into->start, r.ev.start);
        into->end = juce::jmax (into->end, r.ev.end);
        into->lowHz = juce::jmin (into->lowHz, r.ev.lowHz);
        into->highHz = into->highHz <= 0.0f || r.ev.highHz <= 0.0f ? 0.0f : juce::jmax (into->highHz, r.ev.highHz);
        into->confidence = juce::jmax (into->confidence, r.ev.confidence);
        into->levelDb = juce::jmax (into->levelDb, r.ev.levelDb);
        into->places.push_back (r.ev.places[0]);
    }

    // Ids, kept and healed.
    std::map<Uid, std::vector<std::pair<SampleTime, SampleTime>>> ignoredBySource;
    std::map<Uid, repaircore::RepairEdit> editBySource;
    for (auto& m : merged)
    {
        const auto& first = m.places.front();
        m.id = juce::String (first.source) + ":" + juce::String (first.sourceStart);
        for (const auto& p : m.places)
        {
            if (ignoredBySource.count (p.source) == 0)
                ignoredBySource[p.source] = parseIgnored (session->getRepairState (p.source).ignored);
            if (editBySource.count (p.source) == 0)
                editBySource[p.source] = getEdit (p.source);

            for (const auto& [s, e] : ignoredBySource[p.source])
                m.ignored = m.ignored || (s == p.sourceStart && e == p.sourceEnd);

            // Healed when a repair covers at least half of it.
            for (const auto& h : editBySource[p.source].heals)
            {
                const auto overlap = juce::jmin<SampleTime> (h.range.end, p.sourceEnd) - juce::jmax<SampleTime> (h.range.start, p.sourceStart);
                m.healed = m.healed || overlap * 2 >= p.sourceEnd - p.sourceStart;
            }
        }
    }
   #else
    juce::ignoreUnused (tracks);
   #endif
    return merged;
}

std::vector<RepairService::Heal> RepairService::getHeals (const juce::Array<Uid>& tracks) const
{
    std::vector<Heal> out;
   #if FERMATA_HAS_REPAIRCORE
    if (session == nullptr)
        return out;

    std::map<Uid, repaircore::RepairEdit> editBySource;
    for (const auto& c : compClips (*session, tracks))
    {
        if (editBySource.count (c.clip.source) == 0)
            editBySource[c.clip.source] = getEdit (c.clip.source);

        for (const auto& h : editBySource[c.clip.source].heals)
        {
            const auto s = juce::jmax<SampleTime> (h.range.start, c.clip.offset);
            const auto e = juce::jmin<SampleTime> (h.range.end, c.sourceEnd());
            if (e <= s)
                continue;

            const auto id = juce::String::fromUTF8 (h.id.c_str());
            auto it = std::find_if (out.begin(), out.end(), [&] (const Heal& x) { return x.id == id; });
            if (it == out.end())
            {
                Heal heal;
                heal.id = id;
                heal.start = c.toTimeline (s);
                heal.end = c.toTimeline (e);
                heal.lowHz = h.lowHz;
                heal.highHz = h.highHz;
                heal.settings = settingsOf (h);
                heal.kind = toKind (h.kind);
                out.push_back (heal);
                it = out.end() - 1;
            }
            else
            {
                it->start = juce::jmin (it->start, c.toTimeline (s));
                it->end = juce::jmax (it->end, c.toTimeline (e));
            }
            it->tracks.addIfNotAlreadyThere (c.track);
        }
    }
    std::sort (out.begin(), out.end(), [] (const Heal& a, const Heal& b) { return a.start < b.start; });
   #else
    juce::ignoreUnused (tracks);
   #endif
    return out;
}

//==============================================================================
void RepairService::writeEdits (const std::map<Uid, juce::String>& editsBySource, const std::map<Uid, juce::String>& ignoredBySource,
                                const juce::String& undoName)
{
    if (session == nullptr || editOps == nullptr)
        return;

    std::set<Uid> touched;
    for (const auto& [s, _] : editsBySource) touched.insert (s);
    for (const auto& [s, _] : ignoredBySource) touched.insert (s);
    if (touched.empty())
        return;

    EditOps::Gesture gesture (*editOps, undoName);
    for (auto source : touched)
    {
        const auto r = session->getRepairState (source);
        const auto edits = editsBySource.count (source) != 0 ? editsBySource.at (source) : r.edits;
        const auto ignored = ignoredBySource.count (source) != 0 ? ignoredBySource.at (source) : r.ignored;
        editOps->setSourceRepair (source, edits, ignored, undoName);
    }
}

juce::String RepairService::heal (const juce::Array<Uid>& tracks, SampleTime start, SampleTime end,
                                  float lowHz, float highHz, const HealSettings& settings, NoiseKind kind)
{
   #if FERMATA_HAS_REPAIRCORE
    if (session == nullptr || end <= start)
        return {};

    const auto id = "h" + juce::String (session->allocateUid());
    std::map<Uid, repaircore::RepairEdit> edits;
    for (const auto& c : compClips (*session, tracks))
    {
        const auto s = juce::jmax (start, c.clip.start);
        const auto e = juce::jmin (end, c.clip.end());
        if (e <= s)
            continue;
        if (edits.count (c.clip.source) == 0)
            edits[c.clip.source] = getEdit (c.clip.source);
        edits[c.clip.source].heals.push_back (toRegion (id, c.toSource (s), c.toSource (e), lowHz, highHz, settings, kind));
    }
    if (edits.empty())
        return {};

    std::map<Uid, juce::String> json;
    for (const auto& [source, e] : edits)
        json[source] = editToJson (e);

    const auto at = formatTime (start, session->getSampleRate());
    writeEdits (json, {}, settings.mode == HealMode::reduce
                              ? "Reduce " + juce::String (juce::roundToInt (settings.reduceDb)) + " dB at " + at
                              : "Heal " + kindName (kind) + " at " + at);
    return id;
   #else
    juce::ignoreUnused (tracks, start, end, lowHz, highHz, settings, kind);
    return {};
   #endif
}

juce::StringArray RepairService::healEvents (const juce::StringArray& eventIds, const HealSettings& settings)
{
    juce::StringArray created;
   #if FERMATA_HAS_REPAIRCORE
    if (session == nullptr || eventIds.isEmpty())
        return created;

    std::map<Uid, repaircore::RepairEdit> edits;
    std::vector<CompEvent> chosen;
    const auto heard = compClips (*session, {});
    for (const auto& ev : getCompEvents())
    {
        if (! eventIds.contains (ev.id))
            continue;
        const auto id = "h" + juce::String (session->allocateUid());
        auto add = [&] (Uid source, SampleTime s, SampleTime e)
        {
            if (edits.count (source) == 0)
                edits[source] = getEdit (source);
            edits[source].heals.push_back (toRegion (id, s, e, ev.lowHz, ev.highHz, settings, ev.kind));
        };
        // Where it was found, as found; on the other tracks (the other mics heard it too), what
        // is heard there over the same time.
        std::set<Uid> found;
        for (const auto& p : ev.places)
        {
            add (p.source, p.sourceStart, p.sourceEnd);
            found.insert (p.track);
        }
        for (const auto& c : heard)
        {
            if (found.count (c.track) != 0)
                continue;
            const auto s = juce::jmax (ev.start, c.clip.start);
            const auto e = juce::jmin (ev.end, c.clip.end());
            if (e > s)
                add (c.clip.source, c.toSource (s), c.toSource (e));
        }
        created.add (id);
        chosen.push_back (ev);
    }
    if (chosen.empty())
        return created;

    std::map<Uid, juce::String> json;
    for (const auto& [source, e] : edits)
        json[source] = editToJson (e);

    juce::String name;
    if (chosen.size() == 1)
        name = "Heal " + kindName (chosen[0].kind) + " at " + formatTime (chosen[0].start, session->getSampleRate());
    else
    {
        const bool sameKind = std::all_of (chosen.begin(), chosen.end(), [&] (const CompEvent& e) { return e.kind == chosen[0].kind; });
        name = "Heal " + juce::String (static_cast<int> (chosen.size())) + " " + kindName (sameKind ? chosen[0].kind : NoiseKind::other, true);
    }
    writeEdits (json, {}, name);
   #else
    juce::ignoreUnused (settings);
   #endif
    return created;
}

void RepairService::setHealSettings (const juce::String& healId, const HealSettings& settings)
{
   #if FERMATA_HAS_REPAIRCORE
    if (session == nullptr)
        return;
    std::map<Uid, juce::String> json;
    for (const auto& src : session->getSources())
    {
        auto e = getEdit (src.uid);
        bool changed = false;
        for (auto& h : e.heals)
            if (juce::String::fromUTF8 (h.id.c_str()) == healId)
            {
                auto r = toRegion (healId, h.range.start, h.range.end, h.lowHz, h.highHz, settings, toKind (h.kind));
                h = r;
                changed = true;
            }
        if (changed)
            json[src.uid] = editToJson (e);
    }
    writeEdits (json, {}, settings.mode == HealMode::reduce ? "Reduce " + juce::String (juce::roundToInt (settings.reduceDb)) + " dB"
                                                            : juce::String ("Change Heal"));
   #else
    juce::ignoreUnused (healId, settings);
   #endif
}

void RepairService::removeHeal (const juce::String& healId)
{
   #if FERMATA_HAS_REPAIRCORE
    if (session == nullptr)
        return;
    std::map<Uid, juce::String> json;
    for (const auto& src : session->getSources())
    {
        auto e = getEdit (src.uid);
        const auto before = e.heals.size();
        e.heals.erase (std::remove_if (e.heals.begin(), e.heals.end(),
                                       [&] (const repaircore::HealRegion& h) { return juce::String::fromUTF8 (h.id.c_str()) == healId; }),
                       e.heals.end());
        if (e.heals.size() != before)
            json[src.uid] = editToJson (e);
    }
    writeEdits (json, {}, "Remove Heal");
   #else
    juce::ignoreUnused (healId);
   #endif
}

void RepairService::setIgnored (const juce::String& eventId, bool ignored)
{
    if (session == nullptr)
        return;
    for (const auto& ev : getCompEvents())
    {
        if (ev.id != eventId)
            continue;

        std::map<Uid, juce::String> json;
        for (const auto& p : ev.places)
        {
            auto list = parseIgnored (session->getRepairState (p.source).ignored);
            const auto match = [&] (const std::pair<SampleTime, SampleTime>& x) { return x.first == p.sourceStart && x.second == p.sourceEnd; };
            list.erase (std::remove_if (list.begin(), list.end(), match), list.end());
            if (ignored)
                list.emplace_back (p.sourceStart, p.sourceEnd);
            json[p.source] = ignoredToJson (list);
        }
        writeEdits ({}, json, (ignored ? "Keep " : "Restore ") + kindName (ev.kind) + " at " + formatTime (ev.start, session->getSampleRate()));
        return;
    }
}

//==============================================================================
RepairService::NoiseSettings RepairService::getNoise (const juce::Array<Uid>& tracks) const
{
    NoiseSettings s;
   #if FERMATA_HAS_REPAIRCORE
    if (session == nullptr)
        return s;
    auto list = uniqueSources (compClips (*session, tracks));
    if (list.empty())
        list = uniqueSources (allTakeClips (*session, tracks));
    if (list.empty())
        return s;
    const auto e = getEdit (list.front());
    s.enabled = e.noise.enabled;
    s.reduceDb = e.noise.reduceDb;
    s.sensitivity = e.noise.sensitivity;
    s.learned = ! e.noise.profile.empty();
   #else
    juce::ignoreUnused (tracks);
   #endif
    return s;
}

void RepairService::setNoise (const juce::Array<Uid>& tracks, const NoiseSettings& settings)
{
   #if FERMATA_HAS_REPAIRCORE
    if (session == nullptr)
        return;
    std::map<Uid, juce::String> json;
    for (auto source : uniqueSources (allTakeClips (*session, tracks)))
    {
        auto e = getEdit (source);
        e.noise.enabled = settings.enabled;
        e.noise.reduceDb = juce::jlimit (0.0f, 40.0f, settings.reduceDb);
        e.noise.sensitivity = juce::jlimit (0.0f, 1.0f, settings.sensitivity);
        json[source] = editToJson (e);
    }
    writeEdits (json, {}, settings.enabled ? "Noise Reduction " + juce::String (juce::roundToInt (settings.reduceDb)) + " dB"
                                           : juce::String ("Noise Reduction Off"));
   #else
    juce::ignoreUnused (tracks, settings);
   #endif
}

juce::Result RepairService::learnNoiseProfile (const juce::Array<Uid>& tracks, SampleTime start, SampleTime end)
{
   #if FERMATA_HAS_REPAIRCORE
    if (session == nullptr)
        return juce::Result::fail ("No session.");
    const auto rate = session->getSampleRate();
    if (static_cast<double> (end - start) < 0.05 * rate)
        return juce::Result::fail ("Select at least 50 ms of room noise.");

    // A profile per track (each mic hears the room differently), from its comp under the selection.
    const auto clips = compClips (*session, tracks);
    std::map<Uid, repaircore::NoiseProfile> byTrack;
    for (const auto& c : clips)
    {
        const auto s = juce::jmax (start, c.clip.start);
        const auto e = juce::jmin (end, c.clip.end());
        if (byTrack.count (c.track) != 0 || static_cast<double> (e - s) < 0.05 * rate)
            continue;

        const auto src = SourceData::fromTree (session->findSource (c.clip.source));
        auto reader = sources.getReader (c.clip.source);
        if (reader == nullptr || src.numChannels <= 0)
            continue;
        const auto n = static_cast<int> (juce::jmin<SampleTime> (e - s, static_cast<SampleTime> (30.0 * rate)));
        juce::AudioBuffer<float> buffer (src.numChannels, n);
        reader->read (buffer.getArrayOfWritePointers(), src.numChannels, c.toSource (s), n);
        byTrack[c.track] = repaircore::estimateNoiseProfile (buffer.getArrayOfReadPointers(), src.numChannels, n, rate);
    }
    if (byTrack.empty())
        return juce::Result::fail ("There's no audio under the selection.");

    std::map<Uid, juce::String> json;
    for (const auto& c : allTakeClips (*session, tracks))
    {
        if (json.count (c.clip.source) != 0)
            continue;
        const auto it = byTrack.find (c.track);
        auto e = getEdit (c.clip.source);
        e.noise.profile = it != byTrack.end() ? it->second : byTrack.begin()->second;
        json[c.clip.source] = editToJson (e);
    }
    writeEdits (json, {}, "Learn Noise Profile");
    return juce::Result::ok();
   #else
    juce::ignoreUnused (tracks, start, end);
    return juce::Result::fail ("Noise repair isn't part of this build.");
   #endif
}

void RepairService::forgetNoiseProfile (const juce::Array<Uid>& tracks)
{
   #if FERMATA_HAS_REPAIRCORE
    if (session == nullptr)
        return;
    std::map<Uid, juce::String> json;
    for (auto source : uniqueSources (allTakeClips (*session, tracks)))
    {
        auto e = getEdit (source);
        if (e.noise.profile.empty())
            continue;
        e.noise.profile = {};
        json[source] = editToJson (e);
    }
    writeEdits (json, {}, "Forget Noise Profile");
   #else
    juce::ignoreUnused (tracks);
   #endif
}

//==============================================================================
void RepairService::setCompareOriginal (bool compare)
{
    if (session != nullptr)
        session->setComparingOriginal (compare);
    sendChangeMessage();
}

bool RepairService::isComparingOriginal() const
{
    return session != nullptr && session->isComparingOriginal();
}

//==============================================================================
void RepairService::valueTreePropertyChanged (juce::ValueTree& tree, const juce::Identifier& property)
{
    if (tree.hasType (ids::REPAIR) && property == ids::edits)
        scheduleRender (static_cast<juce::int64> (tree.getParent()[ids::uid]));
    if (tree.hasType (ids::REPAIR) && property == ids::ignored)
        sendChangeMessage(); // the events list changed
}

void RepairService::scheduleRender (Uid source)
{
    if (session == nullptr || source == 0)
        return;

    auto& e = entries[source];
    if (upToDate (session->getRepairState (source), sources) && (e.renderJob == nullptr || e.renderJob->isFinished()))
    {
        e.renderPending = false;
        finishRenderWaiters (source, juce::Result::ok());
        sendChangeMessage();
        return;
    }

    e.renderPending = true;
    startTimer (300); // edits often come in bursts
    sendChangeMessage();
}

void RepairService::scheduleAllRenders()
{
    if (session == nullptr)
        return;
    for (const auto& src : session->getSources())
        if (src.origin != "rendered")
            if (! upToDate (session->getRepairState (src.uid), sources))
                scheduleRender (src.uid);
}

void RepairService::timerCallback()
{
    stopTimer();

    std::vector<Uid> due;
    for (auto& [uid, e] : entries)
        if (e.renderPending)
            due.push_back (uid);

    for (auto uid : due)
    {
        auto& e = entries[uid];
        if (e.renderJob != nullptr && ! e.renderJob->isFinished())
            e.renderJob->cancel(); // still pending: restarted when the old job stops
        else
            startRender (uid);
    }
}

void RepairService::renderNow (Uid source, std::function<void (juce::Result)> done)
{
    auto& e = entries[source];
    if (done)
        e.renderWaiters.push_back (std::move (done));

    if (e.renderJob != nullptr && ! e.renderJob->isFinished())
        e.renderPending = true; // picked up when the running render finishes
    else
        startRender (source);
}

void RepairService::finishRenderWaiters (Uid source, const juce::Result& result)
{
    auto waiters = std::move (entries[source].renderWaiters);
    entries[source].renderWaiters.clear();
    for (auto& w : waiters)
        if (w)
            w (result);
}

void RepairService::startRender (Uid source)
{
    if (session == nullptr)
        return;

    auto& e = entries[source];
    e.renderPending = false;

    const auto r = session->getRepairState (source);
    if (upToDate (r, sources))
    {
        finishRenderWaiters (source, juce::Result::ok());
        sendChangeMessage();
        return;
    }

    const auto hash = RepairState::hashEdits (r.edits);
    if (reuseExistingRender (source, hash))
    {
        finishRenderWaiters (source, juce::Result::ok());
        sendChangeMessage();
        return;
    }

   #if ! FERMATA_HAS_REPAIRCORE
    e.error = "Noise repair isn't part of this build.";
    finishRenderWaiters (source, juce::Result::fail (e.error));
    sendChangeMessage();
   #else
    auto analysis = getAnalysis (source);
    if (analysis == nullptr)
    {
        // Never analysed, or the cache was deleted: analyse first (that schedules the render).
        if (e.analyseJob == nullptr)
            analyse (source);
        return;
    }

    auto fail = [this, source] (const juce::String& message)
    {
        entries[source].error = message;
        finishRenderWaiters (source, juce::Result::fail (message));
        sendChangeMessage();
    };

    const auto edit = editFromJson (r.edits);
    const auto src = SourceData::fromTree (session->findSource (source));
    auto reader = sources.getReader (source);
    if (reader == nullptr)
        return fail ("The audio file is missing: " + src.file);

    const auto stem = juce::File::createLegalFileName (juce::File::createFileWithoutCheckingPath (src.file).getFileNameWithoutExtension());
    const auto out = renderFolder().getNonexistentChildFile (stem + " repair " + hash.substring (0, 8), ".wav", false);
    const auto rate = session->getSampleRate();
    const auto channels = src.numChannels;
    const auto length = src.length;
    auto nothingToRender = std::make_shared<bool> (false);
    e.error = {};

    auto work = [reader, analysis, edit, channels, length, rate, out, nothingToRender] (Job& job) -> juce::Result
    {
        try
        {
            const repaircore::PreparedRender prepared (*analysis, edit);
            if (prepared.isIdentity())
            {
                *nothingToRender = true;
                return juce::Result::ok();
            }

            if (! ensureDirectory (out.getParentDirectory()))
                return juce::Result::fail ("Can't create " + out.getParentDirectory().getFullPathName());

            juce::TemporaryFile temp (out);
            {
                std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (temp.getFile());
                if (static_cast<juce::FileOutputStream*> (stream.get())->failedToOpen())
                    return juce::Result::fail ("Can't write " + out.getFullPathName());

                juce::WavAudioFormat wav;
                auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                               .withSampleRate (rate)
                                                               .withNumChannels (channels)
                                                               .withBitsPerSample (32)
                                                               .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
                if (writer == nullptr)
                    return juce::Result::fail ("Can't write " + out.getFullPathName());

                juce::AudioBuffer<float> window, rendered (channels, chunk);
                const auto affected = prepared.affectedRange();

                for (SampleTime pos = 0; pos < length; pos += chunk)
                {
                    if (job.cancelRequested.load())
                        return juce::Result::fail (cancelledMessage);

                    const auto n = juce::jmin<SampleTime> (chunk, length - pos);
                    if (pos + n <= affected.start || pos >= affected.end)
                    {
                        // Untouched: a plain copy (the output equals the input there exactly).
                        reader->read (rendered.getArrayOfWritePointers(), channels, pos, static_cast<int> (n));
                    }
                    else
                    {
                        const auto need = prepared.requiredSourceRange (pos, n);
                        const int windowLength = static_cast<int> (need.end - need.start);
                        window.setSize (channels, juce::jmax (1, windowLength), false, false, true);
                        reader->read (window.getArrayOfWritePointers(), channels, need.start, windowLength);
                        prepared.render (window.getArrayOfReadPointers(), need.start, windowLength, channels,
                                         pos, n, rendered.getArrayOfWritePointers(),
                                         [&job] (double) { return ! job.cancelRequested.load(); });
                    }

                    if (! writer->writeFromAudioSampleBuffer (rendered, 0, static_cast<int> (n)))
                        return juce::Result::fail ("Can't write " + out.getFullPathName() + " (disk full?)");

                    job.progress = static_cast<float> (pos + n) / static_cast<float> (length);
                }
            }

            if (! temp.overwriteTargetFileWithTemporary())
                return juce::Result::fail ("Can't write " + out.getFullPathName());
        }
        catch (const repaircore::Cancelled&)
        {
            return juce::Result::fail (cancelledMessage);
        }
        catch (const std::exception& ex)
        {
            return juce::Result::fail ("Repair rendering failed: " + juce::String (ex.what()));
        }

        job.progress = 1.0f;
        return juce::Result::ok();
    };

    auto finished = [weak = juce::WeakReference<RepairService> (this), gen = generation, source, hash, out,
                     channels, length, rate, name = src.name, nothingToRender] (juce::Result res)
    {
        auto* self = weak.get();
        if (self == nullptr || self->generation != gen || self->session == nullptr)
            return;

        auto& entry = self->entries[source];
        const auto current = [&] { return RepairState::hashEdits (self->session->getRepairState (source).edits) == hash; };

        if (res.wasOk() && *nothingToRender)
        {
            // The original is the result: playback keeps using it.
            if (current())
            {
                self->setCacheProperty (source, ids::renderedSource, 0);
                self->setCacheProperty (source, ids::renderedEditsHash, hash);
            }
            entry.error = {};
        }
        else if (res.wasOk())
        {
            // The render becomes a hidden source. Not undoable: it's a cache.
            juce::ValueTree s (ids::SOURCE);
            const auto uid = self->session->allocateUid();
            s.setProperty (ids::uid, uid, nullptr);
            s.setProperty (ids::file, self->session->makeRelativePath (out), nullptr);
            s.setProperty (ids::numChannels, channels, nullptr);
            s.setProperty (ids::length, length, nullptr);
            s.setProperty (ids::sampleRate, rate, nullptr);
            s.setProperty (ids::origin, "rendered", nullptr);
            s.setProperty (ids::name, name + " (repaired)", nullptr);
            s.setProperty (ids::renderOf, source, nullptr);
            s.setProperty (ids::renderKind, renderKindRepair, nullptr);
            s.setProperty (ids::editsHash, hash, nullptr);
            s.setProperty (ids::createdAt, juce::Time::getCurrentTime().toISO8601 (true), nullptr);
            self->session->getSourcesTree().appendChild (s, nullptr);

            // The edits may have moved on while this was rendering; it stays cached for undo either way.
            if (current())
            {
                self->setCacheProperty (source, ids::renderedSource, uid);
                self->setCacheProperty (source, ids::renderedEditsHash, hash);
            }
            self->pruneRenders (source);
            entry.error = {};
        }
        else if (res.getErrorMessage() != cancelledMessage)
        {
            entry.error = res.getErrorMessage();
            entry.renderPending = false; // reported as failed; the next edit tries again
            self->finishRenderWaiters (source, res);
            self->sendChangeMessage();
            return;
        }

        if (upToDate (self->session->getRepairState (source), self->sources))
        {
            // A request that came in while this ran (renderNow) is answered by this render.
            entry.renderPending = false;
            self->finishRenderWaiters (source, juce::Result::ok());
        }
        else if (entry.renderPending || res.wasOk())
            self->startRender (source);
        else
            self->scheduleRender (source);

        self->sendChangeMessage();
    };

    e.renderJob = jobs.run ("Repairing: " + (src.name.isNotEmpty() ? src.name : src.file), std::move (work), std::move (finished));
    sendChangeMessage();
   #endif
}

bool RepairService::reuseExistingRender (Uid source, const juce::String& editsHash)
{
    for (const auto& child : session->getSourcesTree())
    {
        if (static_cast<juce::int64> (child.getProperty (ids::renderOf, 0)) != source || child[ids::editsHash].toString() != editsHash
            || child[ids::renderKind].toString() != renderKindRepair)
            continue;

        const auto uid = static_cast<Uid> (static_cast<juce::int64> (child[ids::uid]));
        if (sources.getReader (uid) == nullptr)
            continue;

        setCacheProperty (source, ids::renderedSource, uid);
        setCacheProperty (source, ids::renderedEditsHash, editsHash);
        entries[source].error = {};
        return true;
    }
    return false;
}

void RepairService::pruneRenders (Uid source, bool removeAll)
{
    const auto current = session->getRepairState (source).renderedSource;
    std::vector<juce::ValueTree> renders;
    for (const auto& child : session->getSourcesTree())
        if (static_cast<juce::int64> (child.getProperty (ids::renderOf, 0)) == source && child[ids::renderKind].toString() == renderKindRepair)
            renders.push_back (child);

    // Newest last (uids only grow): keep the current render and the most recent others.
    int kept = 0;
    for (auto it = renders.rbegin(); it != renders.rend(); ++it)
    {
        const auto uid = static_cast<Uid> (static_cast<juce::int64> ((*it)[ids::uid]));
        if (! removeAll && (uid == current || kept < rendersKeptPerSource - 1))
        {
            if (uid != current)
                ++kept;
            continue;
        }

        const auto file = session->resolvePath ((*it)[ids::file].toString());
        session->getSourcesTree().removeChild (*it, nullptr);
        sources.invalidate (uid);
        file.deleteFile(); // may fail on Windows while still mapped; removeUnusedRenders() catches it later
    }
}

void RepairService::removeUnusedRenders()
{
    if (session == nullptr || session->getFile() == juce::File())
        return;

    std::set<juce::String> referenced;
    for (const auto& src : session->getSources())
        referenced.insert (session->resolvePath (src.file).getFullPathName());

    for (const auto& f : renderFolder().findChildFiles (juce::File::findFiles, false, "*.wav"))
        if (referenced.count (f.getFullPathName()) == 0)
            f.deleteFile();
}

} // namespace fermata
