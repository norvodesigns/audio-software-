// Small FFT and windowing helpers (internal).
#pragma once

#include <complex>
#include <vector>

namespace practicecore::dsp {

/// In-place iterative radix-2 complex FFT of a fixed power-of-two size.
class Fft {
public:
    explicit Fft(int size);
    int size() const { return n_; }
    void forward(std::vector<std::complex<double>>& data) const;

private:
    int n_;
    std::vector<int> bitrev_;
    std::vector<std::complex<double>> twiddle_;
};

int nextPow2(int v);
std::vector<double> hann(int n);
/// Blackman-Harris (4-term): low sidelobes for accurate partial peak picking.
std::vector<double> blackmanHarris(int n);

/// Magnitude spectrum (bins 0..N/2) of `len` samples starting at `first` (zero outside [0, total)),
/// windowed by `window` (size len) and zero-padded to fft.size().
void magnitudeSpectrum(const float* signal, long long total, long long first, const std::vector<double>& window,
                       const Fft& fft, std::vector<double>& mag, std::vector<std::complex<double>>& scratch);

/// Parabolic interpolation of a peak on log magnitude around bin k: returns fractional bin and the
/// interpolated log-magnitude.
void parabolicPeak(const std::vector<double>& mag, int k, double& binOut, double& logMagOut);

}  // namespace practicecore::dsp
