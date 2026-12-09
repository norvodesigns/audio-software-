// The Practice workspace side of WorkspaceShellModel (see the class comment in the header).

#include "WorkspaceShellModel.h"
#include "TakeWaveform.h"

#include <algorithm>
#include <map>

namespace fermata::ui
{

namespace
{
    const juce::String dot (juce::CharPointer_UTF8 (" \xc2\xb7 "));

   #if FERMATA_HAS_PRACTICECORE
    Intonation toIntonation (pitchcore::Severity s) noexcept
    {
        switch (s)
        {
            case pitchcore::Severity::InTune:     return Intonation::inTune;
            case pitchcore::Severity::Noticeable: return Intonation::noticeable;
            case pitchcore::Severity::ClearlyOut: return Intonation::clearlyOut;
            case pitchcore::Severity::Uncertain:  break;
        }

        return Intonation::uncertain;
    }

    juce::String str (const std::string& s) { return juce::String::fromUTF8 (s.c_str()); }

    /** "earlier today", "yesterday", "3 days ago", "a week ago", "5 weeks ago". */
    juce::String whenText (juce::Time then, juce::Time now)
    {
        const auto days = (int) std::floor ((now - then).inDays());

        if (days <= 0)  return "earlier today";
        if (days == 1)  return "yesterday";
        if (days < 7)   return juce::String (days) + " days ago";
        if (days < 14)  return "a week ago";
        return juce::String (days / 7) + " weeks ago";
    }
   #endif
}

//==============================================================================
std::vector<WorkspaceShellModel::PracticeTake> WorkspaceShellModel::practiceTakes() const
{
    ensureComp();
    std::vector<PracticeTake> result;

    for (const auto& slot : compTakes)
    {
        PracticeTake t;
        t.take = slot.take;
        t.track = slot.track;
        t.clips = slot.clips;

        SampleTime longest = -1;
        for (const auto& c : slot.clips)
            if (c.length > longest)
            {
                longest = c.length;
                t.source = c.source;
            }

        if (t.source != 0)
            result.push_back (std::move (t));
    }

    std::reverse (result.begin(), result.end());   // newest first
    return result;
}

std::optional<WorkspaceShellModel::PracticeTake> WorkspaceShellModel::shownPracticeTake() const
{
    const auto takes = practiceTakes();
    if (takes.empty())
        return std::nullopt;

    for (const auto& t : takes)
        if (t.take == practiceTakeChoice)
            return t;

    return takes.front();
}

juce::Range<juce::int64> WorkspaceShellModel::toTimeline (const PracticeTake& take, juce::int64 sourceStart, juce::int64 sourceEnd) const
{
    for (const auto& c : take.clips)
    {
        if (c.source != take.source)
            continue;

        const auto start = c.start + (sourceStart - c.offset);
        const auto end = c.start + (sourceEnd - c.offset);

        if (end > c.start && start < c.end())
            return { juce::jmax (c.start, start), juce::jmin (c.end(), end) };
    }

    return {};
}

int WorkspaceShellModel::getNumPracticeTakes() const
{
    return (int) practiceTakes().size();
}

juce::String WorkspaceShellModel::getPracticeTakeName (int index) const
{
    const auto takes = practiceTakes();
    if (! juce::isPositiveAndBelow (index, (int) takes.size()))
        return {};

    const auto take = takes[(size_t) index].take;
    auto name = "Take " + juce::String (take) + dot + takeDurationText (take);
    if (const auto file = importedTakeName (take); file.isNotEmpty())
        name << dot << "from " << file;
    return name;
}

int WorkspaceShellModel::getPracticeTake() const
{
    const auto takes = practiceTakes();
    const auto shown = shownPracticeTake();

    for (size_t i = 0; i < takes.size(); ++i)
        if (shown.has_value() && takes[i].take == shown->take)
            return (int) i;

    return -1;
}

void WorkspaceShellModel::setPracticeTake (int index)
{
    const auto takes = practiceTakes();
    const auto choice = juce::isPositiveAndBelow (index, (int) takes.size()) && index > 0 ? takes[(size_t) index].take : 0;

    if (choice != practiceTakeChoice)
    {
        practiceTakeChoice = choice;
        ++practiceVersion;
    }
}

//==============================================================================
PracticeStatus WorkspaceShellModel::getPracticeStatus() const
{
    if (! PracticeService::isAvailable())
        return PracticeStatus::unavailable;

   #if FERMATA_HAS_PRACTICECORE
    auto& practice = workspace.getPractice();

    if (practice.getScoreFile() == juce::File())
        return PracticeStatus::noScore;
    if (practice.getScore() == nullptr)
        return PracticeStatus::scoreUnreadable;

    const auto take = shownPracticeTake();
    if (! take.has_value())
        return PracticeStatus::noTake;
    if (practice.isAnalysing (take->source))
        return PracticeStatus::analysing;
    if (practiceErrors.count (take->source) > 0)
        return PracticeStatus::failed;

    const auto report = practice.getReport (take->source);
    if (report == nullptr || std::abs (report->summary.nominalReferenceHz - practice.getReferenceHz()) > 0.01)
        return PracticeStatus::notAnalysed;   // never analysed, or judged from another reference A

    return PracticeStatus::ready;
   #else
    return PracticeStatus::unavailable;
   #endif
}

juce::String WorkspaceShellModel::getPracticeError() const
{
   #if FERMATA_HAS_PRACTICECORE
    auto& practice = workspace.getPractice();
    const auto file = practice.getScoreFile();

    if (file != juce::File() && practice.getScore() == nullptr)
        return file.existsAsFile() ? "Fermata couldn't read " + file.getFileName() + ". Export it again as MusicXML and import that."
                                   : "The score file is missing: " + file.getFullPathName();

    if (const auto take = shownPracticeTake())
        if (auto it = practiceErrors.find (take->source); it != practiceErrors.end())
            return it->second;
   #endif

    return {};
}

juce::Result WorkspaceShellModel::importScore (const juce::File& file)
{
    if (! sessionHasFile())
        return juce::Result::fail ("Save the session first, so the score can be kept in its project folder.");

    auto result = workspace.getPractice().importScore (file);

    if (result.wasOk())
    {
        practiceErrors.clear();
        ++practiceVersion;
    }

    return result;
}

juce::String WorkspaceShellModel::getScoreTitle() const
{
   #if FERMATA_HAS_PRACTICECORE
    if (auto score = workspace.getPractice().getScore())
    {
        auto title = str (score->title);
        if (title.isEmpty())
            title = str (score->movement);
        if (title.isNotEmpty())
            return title;
    }
   #endif

    return workspace.getPractice().getScoreFile().getFileNameWithoutExtension();
}

juce::String WorkspaceShellModel::getScoreFileName() const
{
    return workspace.getPractice().getScoreFile().getFileName();
}

int WorkspaceShellModel::getScorePageCount() const
{
   #if FERMATA_HAS_PRACTICECORE
    if (auto score = workspace.getPractice().getScore())
        return juce::jmax (1, score->pageCount);
   #endif

    return 0;
}

std::vector<ScoreMeasureView> WorkspaceShellModel::getScoreMeasures() const
{
    std::vector<ScoreMeasureView> result;

   #if FERMATA_HAS_PRACTICECORE
    auto& practice = workspace.getPractice();
    auto score = practice.getScore();
    if (score == nullptr)
        return result;

    std::shared_ptr<const practicecore::PracticeReport> report;
    if (const auto take = shownPracticeTake())
        report = practice.getReport (take->source);

    for (const auto& m : score->measures)
    {
        ScoreMeasureView v;
        v.index = m.index;
        v.number = str (m.number);
        v.page = m.page;
        v.system = m.system;
        v.startQ = m.startQ;
        v.lengthQ = m.lengthQ;
        v.keyFifths = m.key.fifths;
        v.beats = m.time.beats;
        v.beatType = m.time.beatType;
        v.widthTenths = m.widthTenths;

        if (report != nullptr && juce::isPositiveAndBelow (m.index, (int) report->alignment.measureConfidence.size()))
            v.confidence = report->alignment.measureConfidence[(size_t) m.index];

        result.push_back (v);
    }
   #endif

    return result;
}

std::vector<ScoreNoteView> WorkspaceShellModel::getScoreNotes() const
{
    std::vector<ScoreNoteView> result;

   #if FERMATA_HAS_PRACTICECORE
    auto& practice = workspace.getPractice();
    auto score = practice.getScore();
    if (score == nullptr)
        return result;

    const auto shown = shownPracticeTake();
    std::shared_ptr<const practicecore::PracticeReport> report;
    if (shown.has_value())
        report = practice.getReport (shown->source);

    const auto part = report != nullptr ? report->part : score->defaultPart();

    // Each written note's latest performance, and the most important finding it belongs to
    std::map<int, const practicecore::PerformedNote*> latest;
    std::map<int, int> played;
    std::map<int, juce::String> detail;

    if (report != nullptr)
    {
        for (const auto& pn : report->notes)
        {
            if (pn.scoreNote < 0)
                continue;

            if (! pn.missed)
                ++played[pn.scoreNote];

            auto& slot = latest[pn.scoreNote];
            if (slot == nullptr || (slot->missed && ! pn.missed) || (! pn.missed && pn.start > slot->start))
                slot = &pn;
        }

        for (const auto& f : report->findings)
        {
            if (f.kind == "global-offset")
                continue;

            for (auto id : f.notes)
                if (juce::isPositiveAndBelow (id, (int) report->notes.size()))
                    if (const auto sn = report->notes[(size_t) id].scoreNote; sn >= 0 && detail.count (sn) == 0)
                        detail[sn] = str (f.title);
        }
    }

    for (const auto& n : score->notes)
    {
        if (n.part != part)
            continue;

        ScoreNoteView v;
        v.index = n.index;
        v.measure = n.measure;
        v.onsetQ = n.onsetQ;
        v.durationQ = n.durationQ;
        v.step = n.written.step;
        v.alter = n.written.alter;
        v.octave = n.written.octave;
        v.grace = n.grace;
        v.tieContinuation = n.tieContinuation;
        v.defaultX = n.defaultX;
        v.hasLayout = n.hasLayout;

        if (auto it = latest.find (n.index); it != latest.end())
        {
            const auto& pn = *it->second;
            v.timesPlayed = played[n.index];
            v.missed = pn.missed;
            v.wrongNote = pn.wrongNote;
            v.judged = pn.judged();
            v.deviationCents = pn.deviationCents;
            v.intonation = v.judged ? toIntonation (pn.severity) : Intonation::uncertain;
            v.possiblyExpressive = pn.possiblyExpressive;
            v.detail = detail[n.index];

            if (! pn.missed && shown.has_value())
                v.audio = toTimeline (*shown, pn.start, pn.end);
        }

        result.push_back (v);
    }
   #endif

    return result;
}

//==============================================================================
void WorkspaceShellModel::analysePracticeTake()
{
    const auto take = shownPracticeTake();
    if (! take.has_value())
        return;

    if (! sessionHasFile())
    {
        if (showError != nullptr)
            showError ("Save the session first", "Practice reports are kept in the project folder, so save the session before analysing.");
        return;
    }

    const auto source = take->source;
    practiceErrors.erase (source);

    // The result can arrive after this adapter has gone (the app quitting mid-analysis).
    std::weak_ptr<int> alive = lifetime;

    practiceJob = workspace.getPractice().analyseTake (source, [this, source, alive] (juce::Result r)
    {
        if (alive.expired())
            return;

        if (r.failed() && r.getErrorMessage() != "Cancelled")
            practiceErrors[source] = r.getErrorMessage();

        ++practiceVersion;
    });

    ++practiceVersion;
}

float WorkspaceShellModel::getPracticeProgress() const
{
    return practiceJob != nullptr && ! practiceJob->isFinished() ? juce::jlimit (0.0f, 1.0f, practiceJob->getProgress()) : 0.0f;
}

PracticeSummaryView WorkspaceShellModel::getPracticeSummary() const
{
    PracticeSummaryView v;

   #if FERMATA_HAS_PRACTICECORE
    auto& practice = workspace.getPractice();
    const auto take = shownPracticeTake();
    const auto report = take.has_value() ? practice.getReport (take->source) : nullptr;
    v.nominalReferenceHz = practice.getReferenceHz();

    if (report == nullptr)
        return v;

    const auto& s = report->summary;
    v.title = str (s.title);
    v.keyName = str (s.keyName);
    v.notesInScore = s.notesInScore;
    v.notesPlayed = s.notesPlayed;
    v.notesJudged = s.notesJudged;
    v.wrongNotes = s.wrongNotes;
    v.missedNotes = s.missedNotes;
    v.passes = s.passes;
    v.shareWithin10 = s.shareWithin10;
    v.estimatedReferenceHz = s.estimatedReferenceHz;
    v.nominalReferenceHz = s.nominalReferenceHz;
    v.durationSeconds = s.durationSeconds;
    v.inTune = s.inTune;
    v.noticeable = s.noticeable;
    v.clearlyOut = s.clearlyOut;

    // An earlier session of the same piece, from the history (at least an hour before the latest entry)
    juce::StringArray lines;
    practice.getHistoryFile().readLines (lines);
    std::vector<std::pair<juce::Time, double>> entries;

    for (const auto& line : lines)
    {
        const auto json = juce::JSON::parse (line);
        const auto summary = json.getProperty ("summary", {});
        if (summary.getProperty ("title", {}).toString() != v.title || (int) summary.getProperty ("notesJudged", 0) <= 0)
            continue;

        entries.push_back ({ juce::Time::fromISO8601 (json.getProperty ("time", {}).toString()),
                             (double) summary.getProperty ("shareWithin10", 0.0) });
    }

    std::sort (entries.begin(), entries.end(), [] (const auto& a, const auto& b) { return a.first < b.first; });

    for (size_t i = entries.size() > 8 ? entries.size() - 8 : 0; i < entries.size(); ++i)
        v.recentShares.push_back (entries[i].second);

    if (! entries.empty())
    {
        const auto latest = entries.back().first;

        for (auto it = entries.rbegin(); it != entries.rend(); ++it)
            if ((latest - it->first).inHours() >= 1.0)
            {
                v.previousShareWithin10 = it->second;
                v.previousWhen = whenText (it->first, juce::Time::getCurrentTime());
                break;
            }
    }
   #endif

    return v;
}

std::vector<PracticeFindingView> WorkspaceShellModel::getPracticeFindings() const
{
    std::vector<PracticeFindingView> result;

   #if FERMATA_HAS_PRACTICECORE
    const auto take = shownPracticeTake();
    const auto report = take.has_value() ? workspace.getPractice().getReport (take->source) : nullptr;
    if (report == nullptr)
        return result;

    for (const auto& f : report->findings)
    {
        PracticeFindingView v;
        v.kind = str (f.kind);
        v.title = str (f.title);
        v.evidence = str (f.evidence);
        v.action = str (f.action);
        v.meanCents = f.meanCents;
        v.count = f.count;
        v.loopFrom = f.loopFromMeasure;
        v.loopTo = f.loopToMeasure;
        v.loopLabel = str (f.loopLabel);
        v.possiblyExpressive = f.possiblyExpressive;
        v.informational = f.kind == "global-offset";

        for (auto id : f.notes)
            if (juce::isPositiveAndBelow (id, (int) report->notes.size()) && report->notes[(size_t) id].scoreNote >= 0)
                v.scoreNotes.push_back (report->notes[(size_t) id].scoreNote);

        result.push_back (std::move (v));
    }
   #endif

    return result;
}

juce::String WorkspaceShellModel::getCoachingText() const
{
   #if FERMATA_HAS_PRACTICECORE
    const auto take = shownPracticeTake();
    if (const auto report = take.has_value() ? workspace.getPractice().getReport (take->source) : nullptr)
        return str (practicecore::coachingText (*report));
   #endif

    return {};
}

double WorkspaceShellModel::getPracticeReferenceHz() const
{
    return workspace.getPractice().getReferenceHz();
}

void WorkspaceShellModel::setPracticeReferenceHz (double hz)
{
    workspace.getPractice().setReferenceHz (hz);
    ++practiceVersion;
}

//==============================================================================
juce::Range<juce::int64> WorkspaceShellModel::getScoreNoteAudio (int scoreNote) const
{
   #if FERMATA_HAS_PRACTICECORE
    const auto take = shownPracticeTake();
    const auto report = take.has_value() ? workspace.getPractice().getReport (take->source) : nullptr;
    if (report == nullptr)
        return {};

    const practicecore::PerformedNote* best = nullptr;
    for (const auto& pn : report->notes)
        if (pn.scoreNote == scoreNote && ! pn.missed && (best == nullptr || pn.start > best->start))
            best = &pn;

    if (best != nullptr)
        return toTimeline (*take, best->start, best->end);
   #else
    juce::ignoreUnused (scoreNote);
   #endif

    return {};
}

juce::Range<juce::int64> WorkspaceShellModel::getBarsAudio (int fromMeasure, int toMeasure) const
{
   #if FERMATA_HAS_PRACTICECORE
    const auto take = shownPracticeTake();
    const auto report = take.has_value() ? workspace.getPractice().getReport (take->source) : nullptr;
    if (report == nullptr)
        return {};

    // The latest pass that played any of these bars, over just those bars
    int pass = -1;
    for (const auto& pn : report->notes)
        if (! pn.missed && pn.measure >= fromMeasure && pn.measure <= toMeasure)
            pass = juce::jmax (pass, pn.pass);

    pitchcore::SampleIndex start = -1, end = -1;
    for (const auto& pn : report->notes)
        if (! pn.missed && pn.pass == pass && pn.measure >= fromMeasure && pn.measure <= toMeasure)
        {
            start = start < 0 ? pn.start : juce::jmin (start, pn.start);
            end = juce::jmax (end, pn.end);
        }

    if (start >= 0 && end > start)
        return toTimeline (*take, start, end);
   #else
    juce::ignoreUnused (fromMeasure, toMeasure);
   #endif

    return {};
}

void WorkspaceShellModel::playPracticeTake (juce::int64 start, juce::int64 loopEnd)
{
    const auto take = shownPracticeTake();
    if (! take.has_value() || engine().isRecording())
        return;

    if (engine().isPlaying())
        perform (TransportCommand::stop);

    engine().setPosition (juce::jmax ((juce::int64) 0, start));
    auditionTake (take->take);   // hear the take itself, whatever the comp uses there
    engine().setLoop (loopEnd > start, start, juce::jmax (start, loopEnd));
    practicePlayback = true;
    perform (TransportCommand::play);
}

void WorkspaceShellModel::endPracticePlayback()
{
    if (! practicePlayback)
        return;

    practicePlayback = false;

    if (engine().isRecording())
        return;

    if (engine().isPlaying())
        perform (TransportCommand::stop);

    clearAudition();
    engine().setLoop (false, engine().getLoopStart(), engine().getLoopEnd());
}

} // namespace fermata::ui
