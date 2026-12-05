#include "Fft.h"

#include <cmath>
#include <stdexcept>
#include <utility>

namespace pitchcore::detail {

int Fft::nextPowerOfTwo(int v) {
    int n = 1;
    while (n < v) n <<= 1;
    return n;
}

Fft::Fft(int size) : n_(size) {
    if (size < 2 || (size & (size - 1)) != 0) throw std::invalid_argument("FFT size must be a power of two");
    int bits = 0;
    while ((1 << bits) < size) ++bits;
    bitrev_.resize(static_cast<size_t>(size));
    for (int i = 0; i < size; ++i) {
        int r = 0;
        for (int b = 0; b < bits; ++b)
            if (i & (1 << b)) r |= 1 << (bits - 1 - b);
        bitrev_[static_cast<size_t>(i)] = r;
    }
    twiddles_.resize(static_cast<size_t>(size / 2));
    const double pi = 3.14159265358979323846;
    for (int k = 0; k < size / 2; ++k)
        twiddles_[static_cast<size_t>(k)] = std::polar(1.0, -2.0 * pi * k / size);
}

void Fft::transform(std::complex<double>* data, bool inverse) const {
    for (int i = 0; i < n_; ++i) {
        const int j = bitrev_[static_cast<size_t>(i)];
        if (j > i) std::swap(data[i], data[j]);
    }
    for (int len = 2; len <= n_; len <<= 1) {
        const int half = len / 2;
        const int step = n_ / len;
        for (int i = 0; i < n_; i += len) {
            for (int k = 0; k < half; ++k) {
                std::complex<double> w = twiddles_[static_cast<size_t>(k * step)];
                if (inverse) w = std::conj(w);
                const std::complex<double> t = w * data[i + k + half];
                data[i + k + half] = data[i + k] - t;
                data[i + k] += t;
            }
        }
    }
    if (inverse) {
        const double s = 1.0 / n_;
        for (int i = 0; i < n_; ++i) data[i] *= s;
    }
}

void Fft::forward(std::complex<double>* data) const { transform(data, false); }
void Fft::inverse(std::complex<double>* data) const { transform(data, true); }

}  // namespace pitchcore::detail
