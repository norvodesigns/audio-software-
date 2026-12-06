#pragma once

#include <complex>
#include <cstdint>
#include <vector>

#include "Fft.h"

namespace pitchcore::detail {

/// Refines a frame's f0 from the frequencies of its upper harmonics (Hann window, zero-padded FFT,
/// log-parabolic peak interpolation). Only harmonics far enough apart from where a neighbouring
/// semitone's partials would fall are used, so the reverb tail of the previous note (which biases a
/// time-domain periodicity estimate toward itself) is largely ignored.
class HarmonicRefiner {
public:
    explicit HarmonicRefiner(double sampleRate);
    /// Returns the refined f0, or `f0` unchanged when the harmonics are not reliable.
    double refine(const float* x, std::int64_t n, std::int64_t center, double f0);

private:
    double sampleRate_;
    int window_;
    Fft fft_;
    std::vector<double> hann_;
    std::vector<std::complex<double>> buf_;
    std::vector<double> logMag_;
};

}  // namespace pitchcore::detail
