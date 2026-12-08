#pragma once

#include <vector>

#include "repaircore/Types.h"

namespace repaircore::detail {

/// AR model order used to bridge a gap of this many samples.
int declickOrder(SampleIndex gapLength);
/// Samples needed on each side of a gap to bridge it.
SampleIndex declickContext(SampleIndex gapLength);

/// Least-squares autoregressive interpolation (Janssen et al.) of samples [gapStart, gapEnd) of
/// one channel, from the surrounding samples. `x` holds samples [bufStart, bufStart + bufLen) of
/// a source of `sourceLength` samples (zero elsewhere) and must cover declickContext() around
/// the gap. `out` receives gapEnd - gapStart samples.
void interpolateGap(const float* x, SampleIndex bufStart, SampleIndex bufLen, SampleIndex sourceLength,
                    SampleIndex gapStart, SampleIndex gapEnd, std::vector<double>& out);

/// Finds clicks: bursts of a few milliseconds that a short-term AR model of the music can't predict.
std::vector<DetectedEvent> detectClicks(const float* x, SampleIndex numSamples, double sampleRate, double sensitivity,
                                        const std::vector<SampleIndex>& noteOnsets, const ProgressCallback& progress);

}  // namespace repaircore::detail
