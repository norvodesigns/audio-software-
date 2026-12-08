#include "Common.h"

namespace repaircore::detail {

StftGrid::StftGrid(double sr) : sampleRate(sr) {
    fftSize = sr <= 50000.0 ? 2048 : sr <= 100000.0 ? 4096 : 8192;
    hop = fftSize / 4;
    window.resize(static_cast<size_t>(fftSize));
    windowEnergy = 0.0;
    for (int i = 0; i < fftSize; ++i) {
        const double hann = 0.5 - 0.5 * std::cos(2.0 * kPi * i / fftSize);
        window[static_cast<size_t>(i)] = std::sqrt(hann);
        windowEnergy += hann;
    }
}

int StftGrid::binOf(double hz) const {
    const int k = static_cast<int>(std::lround(hz * fftSize / sampleRate));
    return std::clamp(k, 0, numBins() - 1);
}

namespace {
SampleIndex floorDiv(SampleIndex a, SampleIndex b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
}

SampleIndex StftGrid::firstFrameTouching(SampleIndex sample) const {
    // Smallest t with frameStart(t) + fftSize > sample, i.e. t * hop > sample - fftSize / 2.
    return floorDiv(sample - fftSize / 2, hop) + 1;
}

SampleIndex StftGrid::lastFrameTouching(SampleIndex end) const {
    // Largest t with frameStart(t) < end, i.e. t * hop < end + fftSize / 2.
    return floorDiv(end + fftSize / 2 - 1, hop);
}

void analyseFrame(const StftGrid& grid, const RealFft& fft, const float* channel, SampleIndex bufStart,
                  SampleIndex bufLen, SampleIndex sourceLength, SampleIndex frame, std::vector<double>& scratch,
                  std::complex<double>* out) {
    const int n = grid.fftSize;
    scratch.resize(static_cast<size_t>(n));
    const SampleIndex s0 = grid.frameStart(frame);
    for (int i = 0; i < n; ++i) {
        const SampleIndex s = s0 + i;
        double v = 0.0;
        if (s >= 0 && s < sourceLength && s >= bufStart && s < bufStart + bufLen)
            v = static_cast<double>(channel[s - bufStart]);
        scratch[static_cast<size_t>(i)] = v * grid.window[static_cast<size_t>(i)];
    }
    fft.forward(scratch.data(), out);
}

std::vector<double> profileToBins(const NoiseProfile& profile, const StftGrid& grid) {
    std::vector<double> out(static_cast<size_t>(grid.numBins()));
    for (int k = 0; k < grid.numBins(); ++k)
        out[static_cast<size_t>(k)] = fromDb(profile.levelAt(std::max(grid.binHz(k), 1.0)));
    return out;
}

NoiseProfile profileFromBins(const std::vector<double>& binPower, const StftGrid& grid) {
    NoiseProfile p;
    const int bins = grid.numBins();
    int k = 1;
    while (k < bins) {
        const double hz = grid.binHz(k);
        // Width of a 1/24-octave band here, in bins (at least one).
        const int width = std::max(1, static_cast<int>(std::floor(hz * (std::pow(2.0, 1.0 / 24.0) - 1.0) * grid.fftSize / grid.sampleRate)));
        const int end = std::min(bins, k + width);
        double sum = 0.0, hzSum = 0.0;
        for (int j = k; j < end; ++j) {
            sum += binPower[static_cast<size_t>(j)];
            hzSum += grid.binHz(j);
        }
        p.frequencyHz.push_back(static_cast<float>(hzSum / (end - k)));
        p.levelDb.push_back(static_cast<float>(toDb(sum / (end - k))));
        k = end;
    }
    return p;
}

double percentile(std::vector<double>& values, double fraction) {
    if (values.empty()) return 0.0;
    const auto idx = static_cast<size_t>(std::clamp(fraction, 0.0, 1.0) * static_cast<double>(values.size() - 1));
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(idx), values.end());
    return values[idx];
}

double interpolatedPercentile(std::vector<double>& values, double fraction) {
    if (values.empty()) return 0.0;
    const double pos = std::clamp(fraction, 0.0, 1.0) * static_cast<double>(values.size() - 1);
    const auto lo = static_cast<size_t>(pos);
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(lo), values.end());
    const double a = values[lo];
    if (lo + 1 >= values.size()) return a;
    const double b = *std::min_element(values.begin() + static_cast<std::ptrdiff_t>(lo) + 1, values.end());
    return a + (pos - static_cast<double>(lo)) * (b - a);
}

}  // namespace repaircore::detail
