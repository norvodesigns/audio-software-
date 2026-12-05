// Small WAV reader/writer for the pitchcore command-line tool and tests (not part of the library).
#pragma once

#include <string>
#include <vector>

namespace pitchcore::tools {

struct AudioData {
    double sampleRate = 48000.0;
    std::vector<std::vector<float>> channels;  // non-interleaved
    std::size_t numSamples() const { return channels.empty() ? 0 : channels[0].size(); }
    std::vector<const float*> pointers() const;
};

/// Reads PCM 16/24/32-bit and IEEE float 32/64-bit WAV (including WAVE_FORMAT_EXTENSIBLE).
bool readWav(const std::string& path, AudioData& out, std::string* error = nullptr);

/// Writes 32-bit float (bitsPerSample = 32) or 24-bit PCM (bitsPerSample = 24) WAV.
bool writeWav(const std::string& path, const AudioData& audio, int bitsPerSample = 32, std::string* error = nullptr);

}  // namespace pitchcore::tools
