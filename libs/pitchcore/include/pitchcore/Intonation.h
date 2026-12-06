#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "pitchcore/Tuning.h"
#include "pitchcore/Types.h"

namespace pitchcore {

/// The single definition of "in tune" shared by the pitch editor and the practice view.

/// Written spelling of a note (from a score), e.g. F# = {'F', +1}, Gb = {'G', -1}. Lets Pythagorean
/// and meantone targets tell enharmonic notes apart.
struct Spelling {
    char letter = 0;     ///< 'A'..'G', 0 = unknown
    int accidental = 0;  ///< -2 (double flat) .. +2 (double sharp)
    bool known() const { return letter >= 'A' && letter <= 'G'; }
    int pitchClass() const;
    std::string name() const;  ///< e.g. "F#", "Gb"
};

/// Target pitch of a written note in absolute cents. Regular temperaments (Pythagorean, meantone)
/// use the note's position on the chain of fifths when the spelling is known; other systems use the
/// pitch-class table. `tonic` is the spelled root/key of key-relative systems.
double targetCents(const Tuning& tuning, int midiNote, const Spelling& spelling = {}, const Spelling& tonic = {});

// --------------------------------------------------------------------------------------------
// Measuring the pitch of a stretch of audio
// --------------------------------------------------------------------------------------------

struct MeasureOptions {
    double attackTrimSeconds = 0.035;  ///< Ignore the attack (bow noise, settling, previous note's reverb).
    double releaseTrimSeconds = 0.025; ///< Ignore the release.
    double minVibratoRateHz = 3.5;
    double maxVibratoRateHz = 9.5;
};

struct PitchMeasurement {
    bool valid = false;            ///< False if the range holds too little pitched signal.
    double perceivedCents = 0.0;   ///< Vibrato-averaged pitch (what the listener hears as the note).
    double confidence = 0.0;       ///< 0..1, combines voicing probability and periodicity.
    double vibratoRateHz = 0.0;
    double vibratoDepthCents = 0.0;
    double driftCents = 0.0;       ///< Start-to-end change of the vibrato-free pitch.
    double durationSeconds = 0.0;  ///< Length of the range.
    double voicedSeconds = 0.0;    ///< Pitched part that contributed to the measurement.
};

/// Measure the perceived pitch of [start, end) from an existing analysis. Works for any caller-defined
/// range (e.g. from score alignment), not only for the analysis' own notes.
PitchMeasurement measurePitch(const Analysis& analysis, SampleIndex start, SampleIndex end,
                              const MeasureOptions& options = {});

// --------------------------------------------------------------------------------------------
// Judging intonation
// --------------------------------------------------------------------------------------------

enum class Severity {
    InTune,      ///< Within inTuneCents.
    Noticeable,  ///< Audible to a trained ear.
    ClearlyOut,  ///< Clearly out of tune.
    Uncertain,   ///< Too short or too unreliable to judge.
};
const char* severityId(Severity s);  ///< "in-tune", "noticeable", "clearly-out", "uncertain"

struct IntonationThresholds {
    double inTuneCents = 8.0;       ///< |deviation| at or below this is in tune.
    double clearlyOutCents = 20.0;  ///< |deviation| above this is clearly out.
    double minDurationSeconds = 0.06;
    double minConfidence = 0.35;
    /// Short notes are heard less precisely: tolerance grows linearly up to this factor for notes
    /// at minDurationSeconds, reaching 1x at shortNoteSeconds.
    double shortNoteSeconds = 0.2;
    double shortNoteToleranceFactor = 1.75;
};

struct Judgement {
    double deviationCents = 0.0;  ///< measured - target (positive = sharp).
    int direction = 0;            ///< +1 sharp, -1 flat, 0 in tune.
    Severity severity = Severity::Uncertain;
    double weight = 0.0;          ///< 0..1 importance for summaries (duration and confidence).
};

/// The rule itself, usable on any measurement (including per-voice double-stop measurements).
Judgement classifyIntonation(double measuredCents, double targetCents, double durationSeconds, double confidence,
                             const IntonationThresholds& thresholds = {});

/// A note the player was supposed to play (e.g. from score alignment).
struct ExpectedNote {
    std::uint64_t id = 0;  ///< Opaque caller id, carried through to the assessment.
    SampleIndex start = 0;
    SampleIndex end = 0;
    int midiNote = 69;
    Spelling spelling;
};

struct NoteAssessment {
    std::uint64_t id = 0;   ///< ExpectedNote::id, or the analysis note index.
    int noteIndex = -1;     ///< Index into analysis.notes when assessing detected notes, else -1.
    SampleIndex start = 0;
    SampleIndex end = 0;
    int targetMidi = 0;
    Spelling spelling;      ///< As given, or derived (sharps) for detected notes.
    double targetCents = 0.0;
    PitchMeasurement measured;
    Judgement judgement;
    double suggestedShiftCents = 0.0;  ///< Shift that would put the note on target.
    /// Context assessment (NoteTargets.h) only: deviation from the target at the nominal reference A,
    /// the player's reference offset at this note, and why the target sits where it does.
    double absoluteDeviationCents = 0.0;
    double referenceCents = 0.0;
    unsigned targetReasons = 0;  ///< TargetReason flags.
    int scaleDegree = 0;         ///< 1..7 in the note's key, 0 if unknown.
};

struct IntonationOptions {
    MeasureOptions measure;
    IntonationThresholds thresholds;
    Spelling tonic;  ///< Key of the piece, for spelled targets in key-relative systems.
};

/// Assess the analysis' own notes against the nearest note of the tuning (no score).
std::vector<NoteAssessment> assessNotes(const Analysis& analysis, const Tuning& tuning,
                                        const IntonationOptions& options = {});

/// Assess caller-defined expected notes (score-aligned).
std::vector<NoteAssessment> assessExpected(const Analysis& analysis, const Tuning& tuning,
                                           const std::vector<ExpectedNote>& expected,
                                           const IntonationOptions& options = {});

/// Aggregate tendency of a group of notes.
struct IntonationTrend {
    std::string label;          ///< e.g. "F#", "Gb", "octave 5", "0:30-1:00"
    int count = 0;              ///< Judged notes (Uncertain ones excluded).
    double meanCents = 0.0;     ///< Weighted mean deviation (positive = sharp).
    double spreadCents = 0.0;   ///< Weighted standard deviation (consistency).
    double meanAbsCents = 0.0;
    int sharpCount = 0;
    int flatCount = 0;
    int inTuneCount = 0;
    /// True when the group is consistently off in one direction (|mean| > inTune and the mean is
    /// well outside its own standard error), i.e. worth telling the player about.
    bool systematic = false;
};

struct IntonationSummary {
    IntonationTrend overall;
    std::vector<IntonationTrend> byPitchClass;  ///< One per spelled (or sharp-named) pitch class present.
    std::vector<IntonationTrend> byRegister;    ///< One per octave present.
    std::vector<IntonationTrend> overTime;      ///< Consecutive windows of windowSeconds.
};

IntonationSummary summarizeIntonation(const std::vector<NoteAssessment>& notes, double sampleRate,
                                      double windowSeconds = 30.0, const IntonationThresholds& thresholds = {});

}  // namespace pitchcore
