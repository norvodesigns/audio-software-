#pragma once

#include "PitchModel.h"

/*  What the Practice workspace needs: the score of the piece (bars and written notes, for
    drawing it), the takes you practised, and for the take shown, how each written note was
    played, a summary and the findings ("F# runs sharp on page 5") with what to practise.

    Intonation uses the same rule and colours as the Pitch workspace. Positions in the score
    are in quarter notes from the beginning, written order (each bar once).
*/
namespace fermata::ui
{

enum class PracticeStatus
{
    unavailable,       // the Practice view isn't part of this build
    noScore,           // import a MusicXML score first
    scoreUnreadable,   // see getPracticeError()
    noTake,            // nothing recorded yet
    notAnalysed,
    analysing,
    ready,
    failed             // see getPracticeError()
};

struct ScoreMeasureView
{
    int index = 0;
    juce::String number;          // printed bar number ("12", "12a")
    int page = 1, system = 1;     // from the score's layout (1-based)
    double startQ = 0.0, lengthQ = 0.0;
    int keyFifths = 0;            // sharps positive, flats negative
    int beats = 4, beatType = 4;
    double widthTenths = 0.0;     // 0 if the file has no layout
    float confidence = -1.0f;     // how surely the take played this bar; -1 = not played
};

struct ScoreNoteView
{
    int index = 0;                // the score's note index
    int measure = 0;
    double onsetQ = 0.0, durationQ = 0.0;
    char step = 'C';              // as written
    int alter = 0, octave = 4;
    bool grace = false;
    bool tieContinuation = false; // continues a tie (drawn, not played again)
    double defaultX = 0.0;        // layout x within the bar (tenths), if the file has layout
    bool hasLayout = false;

    // How it was played in the take shown (its latest performance)
    int timesPlayed = 0;
    bool wrongNote = false, missed = false, judged = false;
    double deviationCents = 0.0;  // + sharp
    Intonation intonation = Intonation::uncertain;
    bool possiblyExpressive = false;
    juce::String detail;          // the finding this note belongs to, e.g. "F# runs sharp on page 5"
    juce::Range<juce::int64> audio;   // where the take played it (timeline samples), empty if it didn't
};

struct PracticeFindingView
{
    juce::String kind, title, evidence, action;
    double meanCents = 0.0;       // + sharp
    int count = 0;
    std::vector<int> scoreNotes;  // the notes behind it
    int loopFrom = -1, loopTo = -1;   // bar indices to loop
    juce::String loopLabel;       // "bars 138-146"
    bool possiblyExpressive = false;  // fits a legitimate expressive intonation; not counted
    bool informational = false;   // "you tuned to about A = 443": context, not a problem
};

struct PracticeSummaryView
{
    juce::String title, keyName;
    int notesInScore = 0, notesPlayed = 0;
    int notesJudged = 0, wrongNotes = 0, missedNotes = 0, passes = 0;
    double shareWithin10 = 0.0;           // 0..1 of judged notes within 10 cents
    double previousShareWithin10 = -1.0;  // an earlier session of this piece, -1 if none
    juce::String previousWhen;            // "yesterday", "a week ago"
    std::vector<double> recentShares;     // the last sessions of this piece (oldest first, this one last)
    double estimatedReferenceHz = 0.0;    // the A the player tuned to
    double nominalReferenceHz = 441.0;
    double durationSeconds = 0.0;
    int inTune = 0, noticeable = 0, clearlyOut = 0;
};

//==============================================================================
class PracticeModel
{
public:
    virtual ~PracticeModel() = default;

    /** Changes whenever the score, the take shown or its report changes. */
    virtual juce::uint32 getPracticeVersion() const = 0;
    virtual PracticeStatus getPracticeStatus() const = 0;
    virtual juce::String getPracticeError() const = 0;

    // Score
    virtual juce::Result importScore (const juce::File&) = 0;
    virtual juce::String getScoreTitle() const = 0;      // "Chaconne", or the file's name
    virtual juce::String getScoreFileName() const = 0;   // "Chaconne.musicxml"
    virtual int getScorePageCount() const = 0;
    virtual std::vector<ScoreMeasureView> getScoreMeasures() const = 0;
    virtual std::vector<ScoreNoteView> getScoreNotes() const = 0;

    // Takes, newest first ("Take 7", detail "4:06 · 18:42")
    virtual int getNumPracticeTakes() const = 0;
    virtual juce::String getPracticeTakeName (int) const = 0;
    virtual int getPracticeTake() const = 0;
    virtual void setPracticeTake (int) = 0;
    virtual void analysePracticeTake() = 0;
    virtual float getPracticeProgress() const = 0;   // 0..1 while analysing

    // The report of the take shown
    virtual PracticeSummaryView getPracticeSummary() const = 0;
    virtual std::vector<PracticeFindingView> getPracticeFindings() const = 0;
    virtual juce::String getCoachingText() const = 0;

    /** Nominal A4 that notes are judged from (441 unless changed). */
    virtual double getPracticeReferenceHz() const = 0;
    virtual void setPracticeReferenceHz (double) = 0;

    // Listening back to the take shown
    /** Where the take played a note (timeline samples); empty if it didn't. */
    virtual juce::Range<juce::int64> getScoreNoteAudio (int scoreNote) const = 0;
    /** The span of the take that played these bars (latest pass); empty if none. */
    virtual juce::Range<juce::int64> getBarsAudio (int fromMeasure, int toMeasure) const = 0;
    /** Plays the take shown (not the comp) from `start`; loops to `loopEnd` if it is after start. */
    virtual void playPracticeTake (juce::int64 start, juce::int64 loopEnd) = 0;
    /** Stops what playPracticeTake started and goes back to hearing the comp, without a loop. */
    virtual void endPracticePlayback() = 0;
};

} // namespace fermata::ui
