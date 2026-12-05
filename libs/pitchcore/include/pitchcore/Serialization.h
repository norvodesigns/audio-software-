#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "pitchcore/Correction.h"
#include "pitchcore/Types.h"

namespace pitchcore {

/// JSON form of an Analysis (human readable, larger).
std::string toJson(const Analysis& analysis);
bool fromJson(const std::string& json, Analysis& out, std::string* error = nullptr);

/// Compact little-endian binary form of an Analysis for sidecar files (~20 bytes per 5 ms frame).
std::vector<std::uint8_t> toBinary(const Analysis& analysis);
bool fromBinary(const std::uint8_t* data, std::size_t size, Analysis& out, std::string* error = nullptr);

/// JSON form of the user's edits (settings + per-note edits). Small; meant for the session file.
std::string toJson(const PitchEdit& edit);
bool fromJson(const std::string& json, PitchEdit& out, std::string* error = nullptr);

}  // namespace pitchcore
