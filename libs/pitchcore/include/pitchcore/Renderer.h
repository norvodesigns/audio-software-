#pragma once

#include <memory>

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

/// Half-open range of samples [start, end).
struct SampleRange {
    SampleIndex start = 0;
    SampleIndex end = 0;
    bool empty() const { return end <= start; }
};

/// Source samples that render(…, startSample, numSamples, …) reads: the output range plus a little
/// context (1.5 pitch-mark spacings + interpolation taps: under 10 ms with the violin preset, about
/// 25 ms with the cello preset), clamped to the source.
SampleRange requiredSourceRange(const Analysis& analysis, const CorrectionCurve& curve, SampleIndex startSample,
                                SampleIndex numSamples);

/// Same output as render(), bit for bit, for callers that do not hold the whole source in memory:
/// `source` holds only samples [sourceStart, sourceStart + sourceLength) of each channel
/// (sourceStart >= 0), and must cover requiredSourceRange(analysis, curve, startSample, numSamples).
void renderFromWindow(const float* const* source, SampleIndex sourceStart, SampleIndex sourceLength, int numChannels,
                      const Analysis& analysis, const CorrectionCurve& curve, SampleIndex startSample,
                      SampleIndex numSamples, float* const* dest, const ProgressCallback& progress = {});

/// Prepared render of one curve, for long takes rendered in chunks: the pitch marks of the whole
/// take (about 45 ms for 20 minutes) are computed once instead of on every render call. Holds its
/// own copies of the analysis and curve. Output is bit-identical to render(). Const methods are
/// thread-safe, so chunks can be rendered in parallel.
class PreparedRender {
public:
    PreparedRender(const Analysis& analysis, const CorrectionCurve& curve);
    ~PreparedRender();
    PreparedRender(PreparedRender&&) noexcept;
    PreparedRender& operator=(PreparedRender&&) noexcept;

    SampleRange requiredSourceRange(SampleIndex startSample, SampleIndex numSamples) const;
    /// As renderFromWindow(); pass sourceStart 0 and the full length when the whole source is in memory.
    void render(const float* const* source, SampleIndex sourceStart, SampleIndex sourceLength, int numChannels,
                SampleIndex startSample, SampleIndex numSamples, float* const* dest,
                const ProgressCallback& progress = {}) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Convenience: build the curve from a PitchEdit and render the full source.
void renderAll(const float* const* source, int numChannels, const Analysis& analysis, const PitchEdit& edit,
               float* const* dest, const ProgressCallback& progress = {});

/// The sample range that must be re-rendered when the correction changes from `before` to `after`
/// (empty range, start == end, when nothing audible changed).
SampleRange changedRange(const Analysis& analysis, const CorrectionCurve& before, const CorrectionCurve& after);

}  // namespace pitchcore
