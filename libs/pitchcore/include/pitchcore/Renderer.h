#pragma once

#include "pitchcore/Correction.h"
#include "pitchcore/Types.h"

namespace pitchcore {

/// Render corrected audio with pitch-synchronous overlap-add (PSOLA) driven by the analysed pitch
/// track. Formants and the instrument's body resonances are preserved, natural vibrato is kept
/// (unless scaled), and every channel receives the identical time-varying edit so the stereo image
/// and inter-microphone timing stay intact.
///
/// Guarantees:
///  * Length-preserving and sample-aligned with zero latency: output sample n corresponds to input
///    sample n. Output has the same channel count as the input.
///  * Any sub-range renders bit-identically to the same samples of a full render, so only edited
///    regions need to be re-rendered.
///  * Where the correction is zero over the whole range, the output equals the input.
///
/// `source` must hold the complete source (numChannels x analysis.numSamples). `dest` receives
/// numSamples samples per channel starting at `startSample`. Thread-safe; throws Cancelled.
void render(const float* const* source, int numChannels, const Analysis& analysis, const CorrectionCurve& curve,
            SampleIndex startSample, SampleIndex numSamples, float* const* dest,
            const ProgressCallback& progress = {});

/// Convenience: build the curve from a PitchEdit and render the full source.
void renderAll(const float* const* source, int numChannels, const Analysis& analysis, const PitchEdit& edit,
               float* const* dest, const ProgressCallback& progress = {});

/// The sample range that must be re-rendered when the correction changes from `before` to `after`
/// (empty range, start == end, when nothing audible changed).
struct SampleRange {
    SampleIndex start = 0;
    SampleIndex end = 0;
    bool empty() const { return end <= start; }
};
SampleRange changedRange(const Analysis& analysis, const CorrectionCurve& before, const CorrectionCurve& after);

}  // namespace pitchcore
