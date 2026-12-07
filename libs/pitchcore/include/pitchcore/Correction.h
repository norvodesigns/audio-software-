#pragma once

#include <limits>
#include <optional>
#include <vector>

#include "pitchcore/NoteTargets.h"
#include "pitchcore/Tuning.h"
#include "pitchcore/Types.h"

namespace pitchcore {

/// Clip/source-wide correction settings. Every per-note value can be overridden by a NoteEdit.
struct CorrectionSettings {
    /// Reference A (default 441 Hz) and, for TargetStyle::Fixed, the tuning table.
    Tuning tuning = Tuning::equal(441.0);
    /// How targets are chosen: by default the adaptive key/interval model on the player's reference.
    TargetSettings targets;
    double amount = 1.0;          ///< 0..1: how far note centres move toward their target.
    double vibratoScale = 1.0;    ///< 0..2: 1 keeps the player's vibrato exactly, 0 removes it.
    double driftCorrection = 0.0; ///< 0..1: 0 keeps slow pitch drift within a note, 1 flattens it.
    double toleranceCents = 0.0;  ///< Notes already within this distance of the target are left alone.
    /// Legato joins: notes closer than max(this, 60 ms) are connected, and the correction follows the
    /// played pitch from one to the next; repeated notes cross-fade over min(this, 20 ms).
    double transitionMs = 40.0;
    double releaseHoldMs = 80.0;  ///< Keep a note's correction this long into its release / reverb tail.
    double releaseRampMs = 60.0;  ///< Then fade the correction out over this time.
    double attackRampMs = 15.0;   ///< Fade the correction in over this time before a note after a rest.
    bool preserveFormants = true; ///< Keep body resonances fixed (natural). Off = formants follow pitch.
    double formantShiftCents = 0.0; ///< Additional formant (timbre) shift inside corrected notes.
    /// Double stops are left as played unless a note edit gives one of their notes a target. On:
    /// the main note goes to its automatic target and the second note to the pure interval from it
    /// (fifth 702 c, fourth 498, sixths 814 / 884, thirds 316 / 386, octave, unison) when the
    /// played interval is within 30 c of one; otherwise the second note keeps its interval.
    bool correctDoubleStops = false;
};

/// Per-note override. Edits are keyed by sample range so they survive re-analysis; an edit applies
/// to the note it overlaps most (at least half of the note).
struct NoteEdit {
    SampleIndex start = 0;
    SampleIndex end = 0;
    std::optional<double> targetCents;     ///< Absolute target (cents, 6900 == 440 Hz). Unset = automatic target.
    std::optional<double> amount;
    std::optional<double> vibratoScale;
    std::optional<double> driftCorrection;
    std::optional<double> formantShiftCents;
    /// Double stops: absolute target of the second note (Note::secondCents). The two notes of a
    /// double stop move independently: `targetCents` moves only the main note (Note::centerCents),
    /// this only the second. Unset = the second note keeps its pitch (see correctDoubleStops).
    std::optional<double> secondTargetCents;
    bool bypass = false;                   ///< Leave this note exactly as played.
};

/// Everything the user changed for one source. Small; stored in the session (see toJson()).
struct PitchEdit {
    static constexpr int kFormatVersion = 1;

    bool enabled = true;
    CorrectionSettings settings;
    std::vector<NoteEdit> noteEdits;

    /// Returns the edit that applies to `note`, or nullptr.
    const NoteEdit* findEdit(const Note& note) const;
};

/// Resolved correction of one note (what the UI shows as the note's target and what render applies).
struct ResolvedNote {
    int noteIndex = -1;
    double targetCents = 0.0;      ///< Where the note centre is going.
    int targetMidi = 0;
    Spelling spelling;             ///< Written note (from the key).
    double referenceCents = 0.0;   ///< Player's reference offset included in targetCents.
    unsigned targetReasons = 0;    ///< TargetReason flags; 0 for explicit targets.
    int scaleDegree = 0;           ///< 1..7 in the note's key, 0 if unknown.
    int keyIndex = 0;              ///< Into CorrectionCurve::keys.
    bool explicitTarget = false;   ///< Target set by the user (NoteEdit::targetCents).
    double centerShiftCents = 0.0; ///< Applied shift of the note centre.
    double amount = 1.0;
    double vibratoScale = 1.0;
    double driftCorrection = 0.0;
    double formantShiftCents = 0.0;
    bool corrected = false;        ///< False when bypassed, not correctable, or within tolerance.
    /// Double stop moved note by note (the analysis note is a double stop with a target for
    /// either note). centerShiftCents is then the main note's shift.
    bool doubleStop = false;
    double secondTargetCents = std::numeric_limits<double>::quiet_NaN(); ///< NaN unless doubleStop.
    double secondShiftCents = 0.0; ///< Applied shift of the second note.
};

/// Time-varying correction derived from an Analysis and a PitchEdit, one value per analysis frame.
struct CorrectionCurve {
    std::vector<float> shiftCents;   ///< Pitch shift to apply (0 = untouched).
    std::vector<float> formantCents; ///< Formant shift relative to the source (0 = formants preserved).
    /// Shifts of the two notes of double stops moved note by note (main note / second note), per
    /// frame; 0 elsewhere. shiftCents is 0 inside such notes. Empty when there are none.
    std::vector<float> doubleStopMainCents, doubleStopSecondCents;
    std::vector<ResolvedNote> notes; ///< Parallel to analysis.notes.
    std::vector<KeyContext> keys;    ///< Keys the targets were placed in (given or estimated).
    bool keysEstimated = false;

    bool isIdentity() const;
};

/// Build the per-frame correction. Pure and thread-safe. Cost is dominated by the target model
/// (about 40 ms for a 10-minute take); use the overload below to skip it on per-note edits.
CorrectionCurve buildCorrectionCurve(const Analysis& analysis, const PitchEdit& edit);

/// Same, with targets from detectedNoteTargets(analysis, edit.settings.tuning, edit.settings.targets).
/// Targets depend only on the analysis, the tuning and the target settings, so they can be cached
/// across per-note edits; the rest costs about 5 ms for a 10-minute take.
CorrectionCurve buildCorrectionCurve(const Analysis& analysis, const PitchEdit& edit, const DetectedTargets& targets);

/// Corrected pitch per frame in cents (NaN where unvoiced), for drawing in the pitch editor.
std::vector<float> correctedPitchCurve(const Analysis& analysis, const CorrectionCurve& curve);
std::vector<float> correctedPitchCurve(const Analysis& analysis, const PitchEdit& edit);

/// Corrected pitch of double stops' second notes per frame (NaN elsewhere), for drawing.
std::vector<float> correctedSecondPitchCurve(const Analysis& analysis, const CorrectionCurve& curve);

}  // namespace pitchcore
