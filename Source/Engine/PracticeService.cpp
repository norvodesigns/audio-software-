#include "PracticeService.h"
#include "MonoDecode.h"

namespace fermata
{

namespace
{
    constexpr double defaultReferenceHz = 441.0;
    const juce::String cancelledMessage { "Cancelled" };

    bool writeAtomically (const juce::File& file, const std::string& text)
    {
        if (! file.getParentDirectory().createDirectory())
            return false;
        juce::TemporaryFile temp (file);
        return temp.getFile().replaceWithData (text.data(), text.size()) && temp.overwriteTargetFileWithTemporary();
    }
}

PracticeService::PracticeService (SourceManager& s, JobQueue& j, PitchService& p) : sources (s), jobs (j), pitch (p) {}

PracticeService::~PracticeService()
{
    setSession (nullptr);
}

void PracticeService::setSession (Session* newSession)
{
    for (auto& [uid, job] : running)
        job->cancel();
    running.clear();

   #if FERMATA_HAS_PRACTICECORE
    score.reset();
    scorePath = {};
    reports.clear();
   #endif

    ++generation;
    session = newSession;
    sendChangeMessage();
}

juce::ValueTree PracticeService::practiceNode()
{
    // Settings, not edits: never in the undo history.
    return session->getState().getOrCreateChildWithName (ids::PRACTICE, nullptr);
}

juce::File PracticeService::getScoreFile() const
{
    if (session == nullptr)
        return {};
    const auto path = session->getState().getChildWithName (ids::PRACTICE)[ids::scoreFile].toString();
    return path.isEmpty() ? juce::File() : session->resolvePath (path);
}

double PracticeService::getReferenceHz() const
{
    if (session == nullptr)
        return defaultReferenceHz;
    const double hz = session->getState().getChildWithName (ids::PRACTICE).getProperty (ids::referenceHz, defaultReferenceHz);
    return hz > 0 ? hz : defaultReferenceHz;
}

void PracticeService::setReferenceHz (double hz)
{
    if (session == nullptr || hz < 380.0 || hz > 480.0)
        return;
    practiceNode().setProperty (ids::referenceHz, hz, nullptr);
    sendChangeMessage();
}

juce::File PracticeService::getReportFile (Uid source) const
{
    // Reports are filed per score, so importing a different score never shows stale reports.
    const auto scoreFile = getScoreFile();
    if (session == nullptr || session->getPracticeFolder() == juce::File() || scoreFile == juce::File())
        return {};
    const auto src = SourceData::fromTree (session->findSource (source));
    const auto stem = juce::File::createLegalFileName (juce::File::createFileWithoutCheckingPath (src.file).getFileNameWithoutExtension());
    return session->getPracticeFolder()
               .getChildFile (juce::File::createLegalFileName (scoreFile.getFileNameWithoutExtension()))
               .getChildFile (stem + "-" + juce::String (source) + ".json");
}

juce::File PracticeService::getHistoryFile() const
{
    if (session == nullptr || session->getPracticeFolder() == juce::File())
        return {};
    return session->getPracticeFolder().getChildFile ("history.jsonl");
}

bool PracticeService::isAnalysing (Uid source) const
{
    auto it = running.find (source);
    return it != running.end() && ! it->second->isFinished();
}

//==============================================================================
juce::Result PracticeService::importScore (const juce::File& file)
{
   #if ! FERMATA_HAS_PRACTICECORE
    juce::ignoreUnused (file);
    return juce::Result::fail ("The Practice view isn't part of this build.");
   #else
    if (session == nullptr || session->getFile() == juce::File())
        return juce::Result::fail ("Save the session first, so the score has a project folder.");

    // Read through JUCE so paths with accents work on Windows too.
    juce::MemoryBlock bytes;
    if (! file.loadFileAsData (bytes))
        return juce::Result::fail ("Can't read " + file.getFullPathName());

    auto imported = practicecore::importMusicXmlBytes (std::string (static_cast<const char*> (bytes.getData()), bytes.getSize()));
    if (! imported.ok)
        return juce::Result::fail ("This score can't be read: " + juce::String (imported.error));

    // Keep a copy inside the project so it travels with it.
    const auto folder = session->getScoresFolder();
    if (auto r = folder.createDirectory(); r.failed())
        return r;

    auto target = folder.getChildFile (file.getFileName());
    if (file.getParentDirectory() != folder)
    {
        if (target.existsAsFile())
            target = folder.getNonexistentChildFile (file.getFileNameWithoutExtension(), file.getFileExtension(), false);
        if (! file.copyFileTo (target))
            return juce::Result::fail ("Can't copy the score into " + folder.getFullPathName());
    }
    else
    {
        target = file;
    }

    const auto relative = session->makeRelativePath (target);
    practiceNode().setProperty (ids::scoreFile, relative, nullptr);
    score = std::make_shared<const practicecore::Score> (std::move (imported.score));
    scorePath = relative;
    reports.clear(); // reports belong to the previous score
    sendChangeMessage();
    return juce::Result::ok();
   #endif
}

#if FERMATA_HAS_PRACTICECORE
std::shared_ptr<const practicecore::Score> PracticeService::getScore()
{
    if (session == nullptr)
        return nullptr;

    const auto path = session->getState().getChildWithName (ids::PRACTICE)[ids::scoreFile].toString();
    if (path.isEmpty())
        return nullptr;
    if (score != nullptr && path == scorePath)
        return score;

    juce::MemoryBlock bytes;
    if (! session->resolvePath (path).loadFileAsData (bytes))
        return nullptr;

    auto imported = practicecore::importMusicXmlBytes (std::string (static_cast<const char*> (bytes.getData()), bytes.getSize()));
    if (! imported.ok)
        return nullptr;

    score = std::make_shared<const practicecore::Score> (std::move (imported.score));
    scorePath = path;
    return score;
}

std::shared_ptr<const practicecore::PracticeReport> PracticeService::getReport (Uid source)
{
    if (auto it = reports.find (source); it != reports.end())
        return it->second;

    if (isAnalysing (source))
        return nullptr;

    // Saved by an earlier session. A file this version can't read means re-analysing.
    const auto file = getReportFile (source);
    if (file == juce::File() || ! file.existsAsFile())
        return nullptr;

    auto report = std::make_shared<practicecore::PracticeReport>();
    if (! practicecore::reportFromJson (file.loadFileAsString().toStdString(), *report))
        return nullptr;

    reports[source] = report;
    return report;
}

std::vector<practicecore::PitchSuggestion> PracticeService::getPitchSuggestions (Uid source)
{
    if (auto report = getReport (source))
        return practicecore::pitchSuggestions (*report);
    return {};
}
#endif

//==============================================================================
std::shared_ptr<Job> PracticeService::analyseTake (Uid source, std::function<void (juce::Result)> done)
{
    auto fail = [&done] (const juce::String& message) -> std::shared_ptr<Job>
    {
        if (done)
            done (juce::Result::fail (message));
        return nullptr;
    };

   #if ! FERMATA_HAS_PRACTICECORE
    juce::ignoreUnused (source);
    return fail ("The Practice view isn't part of this build.");
   #else
    if (session == nullptr || session->getFile() == juce::File())
        return fail ("Save the session first.");

    auto theScore = getScore();
    if (theScore == nullptr)
        return fail ("Import the score (MusicXML) first.");

    const auto src = SourceData::fromTree (session->findSource (source));
    if (src.uid == 0 || src.length <= 0)
        return fail ("That take is no longer in the session.");

    auto reader = sources.getReader (source);
    if (reader == nullptr)
        return fail ("The audio file is missing: " + src.file);

    if (auto it = running.find (source); it != running.end())
        it->second->cancel();

    practicecore::PracticeOptions options;
    options.referenceHz = getReferenceHz();

    // Reuse the Pitch page's analysis of this take when there is one (most of the work).
    std::shared_ptr<const pitchcore::Analysis> existing;
    if (pitch.getState (source) == PitchService::State::analysed || pitch.getState (source) == PitchService::State::rendering)
        existing = pitch.getAnalysis (source);

    const auto reportFile = getReportFile (source);
    const auto historyFile = getHistoryFile();
    const auto rate = session->getSampleRate();
    const auto channels = src.numChannels;
    const auto length = src.length;
    auto result = std::make_shared<std::shared_ptr<const practicecore::PracticeReport>>();

    auto work = [reader, theScore, options, existing, reportFile, historyFile, rate, channels, length, result] (Job& job) -> juce::Result
    {
        std::vector<float> mono;
        if (! decodeMonoAverage (*reader, channels, length, mono, &job.cancelRequested, &job.progress, 0.0f, 0.1f))
            return juce::Result::fail (cancelledMessage);

        try
        {
            const float* ptr = mono.data();
            auto report = std::make_shared<practicecore::PracticeReport> (
                practicecore::analysePractice (&ptr, 1, length, rate, *theScore, options, existing.get(),
                                               [&job] (double f)
                                               {
                                                   job.progress = 0.1f + 0.85f * static_cast<float> (f);
                                                   return ! job.cancelRequested.load();
                                               }));
            mono = {};

            if (! writeAtomically (reportFile, practicecore::toJson (*report, *theScore)))
                return juce::Result::fail ("Can't write " + reportFile.getFullPathName());

            const auto line = practicecore::historyEntryJson (*report, juce::Time::getCurrentTime().toISO8601 (true).toStdString()) + "\n";
            juce::FileOutputStream history (historyFile); // appends
            if (history.failedToOpen() || ! history.write (line.data(), line.size()))
                return juce::Result::fail ("Can't write " + historyFile.getFullPathName());

            *result = std::move (report);
        }
        catch (const pitchcore::Cancelled&)
        {
            return juce::Result::fail (cancelledMessage);
        }
        catch (const std::exception& ex)
        {
            return juce::Result::fail ("Practice analysis failed: " + juce::String (ex.what()));
        }

        job.progress = 1.0f;
        return juce::Result::ok();
    };

    auto finished = [weak = juce::WeakReference<PracticeService> (this), gen = generation, source, result, done] (juce::Result r)
    {
        auto* self = weak.get();
        if (self == nullptr || self->generation != gen)
            return;
        if (r.wasOk())
            self->reports[source] = *result;
        self->sendChangeMessage();
        if (done)
            done (r);
    };

    auto job = jobs.run ("Practice analysis: " + (src.name.isNotEmpty() ? src.name : src.file), std::move (work), std::move (finished));
    running[source] = job;
    sendChangeMessage();
    return job;
   #endif
}

} // namespace fermata
