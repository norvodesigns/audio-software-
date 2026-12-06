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

    /// Spectral power at the first `count` harmonics of f0 (strongest bin within +-2%; 0 above the
    /// analysis band): out[k - 1] is the power at k*f0.
    void harmonicPowers(const float* x, std::int64_t n, std::int64_t center, double f0, double* out, int count);

private:
    void spectrum(const float* x, std::int64_t n, std::int64_t center);

    double sampleRate_;
    int window_;
    int fftSize_;  ///< Zero-padded real FFT size (2 x window); computed with a complex FFT of half that size.
    Fft fft_;
    std::vector<double> twRe_, twIm_;
    std::vector<double> hann_;
    std::vector<std::complex<double>> buf_;
    std::vector<double> logMag_;
};

/// Fixes stretches of a pitch track that sit one or two octaves below the played note (period
/// doubling in the time-domain tracker: a note an octave or two above still ringing in the room
/// can make the waveform repeat only every second period). A real note at the low pitch has
/// energy at its 1st and 3rd harmonics; a doubled track has (almost) none there. A run of frames
/// with continuous pitch is moved up an octave when its 1st + 3rd harmonics are more than 16 dB
/// below its 2nd + 4th (and again for two octaves), as long as the result stays below maxHz.
/// Returns the number of frames changed.
int fixSubOctaves(const float* x, std::int64_t n, double sampleRate, int hopSize, double maxHz, std::vector<float>& f0);

}  // namespace pitchcore::detail
