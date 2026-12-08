#pragma once

#include <algorithm>
#include <cmath>
#include <complex>
#include <vector>

#include "Fft.h"
#include "repaircore/Types.h"

namespace repaircore::detail {

constexpr double kPi = 3.14159265358979323846;

/// The STFT used everywhere: about 46 ms frames, 75 % overlap, sqrt-Hann analysis and synthesis
/// windows (perfect reconstruction). Frame t is centred on sample t * hop; samples outside the
/// source count as silence.
struct StftGrid {
    int fftSize = 2048;
    int hop = 512;
    double sampleRate = 48000.0;
    std::vector<double> window;  // sqrt of the periodic Hann window
    double windowEnergy = 1.0;   // sum of window^2 (= fftSize / 2)

    explicit StftGrid(double sr);

    int numBins() const { return fftSize / 2 + 1; }
    double binHz(int k) const { return k * sampleRate / fftSize; }
    int binOf(double hz) const;  // nearest bin, clamped
    SampleIndex frameStart(SampleIndex t) const { return t * hop - fftSize / 2; }
    SampleIndex numFrames(SampleIndex numSamples) const { return (numSamples + hop - 1) / hop + 1; }
    /// First frame whose window reaches past `sample` (can be negative near the start).
    SampleIndex firstFrameTouching(SampleIndex sample) const;
    /// Last frame whose window starts before `end`.
    SampleIndex lastFrameTouching(SampleIndex end) const;
};

/// Reads one windowed frame of `channel` (held for samples [bufStart, bufStart + bufLen)) and
/// transforms it. Samples outside the buffer or the source are zero.
void analyseFrame(const StftGrid& grid, const RealFft& fft, const float* channel, SampleIndex bufStart,
                  SampleIndex bufLen, SampleIndex sourceLength, SampleIndex frame, std::vector<double>& scratch,
                  std::complex<double>* out);

/// Power of each bin, normalised so white noise of variance v reads v.
inline double binPower(const std::complex<double>& x, double windowEnergy) { return std::norm(x) / windowEnergy; }

inline double toDb(double power) { return 10.0 * std::log10(std::max(power, 1e-20)); }
inline double fromDb(double db) { return std::pow(10.0, db / 10.0); }

/// Profile sampled at every bin of `grid` (power, linear).
std::vector<double> profileToBins(const NoiseProfile& profile, const StftGrid& grid);
/// Compact profile from per-bin powers: every bin up to ~600 Hz, then 1/24-octave bands.
NoiseProfile profileFromBins(const std::vector<double>& binPower, const StftGrid& grid);

/// Value below which `fraction` of the values lie (values is reordered).
double percentile(std::vector<double>& values, double fraction);
/// The same, interpolated linearly between the two nearest values (values is reordered).
double interpolatedPercentile(std::vector<double>& values, double fraction);

inline void checkProgress(const ProgressCallback& progress, double value) {
    if (progress && !progress(value)) throw Cancelled();
}

}  // namespace repaircore::detail
