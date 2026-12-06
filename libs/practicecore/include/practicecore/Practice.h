// practicecore: analyse a practice recording against a score.
//
//   auto score = importMusicXmlFile("partita.musicxml").score;
//   PracticeReport r = analysePractice(channels, 2, numSamples, 48000.0, score);
//   r.findings  -> "F sharps run sharp on page 3 (+14 c, 9 of 11 notes)" ...
//   r.notes     -> every performed note with its target, deviation and severity
//   toJson(r)   -> the UI / history format
//
// Intonation is judged with pitchcore's shared rule (classifyIntonation) against the context
// target model (pitchcore/TargetModel.h): reference A (441 by default), key and scale degree,
// melodic and harmonic intervals, open strings; deviations are measured relative to the player's
// own (slowly drifting) reference, so notes are judged by how they fit with each other.
#pragma once

#include <string>
#include <vector>

#include "pitchcore/Analyzer.h"
#include "pitchcore/Intonation.h"
#include "pitchcore/TargetModel.h"
#include "practicecore/Alignment.h"
#include "practicecore/Features.h"
#include "practicecore/Score.h"

namespace practicecore {

struct PracticeOptions {
    int part = -1;                       ///< Part to follow; -1 = Score::defaultPart().
    double referenceHz = 441.0;          ///< Nominal A4.
    pitchcore::TargetStyle style = pitchcore::TargetStyle::Adaptive;
    pitchcore::Tuning fixedTuning;       ///< For TargetStyle::Fixed (its referenceHz is replaced by referenceHz).
    bool withPiano = false;
    pitchcore::TargetModelWeights targetWeights;
    pitchcore::RelativeOptions relative;
    pitchcore::IntonationThresholds thresholds;
    pitchcore::MeasureOptions measure;
    pitchcore::AnalysisSettings analysis = pitchcore::AnalysisSettings::violin();
    FeatureSettings features;
    AlignOptions align;
    double wrongNoteCents = 70.0;        ///< Further than this from the written note = wrong note, not intonation.
    int maxFindings = 12;
};

/// Estimated string / hand position / finger (score-based; uses fingerings printed in the score).
struct FingeringGuess {
    int string = 0;           ///< 1 = E, 2 = A, 3 = D, 4 = G (MusicXML convention); 0 = unknown.
    int position = 0;         ///< Approximate hand position (1 = first position); 0 for open strings.
    int finger = -1;          ///< 0 = open string, 1..4.
    bool shift = false;       ///< Hand moved to a new position for this note.
    int shiftSemitones = 0;   ///< Signed size of that shift (+ = up the fingerboard).
    bool stringCrossing = false;
    bool fromScore = false;   ///< String or finger was printed in the score.
};

struct PerformedNote {
    int id = 0;                 ///< Index in PracticeReport::notes.
    int scoreNote = -1;         ///< Score::notes index.
    int event = -1;             ///< Event index within the part.
    int visit = -1;             ///< Alignment visit.
    int pass = 0;
    int measure = 0;            ///< Measure index.
    std::string measureNumber;  ///< Printed bar number.
    int page = 1;
    int system = 1;
    double beat = 1.0;
    SpelledPitch written;
    SpelledPitch sounding;
    int voice = 0;              ///< 0 = top voice; chords number lower voices 1, 2...
    bool doubleStop = false;
    int chordSize = 1;          ///< Notes attacked together (3+ = a chord the player breaks).
    bool grace = false;
    bool missed = false;        ///< Not played (skipped).
    bool wrongNote = false;     ///< A different pitch was played.
    int playedMidi = -1;        ///< What was heard, for wrong notes.

    pitchcore::SampleIndex start = 0;  ///< Refined audio range.
    pitchcore::SampleIndex end = 0;
    double durationSeconds = 0.0;
    float alignConfidence = 0.0f;

    bool measured = false;
    double measuredCents = 0.0;
    double confidence = 0.0;
    double vibratoRateHz = 0.0;
    double vibratoDepthCents = 0.0;
    double driftCents = 0.0;

    double targetCents = 0.0;
    double equalCents = 0.0;
    unsigned targetReasons = 0;  ///< pitchcore::TargetReason flags.
    int scaleDegree = 0;
    int alteration = 0;
    double referenceCents = 0.0;          ///< Player's reference at this note (+ = sharp of nominal A).
    double deviationCents = 0.0;          ///< measured - (target + reference): the judged number.
    double absoluteDeviationCents = 0.0;  ///< measured - target (against nominal A).
    double equalDeviationCents = 0.0;     ///< measured - equal temperament at nominal A.
    pitchcore::Severity severity = pitchcore::Severity::Uncertain;
    int direction = 0;
    double weight = 0.0;
    double suggestedShiftCents = 0.0;     ///< Correction that would put the note on target.
    bool possiblyExpressive = false;      ///< Fits another legitimate intonation (e.g. equal or Pythagorean).
    std::string expressiveNote;           ///< Which one, e.g. "equal temperament".

    FingeringGuess fingering;
    int previous = -1;                    ///< Previous note of the same voice in the same pass.
    double intervalErrorCents = 0.0;      ///< (played interval) - (target interval) from `previous`.
    bool hasInterval = false;

    bool judged() const { return !missed && !wrongNote && severity != pitchcore::Severity::Uncertain; }
};

struct Finding {
    std::string kind;          ///< "global-offset", "pitch-class", "pitch-class-local", "string", "finger",
                               ///< "after-shift", "string-crossing", "interval", "scale-degree", "register",
                               ///< "long-note-drift", "drift", "double-stops", "wrong-notes", "passage"
    std::string scope;         ///< e.g. "F#", "page 3", "E string", "half steps up"
    std::string title;         ///< Short card title.
    std::string evidence;      ///< Longer sentence with numbers and context.
    std::string action;        ///< Suggested practice action.
    double meanCents = 0.0;    ///< Signed mean deviation (+ = sharp).
    double spreadCents = 0.0;
    int count = 0;
    int sharpCount = 0;
    int flatCount = 0;
    std::vector<int> notes;    ///< PerformedNote ids behind the finding.
    int loopFromMeasure = -1;  ///< Measure indices to loop.
    int loopToMeasure = -1;
    std::string loopLabel;     ///< e.g. "bars 138-146"
    bool possiblyExpressive = false;
    double importance = 0.0;   ///< For ranking.
};

struct SessionSummary {
    std::string title;
    std::string partName;
    std::string keyName;
    double durationSeconds = 0.0;
    int notesInScore = 0;
    int notesPlayed = 0;
    int notesJudged = 0;
    int wrongNotes = 0;
    int missedNotes = 0;
    int passes = 0;
    double scoreCoverage = 0.0;
    double shareWithin10 = 0.0;
    double shareWithin20 = 0.0;
    double meanAbsCents = 0.0;
    double meanSignedCents = 0.0;
    double referenceOffsetCents = 0.0;  ///< Median player reference vs nominal A.
    double estimatedReferenceHz = 0.0;  ///< The A the player effectively tuned to.
    double nominalReferenceHz = 441.0;
    int inTune = 0, noticeable = 0, clearlyOut = 0, uncertain = 0;
};

struct PracticeReport {
    static constexpr int kFormatVersion = 1;
    SessionSummary summary;
    std::vector<PerformedNote> notes;
    std::vector<Finding> findings;
    Alignment alignment;
    int part = 0;
    double sampleRate = 48000.0;
    int hopSamples = 480;   ///< Alignment frame hop in samples (frame f starts at f * hopSamples).
};

/// Full analysis. `existing` may pass a pitchcore analysis of the same audio (mono sum) to save time.
PracticeReport analysePractice(const float* const* channels, int numChannels, pitchcore::SampleIndex numSamples,
                               double sampleRate, const Score& score, const PracticeOptions& options = {},
                               const pitchcore::Analysis* existing = nullptr, const pitchcore::ProgressCallback& progress = {});

/// Score-based fingering estimate for one part (string, position, finger, shifts, crossings), per
/// Score::notes index (entries of other parts stay default).
std::vector<FingeringGuess> estimateFingering(const Score& score, int part);

/// Per-note suggestions for the pitch correction page (coloured arrows): the judged notes of a
/// report in time order.
struct PitchSuggestion {
    pitchcore::SampleIndex start = 0;
    pitchcore::SampleIndex end = 0;
    int scoreNote = -1;
    std::string noteName;          ///< e.g. "F#5"
    double targetCents = 0.0;      ///< Absolute, includes the player's reference.
    double measuredCents = 0.0;
    double deviationCents = 0.0;
    double suggestedShiftCents = 0.0;
    pitchcore::Severity severity = pitchcore::Severity::Uncertain;
    int direction = 0;             ///< +1 sharp (arrow down), -1 flat (arrow up), 0 in tune.
    double confidence = 0.0;
    unsigned reasons = 0;          ///< pitchcore::TargetReason flags, for the tooltip.
    bool possiblyExpressive = false;
};
std::vector<PitchSuggestion> pitchSuggestions(const PracticeReport& report);

/// Bar range label like "bars 12-16" (or "bar 12").
std::string barRangeLabel(const Score& score, int fromMeasure, int toMeasure);

}  // namespace practicecore
