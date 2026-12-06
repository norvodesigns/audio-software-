// practicecore: audio-to-score alignment for practice recordings.
//
// A hidden Markov model over the score events of one part, decoded offline with Viterbi:
//   * observation: pitch-track agreement (when voiced) and harmonic pitch salience of the expected
//     notes (handles double stops and sustained voices), gated by level so silence is neutral;
//   * local moves: stay, advance (cheaper at an onset; repeated notes need an onset), skip one event
//     (a missed note);
//   * structural moves from the end of a measure: repeats, voltas, D.C./D.S./coda, at a small cost,
//     so taken and skipped repeats are both followed;
//   * practice restarts: a jump to any measure (cheaper right after a pause), or mid-measure at a
//     higher cost, after Nakamura et al. 2015's stop/resume factorisation (O(events) per frame);
//   * a "free playing" state for warm-ups, tuning and anything not in the score.
// Memory is bounded by checkpointing the forward pass, so hour-long recordings of long pieces fit.
#pragma once

#include <vector>

#include "practicecore/Features.h"
#include "practicecore/Score.h"

namespace practicecore {

struct AlignOptions {
    double matchThreshold = 0.5;     ///< Match level that scores zero per frame.
    double observationScale = 1.0;
    double f0Weight = 0.65;          ///< Weight of the pitch track (when voiced) versus salience.
    double f0SigmaSemitones = 0.45;
    double advanceCost = 0.6;
    double onsetBonus = 1.5;
    double repeatedNoteCost = 2.5;   ///< Extra cost to advance between identical pitches without an onset.
    double skipCost = 5.0;           ///< Missing out one event.
    double structuralJumpCost = 2.5; ///< Repeat / volta / D.C. / D.S. / coda.
    double restartCost = 40.0;       ///< Jump anywhere while playing (needs a few seconds of clear evidence).
    double restartAfterBreakCost = 12.0; ///< Jump after a pause (typical practice restart).
    double midMeasureExtraCost = 3.0;   ///< Extra for restarting somewhere other than a measure start.
    double garbageMatch = 0.3;       ///< Per-frame match credited to free playing (floor) ...
    double garbageRelative = 0.85;   ///< ... or this share of the best-matching score position.
    double toGarbageCost = 6.0;
    double fromGarbageCost = 3.0;    ///< Free playing, a pause, then the first bar (elsewhere costs a restart).
    double breakSeconds = 0.25;      ///< Silence this long counts as a pause.
    /// Duration model: cost per event of w * ln(actual / expected)^2, where the expected length
    /// comes from the score's inter-onset interval and the tempo carried along the path (so slow
    /// practice tempos are fine; a path that stretches and squeezes notes arbitrarily is not).
    double durationWeight = 1.0;
    double durationPenaltyCap = 3.0; ///< Per event, in units of durationWeight.
    double tempoAdapt = 0.3;         ///< How fast the carried tempo follows the playing (0..1).
    int blockFrames = 2048;          ///< Checkpoint interval (memory/time trade-off).
};

/// One visit of the alignment path to a score event (one performed instance of the event).
struct AlignedEvent {
    int event = -1;          ///< Index into the part's events.
    int pass = 0;            ///< Pass number (a new pass starts at every restart, repeat or jump).
    int startFrame = 0;      ///< Feature frames [startFrame, endFrame).
    int endFrame = 0;
    int soundingEndFrame = 0;///< End of the sounding part (trailing silence removed).
    float match = 0.0f;      ///< Mean match of the expected notes over the sounding frames (0..1).
    float confidence = 0.0f; ///< 0..1.
    bool missed = false;     ///< Skipped over: expected but not played.
};

struct AlignmentPass {
    enum class Entry { Start, Repeat, Restart, AfterFreePlaying };
    Entry entry = Entry::Start;
    int firstVisit = 0;      ///< Index range into Alignment::visits.
    int lastVisit = 0;       ///< Inclusive.
    int startFrame = 0;
    int endFrame = 0;
    int firstMeasure = 0;
    int lastMeasure = 0;
};

struct FreePlayingRegion {
    int startFrame = 0;
    int endFrame = 0;
};

struct Alignment {
    std::vector<AlignedEvent> visits;           ///< Path order.
    std::vector<AlignmentPass> passes;
    std::vector<FreePlayingRegion> freePlaying; ///< Sounding audio that matched no part of the score.
    std::vector<int> framePath;                 ///< Event per frame, -1 = free playing / before start.
    std::vector<float> measureConfidence;       ///< Per measure (written order), -1 = never played.
    double scoreCoverage = 0.0;                 ///< Share of events played at least once.
};

/// Align features to the events of one part. `events` must be Score::events(part).
Alignment alignToScore(const Score& score, const std::vector<ScoreEvent>& events, const Features& features,
                       const AlignOptions& options = {}, const pitchcore::ProgressCallback& progress = {});

}  // namespace practicecore
