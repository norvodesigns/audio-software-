#pragma once

#include <memory>

#include "repaircore/Types.h"

namespace repaircore {

/// Renders a RepairEdit. Guarantees, as pitchcore's renderer:
///  * Length-preserving and sample-aligned with zero latency: output sample n corresponds to input
///    sample n, with the input's channel count. Every channel gets the identical edit, so the
///    stereo image stays intact.
///  * Any sub-range renders bit-identically to the same samples of a full render, so long takes
///    can be rendered in chunks.
///  * Outside affectedRange() the output equals the input exactly.
///
/// Holds its own copies of what it needs. Const methods are thread-safe.
class PreparedRender {
public:
    PreparedRender(const Analysis& analysis, const RepairEdit& edit);
    ~PreparedRender();
    PreparedRender(PreparedRender&&) noexcept;
    PreparedRender& operator=(PreparedRender&&) noexcept;

    /// True when the output is the input (nothing to render).
    bool isIdentity() const;

    /// Where the output can differ from the input (empty when isIdentity()).
    SampleRange affectedRange() const;

    /// Source samples that render(…, startSample, numSamples, …) reads, clamped to the source.
    SampleRange requiredSourceRange(SampleIndex startSample, SampleIndex numSamples) const;

    /// `source` holds samples [sourceStart, sourceStart + sourceLength) of each channel and must
    /// cover requiredSourceRange(startSample, numSamples). `dest` receives numSamples per channel.
    void render(const float* const* source, SampleIndex sourceStart, SampleIndex sourceLength, int numChannels,
                SampleIndex startSample, SampleIndex numSamples, float* const* dest,
                const ProgressCallback& progress = {}) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/// Samples whose output differs between two edits of the same analysis (empty when none).
SampleRange changedRange(const Analysis& analysis, const RepairEdit& before, const RepairEdit& after);

}  // namespace repaircore
