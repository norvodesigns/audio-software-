// pitchcore: targets for the notes of a recording without a score (the pitch editor).
//
// Glue between Analysis and the context target model (TargetModel.h): every detected note gets a
// written note (nearest semitone, spelled from the key), the key is estimated from the notes
// (modulations included) unless the user set it, and the adaptive model places each note by key,
// scale degree, melodic intervals and open-string resonance, starting from the reference A (441 Hz
// by default). With followPlayer on, targets then ride on the player's own slowly moving reference,
// so notes are corrected and judged against each other rather than against a fixed A.
//
// Used by buildCorrectionCurve (where notes move to) and assessNotes (the out-of-tune arrows), so
// the arrows always point exactly where a correction would move the note.
#pragma once

#include <vector>

#include "pitchcore/Intonation.h"
#include "pitchcore/TargetModel.h"
#include "pitchcore/Tuning.h"
#include "pitchcore/Types.h"

namespace pitchcore {

/// A key that applies from `start` (samples) until the next region.
struct KeyRegion {
    SampleIndex start = 0;
    KeyContext key;
};

/// How note targets are chosen. Part of CorrectionSettings (stored with the PitchEdit).
struct TargetSettings {
    /// Adaptive: key/scale-degree/interval aware model (default, recommended for strings).
    /// Fixed: the Tuning table of CorrectionSettings (equal temperament, meantone, Scala ...).
    TargetStyle style = TargetStyle::Adaptive;
    /// Keys in time order. Empty = estimated from the notes, with modulations.
    std::vector<KeyRegion> keys;
    /// Pull long notes toward equal temperament (playing with a piano).
    bool withPiano = false;
    /// Judge and correct notes relative to the player's own slowly moving reference (estimated
    /// robustly, starting from the reference A). Off = lock every note to the reference A.
    bool followPlayer = true;
    TargetModelWeights weights;
    RelativeOptions relative;
};

/// Target of one detected note.
struct DetectedTarget {
    double cents = 0.0;          ///< Where the note should be: modelCents + referenceCents.
    double modelCents = 0.0;     ///< Target at the nominal reference A.
    double equalCents = 0.0;     ///< Equal-tempered pitch at the reference A, for comparison.
    double referenceCents = 0.0; ///< Player's reference offset here (0 unless followPlayer).
    int midi = 0;
    Spelling spelling;
    int keyIndex = 0;            ///< Into DetectedTargets::keys.
    unsigned reasons = 0;        ///< TargetReason flags (why the target sits there).
    int scaleDegree = 0;
    int alteration = 0;
    float openString = 0.0f;     ///< Likelihood the note was played on an open string.
};

struct DetectedTargets {
    std::vector<KeyContext> keys;        ///< Keys used (given or estimated).
    bool keysEstimated = false;
    std::vector<DetectedTarget> notes;   ///< Parallel to analysis.notes.
};

/// Targets for every analysis note. `tuning` supplies the reference A (tuning.referenceHz) and, for
/// TargetStyle::Fixed, the tuning table. Deterministic and fast (a few ms for thousands of notes).
DetectedTargets detectedNoteTargets(const Analysis& analysis, const Tuning& tuning, const TargetSettings& settings = {});

/// Out-of-tune assessment of the analysis' own notes against detectedNoteTargets (no score). The
/// judgement uses the deviation from the note's target on the player's reference (relative
/// intonation); NoteAssessment::absoluteDeviationCents keeps the deviation from the reference A.
/// suggestedShiftCents is the shift that puts the note on the same target a correction uses.
std::vector<NoteAssessment> assessNotes(const Analysis& analysis, const Tuning& tuning, const TargetSettings& settings,
                                        const IntonationOptions& options = {});

}  // namespace pitchcore
