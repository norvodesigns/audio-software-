#include "Fft.h"

#include <cmath>
#include <stdexcept>
#include <utility>

namespace repaircore::detail {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

RealFft::RealFft(int size) : n_(size), half_(size / 2) {
    if (size < 4 || (size & (size - 1)) != 0) throw std::invalid_argument("FFT size must be a power of two >= 4");
    int bits = 0;
    while ((1 << bits) < half_) ++bits;
    bitrev_.resize(static_cast<size_t>(half_));
    for (int i = 0; i < half_; ++i) {
        int r = 0;
        for (int b = 0; b < bits; ++b)
            if (i & (1 << b)) r |= 1 << (bits - 1 - b);
        bitrev_[static_cast<size_t>(i)] = r;
    }
    twRe_.resize(static_cast<size_t>(half_ > 1 ? half_ - 1 : 1));
    twIm_.resize(twRe_.size());
    for (int h = 1; h < half_; h <<= 1)
        for (int k = 0; k < h; ++k) {
            const double angle = -2.0 * kPi * static_cast<double>(k * (half_ / (2 * h))) / half_;
            twRe_[static_cast<size_t>(h - 1 + k)] = std::cos(angle);
            twIm_[static_cast<size_t>(h - 1 + k)] = std::sin(angle);
        }
    post_.resize(static_cast<size_t>(half_));
    for (int k = 0; k < half_; ++k) post_[static_cast<size_t>(k)] = std::polar(1.0, -2.0 * kPi * k / n_);
}

void RealFft::complexTransform(std::complex<double>* data, bool inverse) const {
    for (int i = 0; i < half_; ++i) {
        const int j = bitrev_[static_cast<size_t>(i)];
        if (j > i) std::swap(data[i], data[j]);
    }
    double* d = reinterpret_cast<double*>(data);
    const double sign = inverse ? -1.0 : 1.0;
    for (int h = 1; h < half_; h <<= 1) {
        const double* wre = twRe_.data() + (h - 1);
        const double* wim = twIm_.data() + (h - 1);
        for (int i = 0; i < half_; i += 2 * h) {
            double* a = d + 2 * i;
            double* b = d + 2 * (i + h);
            for (int k = 0; k < h; ++k) {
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
}

void RealFft::forward(const double* in, std::complex<double>* out) const {
    // Pack even/odd samples as one complex sequence of half the size.
    std::vector<std::complex<double>> z(static_cast<size_t>(half_));
    for (int i = 0; i < half_; ++i) z[static_cast<size_t>(i)] = {in[2 * i], in[2 * i + 1]};
    complexTransform(z.data(), false);
    for (int k = 0; k <= half_; ++k) {
        const auto zk = z[static_cast<size_t>(k % half_)];
        const auto zn = std::conj(z[static_cast<size_t>((half_ - k) % half_)]);
        const auto even = 0.5 * (zk + zn);
        const auto odd = std::complex<double>(0.0, -0.5) * (zk - zn);
        const auto w = k < half_ ? post_[static_cast<size_t>(k)] : std::complex<double>(-1.0, 0.0);
        out[k] = even + w * odd;
    }
}

void RealFft::inverse(const std::complex<double>* in, double* out) const {
    std::vector<std::complex<double>> z(static_cast<size_t>(half_));
    for (int k = 0; k < half_; ++k) {
        const auto xk = k == 0 ? std::complex<double>(in[0].real(), 0.0) : in[k];
        const auto xn = std::conj(k == 0 ? std::complex<double>(in[half_].real(), 0.0) : in[half_ - k]);
        const auto even = 0.5 * (xk + xn);
        const auto odd = 0.5 * (xk - xn) * std::conj(post_[static_cast<size_t>(k)]);
        z[static_cast<size_t>(k)] = even + std::complex<double>(0.0, 1.0) * odd;
    }
    complexTransform(z.data(), true);
    const double s = 2.0 / n_;
    for (int i = 0; i < half_; ++i) {
        out[2 * i] = z[static_cast<size_t>(i)].real() * s;
        out[2 * i + 1] = z[static_cast<size_t>(i)].imag() * s;
    }
}

}  // namespace repaircore::detail
