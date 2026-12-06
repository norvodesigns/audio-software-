#pragma once

#include <complex>
#include <vector>

namespace pitchcore::detail {

/// Minimal iterative radix-2 complex FFT (double precision). Not thread-safe per instance;
/// create one per worker.
class Fft {
public:
    explicit Fft(int size);
    int size() const { return n_; }
    /// In-place forward transform (no scaling).
    void forward(std::complex<double>* data) const;
    /// In-place inverse transform, scaled by 1/N.
    void inverse(std::complex<double>* data) const;

    static int nextPowerOfTwo(int v);

private:
    void transform(std::complex<double>* data, bool inverse) const;
    int n_;
    std::vector<int> bitrev_;
    // Twiddles of every stage stored contiguously (stage with half-size h starts at h - 1), split
    // into real and imaginary parts so the butterflies stream through memory.
    std::vector<double> twRe_, twIm_;
};

}  // namespace pitchcore::detail
