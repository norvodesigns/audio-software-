// Minimal WAV reader/writer for the practicecore command-line tool and tests (PCM 16/24/32-bit,
// IEEE float 32/64-bit, WAVE_FORMAT_EXTENSIBLE). The app itself reads audio through JUCE.
#pragma once

#include <string>
#include <vector>

namespace wav {

struct Audio {
    double sampleRate = 0.0;
    std::vector<std::vector<float>> channels;
    long long numSamples() const { return channels.empty() ? 0 : static_cast<long long>(channels[0].size()); }
};

bool read(const std::string& path, Audio& out, std::string* error = nullptr);
/// Writes 32-bit float WAV.
bool write(const std::string& path, const Audio& audio, std::string* error = nullptr);

}  // namespace wav
