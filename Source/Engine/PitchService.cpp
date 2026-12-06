#include "PitchService.h"

#include <set>

#include <juce_audio_formats/juce_audio_formats.h>

namespace fermata
{

namespace
{
    const juce::String cancelledMessage { "Cancelled" };

    /** True when playback already reflects the current edits (or there is nothing to render). */
    bool upToDate (const PitchState& p, SourceManager& sources)
    {
        if (! p.enabled || p.edits.isEmpty())
            return true;
        if (p.renderedEditsHash != PitchState::hashEdits (p.edits))
            return false;
        // renderedSource 0 with a matching hash: the edits change nothing audible.
        return p.renderedSource == 0 || sources.getReader (p.renderedSource) != nullptr;
    }

   #if FERMATA_HAS_PITCHCORE
    using Channels = std::vector<std::vector<float>>;

    juce::Result decode (const SourceReader& reader, int numChannels, SampleTime length, Job& job,
                         float progressFrom, float progressTo, Channels& out)
    {
        constexpr int block = 1 << 16;
        out.assign ((size_t) numChannels, std::vector<float> ((size_t) length));
        std::vector<float*> dest ((size_t) numChannels);

        for (SampleTime pos = 0; pos < length; pos += block)
        {
            if (job.cancelRequested.load())
                return juce::Result::fail (cancelledMessage);

            const int n = static_cast<int> (juce::jmin<SampleTime> (block, length - pos));
            for (size_t ch = 0; ch < dest.size(); ++ch)
                dest[ch] = out[ch].data() + pos;
            reader.read (dest.data(), numChannels, pos, n);
            job.progress = progressFrom + (progressTo - progressFrom) * static_cast<float> (pos + n) / static_cast<float> (length);
        }
        return juce::Result::ok();
    }

    template <typename T>
    std::vector<T*> pointersTo (std::vector<std::vector<float>>& channels)
    {
        std::vector<T*> p;
        for (auto& c : channels)
            p.push_back (c.data());
        return p;
    }

    bool writeFloatWav (const juce::File& file, double rate, const Channels& channels, SampleTime length)
    {
        if (! file.getParentDirectory().createDirectory())
            return false;

        juce::TemporaryFile temp (file);
        {
            std::unique_ptr<juce::OutputStream> stream = std::make_unique<juce::FileOutputStream> (temp.getFile());
            if (static_cast<juce::FileOutputStream*> (stream.get())->failedToOpen())
                return false;

            juce::WavAudioFormat wav;
            auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions{}
                                                           .withSampleRate (rate)
                                                           .withNumChannels (static_cast<int> (channels.size()))
                                                           .withBitsPerSample (32)
                                                           .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
            if (writer == nullptr)
                return false;

            constexpr int block = 1 << 16;
            std::vector<const float*> ptrs (channels.size());
            for (SampleTime pos = 0; pos < length; pos += block)
            {
                const int n = static_cast<int> (juce::jmin<SampleTime> (block, length - pos));
                for (size_t ch = 0; ch < channels.size(); ++ch)
                    ptrs[ch] = channels[ch].data() + pos;
                if (! writer->writeFromFloatArrays (ptrs.data(), static_cast<int> (ptrs.size()), n))
                    return false;
            }
        }
        return temp.overwriteTargetFileWithTemporary();
    }

    pitchcore::AnalysisSettings settingsFor (PitchService::Instrument instrument)
    {
        switch (instrument)
        {
            case PitchService::Instrument::viola: return pitchcore::AnalysisSettings::viola();
            case PitchService::Instrument::cello: return pitchcore::AnalysisSettings::cello();
            case PitchService::Instrument::voice: return pitchcore::AnalysisSettings::voice();
            case PitchService::Instrument::violin: break;
        }
        return pitchcore::AnalysisSettings::violin();
    }
   #endif
}

//==============================================================================
PitchService::PitchService (SourceManager& s, JobQueue& j) : sources (s), jobs (j) {}

PitchService::~PitchService()
{
    setSession (nullptr, nullptr);
}

void PitchService::setSession (Session* newSession, EditOps* ops)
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

//==============================================================================
PitchService::State PitchService::getState (Uid source) const
{
    if (session == nullptr)
        return State::notAnalysed;

    const auto p = session->getPitchState (source);
    bool hasAnalysis = p.analysisFile.isNotEmpty();

    if (auto it = entries.find (source); it != entries.end())
    {
        const auto& e = it->second;
        if (e.analyseJob != nullptr && ! e.analyseJob->isFinished())
            return State::analysing;
        if (e.error.isNotEmpty())
            return State::failed;
        if ((e.renderJob != nullptr && ! e.renderJob->isFinished()) || e.renderPending)
            return State::rendering;
       #if FERMATA_HAS_PITCHCORE
        hasAnalysis = hasAnalysis || e.analysis != nullptr;
       #endif
    }

    if (! hasAnalysis)
        return State::notAnalysed;

    return upToDate (p, sources) ? State::analysed : State::rendering;
}

juce::String PitchService::getError (Uid source) const
{
    if (auto it = entries.find (source); it != entries.end())
        return it->second.error;
    return {};
}

juce::File PitchService::analysisFileFor (Uid source) const
{
    const auto src = SourceData::fromTree (session->findSource (source));
    const auto stem = juce::File::createLegalFileName (juce::File::createFileWithoutCheckingPath (src.file).getFileNameWithoutExtension());
    return session->getAnalysisFolder().getChildFile (stem + "-" + juce::String (source) + ".fpa");
}

juce::File PitchService::renderFolder() const
{
    return session->getAudioFolder().getChildFile ("Pitch");
}

void PitchService::setPitchCacheProperty (Uid source, const juce::Identifier& id, const juce::var& value)
{
    auto src = session->findSource (source);
    if (! src.isValid())
        return;
    // Caches never enter the undo history.
    src.getOrCreateChildWithName (ids::PITCH, nullptr).setProperty (id, value, nullptr);
}

//==============================================================================
std::shared_ptr<Job> PitchService::analyse (Uid source, Instrument instrument, std::function<void (juce::Result)> done)
{
    auto fail = [&done] (const juce::String& message) -> std::shared_ptr<Job>
    {
        if (done)
            done (juce::Result::fail (message));
        return nullptr;
    };

   #if ! FERMATA_HAS_PITCHCORE
    juce::ignoreUnused (source, instrument);
    return fail ("Pitch correction isn't part of this build.");
   #else
    if (session == nullptr)
        return fail ("No session is open.");
    if (session->getFile() == juce::File())
        return fail ("Save the session first, so the analysis has a project folder.");

    const auto src = SourceData::fromTree (session->findSource (source));
    if (src.uid == 0)
        return fail ("That audio is no longer in the session.");
    if (src.origin == "rendered")
        return fail ("Rendered audio can't be analysed; analyse the original.");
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
    const auto settings = settingsFor (instrument);
    const auto rate = session->getSampleRate();
    const auto channels = src.numChannels;
    const auto length = src.length;
    auto result = std::make_shared<std::shared_ptr<const pitchcore::Analysis>>();

    auto work = [reader, channels, length, rate, settings, file, result] (Job& job) -> juce::Result
    {
        Channels audio;
        if (auto r = decode (*reader, channels, length, job, 0.0f, 0.3f, audio); r.failed())
            return r;
        const auto ptrs = pointersTo<const float> (audio);

        try
        {
            auto analysis = std::make_shared<pitchcore::Analysis> (
                pitchcore::analyze (ptrs.data(), channels, length, rate, settings,
                                    [&job] (double f)
                                    {
                                        job.progress = 0.3f + 0.65f * static_cast<float> (f);
                                        return ! job.cancelRequested.load();
                                    }));
            audio.clear();

            const auto bytes = pitchcore::toBinary (*analysis);
            if (! file.getParentDirectory().createDirectory())
                return juce::Result::fail ("Can't create " + file.getParentDirectory().getFullPathName());

            juce::TemporaryFile temp (file);
            if (! temp.getFile().replaceWithData (bytes.data(), bytes.size()) || ! temp.overwriteTargetFileWithTemporary())
                return juce::Result::fail ("Can't write the analysis to " + file.getFullPathName());

            *result = std::move (analysis);
        }
        catch (const pitchcore::Cancelled&)
        {
            return juce::Result::fail (cancelledMessage);
        }
        catch (const std::exception& ex)
        {
            return juce::Result::fail ("Pitch analysis failed: " + juce::String (ex.what()));
        }

        job.progress = 1.0f;
        return juce::Result::ok();
    };

    auto finished = [weak = juce::WeakReference<PitchService> (this), gen = generation, source, file, result, done] (juce::Result r)
    {
        auto* self = weak.get();
        if (self == nullptr || self->generation != gen || self->session == nullptr)
            return;

        auto& entry = self->entries[source];
        if (r.wasOk())
        {
            entry.analysis = *result;
            entry.error = {};
            self->setPitchCacheProperty (source, ids::analysisFile, self->session->makeRelativePath (file));

            // Renders made from an earlier analysis no longer apply.
            self->setPitchCacheProperty (source, ids::renderedSource, 0);
            self->setPitchCacheProperty (source, ids::renderedEditsHash, juce::String());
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

    e.analyseJob = jobs.run ("Analysing pitch: " + (src.name.isNotEmpty() ? src.name : src.file), std::move (work), std::move (finished));
    sendChangeMessage();
    return e.analyseJob;
   #endif
}

#if FERMATA_HAS_PITCHCORE
std::shared_ptr<const pitchcore::Analysis> PitchService::getAnalysis (Uid source)
{
    if (session == nullptr)
        return nullptr;

    auto& e = entries[source];
    if (e.analysis != nullptr)
        return e.analysis;

    const auto p = session->getPitchState (source);
    if (p.analysisFile.isEmpty())
        return nullptr;

    juce::MemoryBlock data;
    if (! session->resolvePath (p.analysisFile).loadFileAsData (data))
        return nullptr;

    auto analysis = std::make_shared<pitchcore::Analysis>();
    if (! pitchcore::fromBinary (static_cast<const std::uint8_t*> (data.getData()), data.getSize(), *analysis))
        return nullptr;

    // A cache made for different audio (e.g. a replaced file) is ignored.
    const auto src = SourceData::fromTree (session->findSource (source));
    if (analysis->numSamples != src.length || analysis->sampleRate != session->getSampleRate())
        return nullptr;

    e.analysis = std::move (analysis);
    return e.analysis;
}

pitchcore::PitchEdit PitchService::getEdit (Uid source) const
{
    pitchcore::PitchEdit edit;
    if (session == nullptr)
        return edit;

    const auto p = session->getPitchState (source);
    if (p.edits.isNotEmpty())
        pitchcore::fromJson (p.edits.toStdString(), edit);
    edit.enabled = p.enabled;
    return edit;
}

void PitchService::setEdit (Uid source, const pitchcore::PitchEdit& edit, const juce::String& undoName)
{
    if (editOps == nullptr)
        return;
    editOps->setSourcePitch (source, edit.enabled, juce::String::fromUTF8 (pitchcore::toJson (edit).c_str()), undoName);
}
#endif

void PitchService::setEnabled (Uid source, bool enabled)
{
    if (session == nullptr || editOps == nullptr)
        return;
    editOps->setSourcePitch (source, enabled, session->getPitchState (source).edits,
                             enabled ? "Pitch Correction On" : "Pitch Correction Off");
}

//==============================================================================
void PitchService::valueTreePropertyChanged (juce::ValueTree& tree, const juce::Identifier& property)
{
    if (tree.hasType (ids::PITCH) && (property == ids::enabled || property == ids::edits))
        scheduleRender (static_cast<juce::int64> (tree.getParent()[ids::uid]));
}

void PitchService::scheduleRender (Uid source)
{
    if (session == nullptr || source == 0)
        return;

    auto& e = entries[source];
    if (upToDate (session->getPitchState (source), sources) && (e.renderJob == nullptr || e.renderJob->isFinished()))
    {
        e.renderPending = false;
        finishRenderWaiters (source, juce::Result::ok());
        sendChangeMessage();
        return;
    }

    e.renderPending = true;
    startTimer (300); // edits often come in bursts (dragging a note)
    sendChangeMessage();
}

void PitchService::scheduleAllRenders()
{
    if (session == nullptr)
        return;
    for (const auto& src : session->getSources())
        if (src.origin != "rendered")
            if (const auto p = session->getPitchState (src.uid); ! upToDate (p, sources))
                scheduleRender (src.uid);
}

void PitchService::timerCallback()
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

void PitchService::renderNow (Uid source, std::function<void (juce::Result)> done)
{
    auto& e = entries[source];
    if (done)
        e.renderWaiters.push_back (std::move (done));

    if (e.renderJob != nullptr && ! e.renderJob->isFinished())
        e.renderPending = true; // picked up when the running render finishes
    else
        startRender (source);
}

void PitchService::finishRenderWaiters (Uid source, const juce::Result& result)
{
    auto waiters = std::move (entries[source].renderWaiters);
    entries[source].renderWaiters.clear();
    for (auto& w : waiters)
        if (w)
            w (result);
}

void PitchService::startRender (Uid source)
{
    if (session == nullptr)
        return;

    auto& e = entries[source];
    e.renderPending = false;

    const auto p = session->getPitchState (source);
    if (upToDate (p, sources))
    {
        finishRenderWaiters (source, juce::Result::ok());
        sendChangeMessage();
        return;
    }

    const auto hash = PitchState::hashEdits (p.edits);
    if (reuseExistingRender (source, hash))
    {
        finishRenderWaiters (source, juce::Result::ok());
        sendChangeMessage();
        return;
    }

   #if ! FERMATA_HAS_PITCHCORE
    e.error = "Pitch correction isn't part of this build.";
    finishRenderWaiters (source, juce::Result::fail (e.error));
    sendChangeMessage();
   #else
    auto analysis = getAnalysis (source);
    if (analysis == nullptr)
    {
        // Never analysed, or the cache was deleted: analyse first (that schedules the render).
        if (e.analyseJob == nullptr || e.analyseJob->isFinished())
            analyse (source);
        return;
    }

    auto fail = [this, source] (const juce::String& message)
    {
        entries[source].error = message;
        finishRenderWaiters (source, juce::Result::fail (message));
        sendChangeMessage();
    };

    pitchcore::PitchEdit edit;
    std::string parseError;
    if (! pitchcore::fromJson (p.edits.toStdString(), edit, &parseError))
        return fail ("The pitch edits can't be read: " + juce::String (parseError));
    edit.enabled = true;

    auto curve = std::make_shared<pitchcore::CorrectionCurve> (pitchcore::buildCorrectionCurve (*analysis, edit));
    if (curve->isIdentity())
    {
        // Nothing to change (e.g. every note already within tolerance): the original is the result.
        setPitchCacheProperty (source, ids::renderedSource, 0);
        setPitchCacheProperty (source, ids::renderedEditsHash, hash);
        e.error = {};
        finishRenderWaiters (source, juce::Result::ok());
        sendChangeMessage();
        return;
    }

    const auto src = SourceData::fromTree (session->findSource (source));
    auto reader = sources.getReader (source);
    if (reader == nullptr)
        return fail ("The audio file is missing: " + src.file);

    const auto stem = juce::File::createLegalFileName (juce::File::createFileWithoutCheckingPath (src.file).getFileNameWithoutExtension());
    const auto out = renderFolder().getNonexistentChildFile (stem + " pitch " + hash.substring (0, 8), ".wav", false);
    const auto rate = session->getSampleRate();
    const auto channels = src.numChannels;
    const auto length = src.length;
    e.error = {};

    auto work = [reader, analysis, curve, channels, length, rate, out] (Job& job) -> juce::Result
    {
        Channels input, output;
        if (auto r = decode (*reader, channels, length, job, 0.0f, 0.25f, input); r.failed())
            return r;
        output.assign ((size_t) channels, std::vector<float> ((size_t) length));
        const auto in = pointersTo<const float> (input);
        const auto dest = pointersTo<float> (output);

        try
        {
            pitchcore::render (in.data(), channels, *analysis, *curve, 0, length, dest.data(),
                               [&job] (double f)
                               {
                                   job.progress = 0.25f + 0.65f * static_cast<float> (f);
                                   return ! job.cancelRequested.load();
                               });
        }
        catch (const pitchcore::Cancelled&)
        {
            return juce::Result::fail (cancelledMessage);
        }
        catch (const std::exception& ex)
        {
            return juce::Result::fail ("Pitch rendering failed: " + juce::String (ex.what()));
        }

        input.clear();
        if (! writeFloatWav (out, rate, output, length))
        {
            out.deleteFile();
            return juce::Result::fail ("Can't write " + out.getFullPathName());
        }
        job.progress = 1.0f;
        return juce::Result::ok();
    };

    auto finished = [weak = juce::WeakReference<PitchService> (this), gen = generation, source, hash, out,
                     channels, length, rate, name = src.name] (juce::Result r)
    {
        auto* self = weak.get();
        if (self == nullptr || self->generation != gen || self->session == nullptr)
            return;

        auto& entry = self->entries[source];

        if (r.wasOk())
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
            s.setProperty (ids::name, name + " (pitch)", nullptr);
            s.setProperty (ids::renderOf, source, nullptr);
            s.setProperty (ids::editsHash, hash, nullptr);
            s.setProperty (ids::createdAt, juce::Time::getCurrentTime().toISO8601 (true), nullptr);
            self->session->getSourcesTree().appendChild (s, nullptr);

            // The edits may have moved on while this was rendering; it stays cached for undo either way.
            if (PitchState::hashEdits (self->session->getPitchState (source).edits) == hash)
            {
                self->setPitchCacheProperty (source, ids::renderedSource, uid);
                self->setPitchCacheProperty (source, ids::renderedEditsHash, hash);
            }
            self->pruneRenders (source);
            entry.error = {};
        }
        else if (r.getErrorMessage() != cancelledMessage)
        {
            entry.error = r.getErrorMessage();
            self->finishRenderWaiters (source, r);
            self->sendChangeMessage();
            return;
        }

        if (upToDate (self->session->getPitchState (source), self->sources))
            self->finishRenderWaiters (source, juce::Result::ok());
        else if (entry.renderPending || r.wasOk())
            self->startRender (source);
        else
            self->scheduleRender (source);

        self->sendChangeMessage();
    };

    e.renderJob = jobs.run ("Rendering pitch: " + (src.name.isNotEmpty() ? src.name : src.file), std::move (work), std::move (finished));
    sendChangeMessage();
   #endif
}

bool PitchService::reuseExistingRender (Uid source, const juce::String& editsHash)
{
    for (const auto& child : session->getSourcesTree())
    {
        if (static_cast<juce::int64> (child.getProperty (ids::renderOf, 0)) != source || child[ids::editsHash].toString() != editsHash)
            continue;

        const auto uid = static_cast<Uid> (static_cast<juce::int64> (child[ids::uid]));
        if (sources.getReader (uid) == nullptr)
            continue;

        setPitchCacheProperty (source, ids::renderedSource, uid);
        setPitchCacheProperty (source, ids::renderedEditsHash, editsHash);
        entries[source].error = {};
        return true;
    }
    return false;
}

void PitchService::pruneRenders (Uid source, bool removeAll)
{
    const auto current = session->getPitchState (source).renderedSource;
    std::vector<juce::ValueTree> renders;
    for (const auto& child : session->getSourcesTree())
        if (static_cast<juce::int64> (child.getProperty (ids::renderOf, 0)) == source)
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

void PitchService::removeUnusedRenders()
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
