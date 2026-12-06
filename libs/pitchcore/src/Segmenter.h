#pragma once

#include "pitchcore/Analyzer.h"
#include "pitchcore/Intonation.h"

namespace pitchcore::detail {

/// Note segmentation on a decoded pitch track. Fills analysis.notes and analysis.centerCents.
/// Vibrato is removed first (cycle-synchronous averaging between vibrato extrema), then notes are
/// found on the vibrato-free curve with a semitone grid aligned to the player's own reference
/// pitch and hysteresis, plus level dips for repeated notes (bow changes).
void segmentNotes(Analysis& analysis, const AnalysisSettings& settings);

/// Recompute centre, vibrato, drift and confidence of a note from the analysis frames.
void computeNoteStats(const Analysis& analysis, const AnalysisSettings& settings, Note& note);

/// Measure frames [a + head, b - tail): perceived centre, vibrato, drift, confidence.
PitchMeasurement measureFrames(const Analysis& analysis, int a, int b, int head, int tail, double minVibratoRate,
                               double maxVibratoRate);

/// Frame range [first, last) covered by a sample range.
void framesOf(const Analysis& analysis, SampleIndex start, SampleIndex end, int& first, int& last);

}  // namespace pitchcore::detail
