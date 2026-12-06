#pragma once

#include "pitchcore/Correction.h"

namespace pitchcore::test {

/// Edit whose targets are plain equal temperament locked to `referenceHz`: for tests of the
/// correction and render mechanics, where the expected target must be obvious.
inline PitchEdit equalTemperedEdit(double referenceHz = 440.0) {
    PitchEdit e;
    e.settings.tuning = Tuning::equal(referenceHz);
    e.settings.targets.style = TargetStyle::Fixed;
    e.settings.targets.followPlayer = false;
    return e;
}

}  // namespace pitchcore::test
