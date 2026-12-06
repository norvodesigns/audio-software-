// Trend detection: turns judged notes into a ranked list of findings (internal).
#pragma once

#include <vector>

#include "practicecore/Practice.h"

namespace practicecore::detail {

std::vector<Finding> buildFindings(const Score& score, const PracticeReport& report, const PracticeOptions& options);

/// "F sharp", "B flat", "E natural".
std::string pitchClassWords(const SpelledPitch& p);

}  // namespace practicecore::detail
