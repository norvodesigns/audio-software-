// Synthetic noises for repaircore's tests and evaluation tool (not part of the library):
// bow clicks, page turns, chair creaks, breaths, coughs, rumble and room noise.
#pragma once

#include <cstdint>
#include <vector>

namespace repaircore::tools {

struct Rng {
    std::uint64_t state;
    explicit Rng(std::uint64_t seed) : state(seed * 2654435761ull + 0x9E3779B97F4A7C15ull) {}
    double uniform();  // [0, 1)
    double gauss();    // standard normal
};

std::vector<float> bowClick(double sr, Rng& rng);                     // peak 1
std::vector<float> pageTurn(double sr, double seconds, Rng& rng);     // RMS 1 (all below)
std::vector<float> chairCreak(double sr, double seconds, Rng& rng);
std::vector<float> breath(double sr, double seconds, Rng& rng);
std::vector<float> cough(double sr, Rng& rng);
std::vector<float> rumble(double sr, double seconds, Rng& rng);
std::vector<float> roomNoise(double sr, size_t numSamples, Rng& rng);

void addScaled(std::vector<float>& dst, std::int64_t at, const std::vector<float>& event, double gain);

}  // namespace repaircore::tools
