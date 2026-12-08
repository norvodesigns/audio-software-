#pragma once

#include <complex>
#include <vector>

namespace repaircore::detail {

/// Real FFT of a power-of-two size (double precision), via a half-size complex transform.
/// Instances are immutable after construction and safe to share between threads.
class RealFft {
public:
    explicit RealFft(int size);
    int size() const { return n_; }
    int numBins() const { return n_ / 2 + 1; }

    /// `in` holds size() samples; `out` receives numBins() bins (no scaling).
    void forward(const double* in, std::complex<double>* out) const;
    /// `in` holds numBins() bins (imaginary parts of DC and Nyquist ignored); `out` receives
    /// size() samples, scaled by 1/size() so forward then inverse is the identity.
    void inverse(const std::complex<double>* in, double* out) const;

private:
    void complexTransform(std::complex<double>* data, bool inverse) const;

    int n_ = 0, half_ = 0;
    std::vector<int> bitrev_;
    std::vector<double> twRe_, twIm_;           // complex transform of size half_
    std::vector<std::complex<double>> post_;    // real-FFT split twiddles, half_ entries
};

}  // namespace repaircore::detail
