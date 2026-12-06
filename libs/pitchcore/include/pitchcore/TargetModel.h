// pitchcore: context-aware target pitches ("what should this note be?") shared by the pitch editor
// and the Practice view.
//
// Equal temperament is the wrong yardstick for an unaccompanied string player. The model here:
//   * starts from the reference A (default 441 Hz) with the open strings tuned in pure fifths
//     (G -3.9, D -2.0, A 0, E +2.0 cents from equal temperament at that reference);
//   * places melodic notes by expressive (Pythagorean) interval sizes, which follow the written
//     spelling: sharps sit high and flats low, diatonic semitones are narrow (~90 c), major thirds
//     wide (~408 c), and tendency tones (leading tones) lean further toward their resolution;
//   * pulls notes that sound together (double stops, a melody over a held note) to just intervals
//     (major third 386 c, minor third 316 c, fifth 702 c ...);
//   * holds open strings at their pitch and pulls stopped notes that ring with an open string
//     (G, D, A, E in any octave, and C/B a pure fifth away) onto that resonance;
//   * optionally pulls long notes toward equal temperament when playing with a piano.
// All of these are soft constraints solved together as one weighted least-squares problem (in the
// spirit of Stange, Wick & Hinrichsen 2018, adaptive just intonation), so when they disagree (the
// syntonic comma) the result is the compromise a good player makes.
//
// relativeDeviation() then judges notes against each other rather than against a fixed A: it
// estimates the player's own slowly moving reference (robustly, leaving each note out of its own
// estimate, with open strings as strong evidence and a weak pull toward the nominal A) and reports
// each note's deviation from target + that reference. Absolute deviation from the nominal A is also
// reported, and the reference itself is useful feedback ("you drifted sharp in bars 40-48").
//
// Units: absolute cents, 100 per equal-tempered semitone, 6900 == A4 at 440 Hz (see Types.h).
#pragma once

#include <cstdint>
#include <limits>
#include <vector>

#include "pitchcore/Intonation.h"
#include "pitchcore/Tuning.h"
#include "pitchcore/Types.h"

namespace pitchcore {

struct KeyContext {
    Spelling tonic{'C', 0};
    bool minor = false;
    std::string name() const;  ///< e.g. "D major"
};

/// One note to place. Sample ranges are half-open [start, end) at TargetContext::sampleRate.
struct ContextNote {
    std::uint64_t id = 0;          ///< Opaque caller id.
    SampleIndex start = 0;
    SampleIndex end = 0;
    int midi = 69;                 ///< Written/expected note.
    Spelling spelling;             ///< Unknown = spell from the key (see spellNotes).
    int keyIndex = 0;              ///< Index into TargetContext::keys (key changes).
    /// Melodic line. Consecutive notes of the same voice are linked melodically; notes that overlap
    /// in time (any voice) are linked harmonically. Monophonic material: leave everything at 0.
    int voice = 0;
    /// Likelihood (0..1) that the note is played on an open string. Only G3, D4, A4 and E5 can be;
    /// pass 0 for other notes. Ringing with open strings is derived internally from the spelling.
    float openString = 0.0f;
    double weight = 1.0;           ///< Importance, e.g. duration (s) x confidence. Must be >= 0.
    /// Measured perceived pitch (absolute cents), NaN when unknown. Used by relativeDeviation.
    double measuredCents = std::numeric_limits<double>::quiet_NaN();

    bool hasMeasurement() const { return measuredCents == measuredCents; }
};

enum class TargetStyle {
    Adaptive,  ///< Context model described above (default).
    Fixed,     ///< A fixed Tuning table (TargetContext::fixedTuning), e.g. equal temperament for piano.
};

/// Constraint weights of the adaptive model. Defaults are the recommended violin settings.
struct TargetModelWeights {
    double anchor = 0.15;          ///< Pull toward the open-string (Pythagorean) frame, per unit note weight.
    double melodic = 1.0;          ///< Consecutive notes at expressive interval sizes.
    double harmonic = 6.0;         ///< Simultaneous notes at just intervals.
    double openString = 60.0;      ///< Open strings are fixed by the instrument's tuning.
    double ringingUnison = 2.5;    ///< G, D, A, E in any octave ring with an open string.
    double ringingFifth = 0.6;     ///< C and B ring a pure fifth from an open string.
    double piano = 3.0;            ///< withPiano: pull toward equal temperament (scaled by note weight).
    double tendencyCents = 4.0;    ///< Extra narrowing of a diatonic semitone resolving to a stable degree.
    double maxMelodicGapSeconds = 1.5;     ///< Notes further apart are not linked melodically.
    double minHarmonicOverlapSeconds = 0.04;
};

struct TargetContext {
    double sampleRate = 48000.0;
    double referenceHz = 441.0;     ///< A4. Matt's default is 441.
    std::vector<KeyContext> keys;   ///< ContextNote::keyIndex points here. Empty = C major.
    TargetStyle style = TargetStyle::Adaptive;
    Tuning fixedTuning;             ///< Used when style == Fixed; its referenceHz is replaced by referenceHz.
    bool withPiano = false;
    TargetModelWeights weights;
};

/// Why a target sits where it does (bit flags), for tooltips and for "possibly intended" findings.
enum TargetReason : unsigned {
    ReasonMelodic = 1u << 0,        ///< Placed by melodic (expressive) interval sizes.
    ReasonOpenString = 1u << 1,     ///< Is an open string.
    ReasonRinging = 1u << 2,        ///< Rings with an open string.
    ReasonLeadingTone = 1u << 3,    ///< Tendency tone leaning toward its resolution (e.g. raised leading tone).
    ReasonHarmonic = 1u << 4,       ///< Tuned as a just interval against a simultaneous note.
    ReasonPiano = 1u << 5,          ///< Pulled toward equal temperament for a piano.
    ReasonFixed = 1u << 6,          ///< Fixed tuning table.
};

struct NoteTarget {
    double cents = 0.0;          ///< Absolute target pitch (6900 == 440 Hz).
    double equalCents = 0.0;     ///< Equal-tempered pitch at the reference A, for comparison.
    unsigned reasons = 0;        ///< TargetReason flags.
    int scaleDegree = 0;         ///< 1..7 in the note's key (0 if unknown); chromatic notes get the degree of their letter.
    int alteration = 0;          ///< Accidental relative to the key's diatonic scale (+1 raised, -1 lowered).
};

/// Target pitch for every note, in input order. Deterministic. Linear in the number of notes for
/// melodic material (banded solve); ~2000 notes take well under 10 ms.
std::vector<NoteTarget> contextTargets(const std::vector<ContextNote>& notes, const TargetContext& context);

/// Convenience: just the absolute cents.
std::vector<double> contextTargetCents(const std::vector<ContextNote>& notes, const TargetContext& context);

struct RelativeOptions {
    double smoothingSeconds = 4.0;   ///< Width (Gaussian sigma) of the player's reference estimate.
    double robustCents = 8.0;        ///< Huber threshold: notes off by more than this count less.
    double priorWeight = 0.75;       ///< Pull of the reference toward the nominal A, in note-weight units.
    double openStringEvidence = 6.0; ///< Extra weight of open strings as evidence of the reference.
    int iterations = 6;
};

struct RelativeResult {
    bool valid = false;               ///< False when the note has no measurement.
    double referenceCents = 0.0;      ///< Player's reference offset at this note (+ = sharp of nominal A).
    double deviationCents = 0.0;      ///< measured - (target + reference): the "in tune with each other" number.
    double absoluteDeviationCents = 0.0; ///< measured - target (against the nominal reference A).
};

/// Judge measured notes against targets relative to each other. `targets` is contextTargetCents()
/// (or any per-note target, input order). Notes without a measurement get valid = false but still
/// receive the interpolated reference.
std::vector<RelativeResult> relativeDeviation(const std::vector<ContextNote>& notes, const std::vector<double>& targets,
                                              double sampleRate, const RelativeOptions& options = {});

// ------------------------------------------------------------------------------------------
// Key estimation and spelling for material without a score (pitch editor).
// ------------------------------------------------------------------------------------------

struct KeyEstimate {
    KeyContext key;
    double confidence = 0.0;  ///< Correlation margin over the runner-up key, 0..1.
};

/// Global key from (midi, weight) pairs using Krumhansl-Kessler profiles.
KeyEstimate estimateKey(const std::vector<int>& midi, const std::vector<double>& weights);

struct KeySegmentation {
    std::vector<KeyContext> keys;  ///< Distinct keys used.
    std::vector<int> noteKey;      ///< Per input note, index into keys.
};

/// Local keys over time (windowed profiles + Viterbi smoothing with a change penalty), so
/// modulations get their own key. Notes must carry start/end; spelling is ignored.
KeySegmentation keyFromNotes(const std::vector<ContextNote>& notes, double sampleRate, double windowSeconds = 10.0,
                             double changePenalty = 4.0);

/// Fill in unknown spellings from each note's key: diatonic notes take the key's spelling,
/// chromatic notes are spelled by where they go (raised when resolving up, lowered when
/// resolving down). Notes whose spelling is already known are left alone.
void spellNotes(std::vector<ContextNote>& notes, const std::vector<KeyContext>& keys);

/// Just (5-limit) size in cents of the interval from `lower` to `upper` (spelled), used for
/// simultaneous notes. Falls back to Pythagorean for unusual spellings.
double justIntervalCents(int lowerMidi, const Spelling& lower, int upperMidi, const Spelling& upper);

/// Expressive melodic size in cents (Pythagorean, from the spelling).
double melodicIntervalCents(int fromMidi, const Spelling& from, int toMidi, const Spelling& to);

}  // namespace pitchcore
