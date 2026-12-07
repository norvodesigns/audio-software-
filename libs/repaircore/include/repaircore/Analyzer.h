#pragma once

#include "repaircore/Types.h"

namespace repaircore {

/// Finds the room's noise floor and the noises worth repairing in a mono mix of a source
/// (the engine passes the channel average, as for pitch analysis). Thread-safe; throws Cancelled.
Analysis analyse(const float* mono, SampleIndex numSamples, double sampleRate,
                 const AnalysisSettings& settings = {}, const ProgressCallback& progress = {});

/// The noise floor of a passage, for "learn noise from selection": `channels` hold numSamples
/// samples each. Works on anything from about 0.1 s; longer quiet passages give steadier profiles.
NoiseProfile estimateNoiseProfile(const float* const* channels, int numChannels, SampleIndex numSamples,
                                  double sampleRate);

}  // namespace repaircore
