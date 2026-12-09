// Objective listening-quality measures for pitch correction (bench tool and tests; not part of the
// library). All compare a source with its corrected render, both analysed with pitchcore.
#pragma once

#include <vector>

#include "pitchcore/pitchcore.h"

namespace pitchcore::quality {

/// How faithfully a note was moved: the corrected pitch curve should be the original curve plus a
/// constant shift (vibrato rate, depth and shape unchanged, no added wobble).
struct NoteFidelity {
    bool valid = false;
    double shiftError = 0.0;      ///< mean(after - before) - requested shift, cents
    double warbleCents = 0.0;     ///< RMS of (after - before) around its mean: added pitch wobble
    double depthRatio = 1.0;      ///< vibrato extent after / before (1 = kept)
    double shapeCorrelation = 1.0;///< correlation of the vibrato residuals before / after
    double aperiodicityChange = 0.0; ///< mean YIN aperiodicity after - before (roughness, phasiness)
    double timbreChangeDb = 0.0;  ///< RMS difference of the spectral envelopes, 300 Hz - 6 kHz
    int frames = 0;
};

/// Compare frames of [start, end) (trimmed by `trimSeconds` at both ends) in `before` (source
/// analysis) and `after` (analysis of the render), for a requested shift in cents.
/// `source` and `render` are mono signals used for the timbre measure.
NoteFidelity noteFidelity(const Analysis& before, const Analysis& after, SampleIndex start, SampleIndex end,
                          double requestedShift, const std::vector<float>& source, const std::vector<float>& render,
                          double trimSeconds = 0.06);

/// Isolation of a per-note edit on the correction curve itself (exact, no re-analysis):
/// stable frames are those whose vibrato-free centre is within `stableCents` of the note centre.
struct Isolation {
    double neighbourMaxShift = 0.0;   ///< largest |shift| on stable frames of the unedited neighbours
    double neighbourBleedMs = 0.0;    ///< longest stretch of a neighbour's note span with |shift| > 0.5 c
    double editedMinFraction = 1.0;   ///< smallest shift / requested on stable frames of the edited note
};
Isolation editIsolation(const Analysis& analysis, const CorrectionCurve& curve, int editedNote, double requestedShift,
                        double stableCents = 12.0);

/// Clicks and bursts: the largest increase (dB) of 2.5 ms high-band (> 5 kHz) energy of the render
/// over the source, ignoring frames quieter than 60 dB below the loudest.
double worstHighBandBurstDb(const std::vector<float>& source, const std::vector<float>& render, double sampleRate);

/// Largest frame-to-frame jump (cents) of (corrected - source) pitch, away from the source's own
/// fast moves (steps over `maxSourceStep` cents and 4 frames around them): catches scoops and
/// discontinuities the correction introduces where the player held the pitch.
double worstIntroducedJump(const Analysis& before, const Analysis& after, double maxSourceStep = 15.0);

/// How unchanged a stretch of the render is: PSOLA may leave untouched audio delayed by a fraction
/// of a period (inaudible). Finds the best constant delay (within +-maxDelay samples, to 1/50
/// sample) and the residual energy relative to the source after that delay, in dB.
struct Unchanged {
    double delaySamples = 0.0;
    double residualDb = 0.0;
};
Unchanged unchangedAfterDelay(const std::vector<float>& source, const std::vector<float>& render, SampleIndex start,
                              SampleIndex end, int maxDelay = 200);

}  // namespace pitchcore::quality
