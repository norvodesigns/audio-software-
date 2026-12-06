#include "Spectral.h"

#include <algorithm>
#include <cmath>

namespace practicecore::dsp {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

int nextPow2(int v) {
    int p = 1;
    while (p < v) p <<= 1;
    return p;
}

Fft::Fft(int size) : n_(nextPow2(std::max(2, size))) {
    bitrev_.resize(static_cast<size_t>(n_));
    int bits = 0;
    while ((1 << bits) < n_) ++bits;
    for (int i = 0; i < n_; ++i) {
        int r = 0;
        for (int b = 0; b < bits; ++b)
            if (i & (1 << b)) r |= 1 << (bits - 1 - b);
        bitrev_[static_cast<size_t>(i)] = r;
    }
    twiddle_.resize(static_cast<size_t>(n_ / 2));
    for (int i = 0; i < n_ / 2; ++i)
        twiddle_[static_cast<size_t>(i)] = std::polar(1.0, -2.0 * kPi * i / n_);
}

void Fft::forward(std::vector<std::complex<double>>& a) const {
    for (int i = 0; i < n_; ++i) {
        const int j = bitrev_[static_cast<size_t>(i)];
        if (i < j) std::swap(a[static_cast<size_t>(i)], a[static_cast<size_t>(j)]);
    }
    // Plain real arithmetic: std::complex multiplication goes through the slow NaN/inf-checking
    // path (__muldc3) unless the whole build uses fast-math.
    double* d = reinterpret_cast<double*>(a.data());
    const double* tw = reinterpret_cast<const double*>(twiddle_.data());
    for (int len = 2; len <= n_; len <<= 1) {
        const int half = len / 2;
        const int step = n_ / len;
        for (int i = 0; i < n_; i += len)
            for (int k = 0; k < half; ++k) {
                const double wr = tw[2 * k * step], wi = tw[2 * k * step + 1];
                double* u = d + 2 * (i + k);
                double* v = d + 2 * (i + k + half);
                const double vr = v[0] * wr - v[1] * wi;
                const double vi = v[0] * wi + v[1] * wr;
                v[0] = u[0] - vr;
                v[1] = u[1] - vi;
                u[0] += vr;
                u[1] += vi;
            }
    }
}

std::vector<double> hann(int n) {
    std::vector<double> w(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) w[static_cast<size_t>(i)] = 0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / n);
    return w;
}

std::vector<double> blackmanHarris(int n) {
    std::vector<double> w(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        const double x = 2.0 * kPi * (i + 0.5) / n;
        w[static_cast<size_t>(i)] = 0.35875 - 0.48829 * std::cos(x) + 0.14128 * std::cos(2 * x) - 0.01168 * std::cos(3 * x);
    }
    return w;
}

void magnitudeSpectrum(const float* signal, long long total, long long first, const std::vector<double>& window,
                       const Fft& fft, std::vector<double>& mag, std::vector<std::complex<double>>& scratch) {
    const int n = fft.size();
    const int len = static_cast<int>(window.size());
    scratch.assign(static_cast<size_t>(n), {0.0, 0.0});
    for (int i = 0; i < len; ++i) {
        const long long s = first + i;
        if (s >= 0 && s < total) scratch[static_cast<size_t>(i)] = {signal[s] * window[static_cast<size_t>(i)], 0.0};
    }
    fft.forward(scratch);
    mag.resize(static_cast<size_t>(n / 2 + 1));
    for (int k = 0; k <= n / 2; ++k) {
        const auto& c = scratch[static_cast<size_t>(k)];
        mag[static_cast<size_t>(k)] = std::sqrt(c.real() * c.real() + c.imag() * c.imag());
    }
}

void parabolicPeak(const std::vector<double>& mag, int k, double& binOut, double& logMagOut) {
    const int n = static_cast<int>(mag.size());
    if (k <= 0 || k >= n - 1) {
        binOut = k;
        logMagOut = std::log(mag[static_cast<size_t>(std::clamp(k, 0, n - 1))] + 1e-12);
        return;
    }
    const double a = std::log(mag[static_cast<size_t>(k - 1)] + 1e-12);
    const double b = std::log(mag[static_cast<size_t>(k)] + 1e-12);
    const double c = std::log(mag[static_cast<size_t>(k + 1)] + 1e-12);
    const double den = a - 2 * b + c;
    double p = den < 0 ? 0.5 * (a - c) / den : 0.0;
    p = std::clamp(p, -0.5, 0.5);
    binOut = k + p;
    logMagOut = b - 0.25 * (a - c) * p;
}

}  // namespace practicecore::dsp
