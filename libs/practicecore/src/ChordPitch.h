// Score-informed pitch measurement of each voice of a double/triple stop (internal).
// Knowing which notes should sound, each voice's pitch is estimated from its own partials, skipping
// partials that coincide with another voice's (e.g. in a fifth, the upper note's 2nd partial is
// the lower note's 3rd). Also used to double-check single notes when the pitch track disagrees.
#pragma once

#include <vector>

#include "pitchcore/Types.h"

namespace practicecore::detail {

struct VoiceMeasurement {
    bool valid = false;
    double cents = 0.0;        ///< Perceived pitch (frame-averaged), absolute cents.
    double confidence = 0.0;   ///< 0..1
    int partials = 0;          ///< Mean number of usable partials per frame.
    double vibratoDepthCents = 0.0;
};

std::vector<VoiceMeasurement> measureVoices(const float* mono, pitchcore::SampleIndex numSamples, double sampleRate,
                                            pitchcore::SampleIndex start, pitchcore::SampleIndex end,
                                            const std::vector<double>& expectedCents, double searchCents = 70.0,
                                            double attackTrimSeconds = 0.04, double releaseTrimSeconds = 0.03);

}  // namespace practicecore::detail
