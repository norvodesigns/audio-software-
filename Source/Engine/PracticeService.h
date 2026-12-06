#pragma once

#include <functional>
#include <map>
#include <memory>

#include "JobQueue.h"
#include "PitchService.h"
#include "Session.h"
#include "SourceManager.h"

#if FERMATA_HAS_PRACTICECORE
 #include <practicecore/MusicXml.h>
 #include <practicecore/Practice.h>
 #include <practicecore/Report.h>
#endif

namespace fermata
{

/**
    The Practice view's engine side, built on practicecore: the project's score, and intonation
    reports of takes played against it. Message thread API; analysis runs on the JobQueue.

    - importScore() copies a MusicXML (.musicxml, .xml) or .mxl file into <Project>/Scores and makes
      it the project's score (stored as a relative path in the session's PRACTICE node).
    - analyseTake() aligns a take with the score and judges each note's intonation against the
      reference A (getReferenceHz(), 441 Hz unless changed). It reuses the take's pitch analysis
      when the Pitch page already made one. The report is kept in memory, written to
      <Project>/Practice/<score>/<take>-<uid>.json (read back after reopening), and a summary line is appended to
      <Project>/Practice/history.jsonl.
    - getPitchSuggestions() gives the per-note arrows for the Pitch page.

    Without practicecore in the build, isAvailable() is false and the calls fail politely.
*/
class PracticeService : public juce::ChangeBroadcaster
{
public:
    PracticeService (SourceManager& sources, JobQueue& jobs, PitchService& pitch);
    ~PracticeService() override;

    static constexpr bool isAvailable() noexcept
    {
       #if FERMATA_HAS_PRACTICECORE
        return true;
       #else
        return false;
       #endif
    }

    void setSession (Session* session);

    //==============================================================================
    /** Imports a score into the project (the session must have been saved). */
    juce::Result importScore (const juce::File& musicXmlFile);

    /** The project's score file (invalid if none). */
    juce::File getScoreFile() const;

    /** Nominal A4 for judging intonation. Stored with the session; not undoable. */
    double getReferenceHz() const;
    void setReferenceHz (double hz);

    //==============================================================================
    /** Analyses a take against the score. */
    std::shared_ptr<Job> analyseTake (Uid source, std::function<void (juce::Result)> done = {});

    bool isAnalysing (Uid source) const;

    juce::File getReportFile (Uid source) const;
    juce::File getHistoryFile() const;

   #if FERMATA_HAS_PRACTICECORE
    /** The parsed score (loaded on first use). nullptr if there is none or it can't be read. */
    std::shared_ptr<const practicecore::Score> getScore();

    /** The latest report for a take: from this session's analysis, or read back from the saved
        JSON after the project is reopened. nullptr if the take hasn't been analysed. */
    std::shared_ptr<const practicecore::PracticeReport> getReport (Uid source);

    /** Per-note intonation arrows for the Pitch page. */
    std::vector<practicecore::PitchSuggestion> getPitchSuggestions (Uid source);
   #endif

private:
    juce::ValueTree practiceNode();

    SourceManager& sources;
    JobQueue& jobs;
    PitchService& pitch;
    Session* session = nullptr;
    int generation = 0;
    std::map<Uid, std::shared_ptr<Job>> running;

   #if FERMATA_HAS_PRACTICECORE
    std::shared_ptr<const practicecore::Score> score;
    juce::String scorePath; // the scoreFile the cached score came from
    std::map<Uid, std::shared_ptr<const practicecore::PracticeReport>> reports;
   #endif

    JUCE_DECLARE_WEAK_REFERENCEABLE (PracticeService)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (PracticeService)
};

} // namespace fermata
