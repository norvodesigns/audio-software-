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
    twRe_.resize(static_cast<size_t>(size - 1));
    twIm_.resize(static_cast<size_t>(size - 1));
    const double pi = 3.14159265358979323846;
    for (int half = 1; half < size; half <<= 1) {
        for (int k = 0; k < half; ++k) {
            // Same angle as exp(-2 pi i k step / n) with step = n / (2 half), computed on the full grid.
            const double angle = -2.0 * pi * static_cast<double>(k * (size / (2 * half))) / size;
            twRe_[static_cast<size_t>(half - 1 + k)] = std::cos(angle);
            twIm_[static_cast<size_t>(half - 1 + k)] = std::sin(angle);
        }
    }
}

void Fft::transform(std::complex<double>* data, bool inverse) const {
    for (int i = 0; i < n_; ++i) {
        const int j = bitrev_[static_cast<size_t>(i)];
        if (j > i) std::swap(data[i], data[j]);
    }
    // Plain real arithmetic on the interleaved array: std::complex multiplication goes through the
    // slow NaN/inf-checking __muldc3 path unless fast-math is enabled.
    double* d = reinterpret_cast<double*>(data);
    const double sign = inverse ? -1.0 : 1.0;
    for (int half = 1; half < n_; half <<= 1) {
        const double* wre = twRe_.data() + (half - 1);
        const double* wim = twIm_.data() + (half - 1);
        const int len = 2 * half;
        for (int i = 0; i < n_; i += len) {
            double* a = d + 2 * i;
            double* b = d + 2 * (i + half);
            for (int k = 0; k < half; ++k) {
                const double wr = wre[k], wi = sign * wim[k];
                const double br = b[2 * k], bi = b[2 * k + 1];
                const double tr = wr * br - wi * bi, ti = wr * bi + wi * br;
                const double ar = a[2 * k], ai = a[2 * k + 1];
                b[2 * k] = ar - tr;
                b[2 * k + 1] = ai - ti;
                a[2 * k] = ar + tr;
                a[2 * k + 1] = ai + ti;
            }
        }
    }
    if (inverse) {
        const double s = 1.0 / n_;
        for (int i = 0; i < 2 * n_; ++i) d[i] *= s;
    }
}

void Fft::forward(std::complex<double>* data) const { transform(data, false); }
void Fft::inverse(std::complex<double>* data) const { transform(data, true); }

}  // namespace pitchcore::detail
