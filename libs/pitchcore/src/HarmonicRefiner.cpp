#include "HarmonicRefiner.h"

#include <algorithm>
#include <cmath>

namespace pitchcore::detail {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

HarmonicRefiner::HarmonicRefiner(double sampleRate)
    : sampleRate_(sampleRate),
      window_(Fft::nextPowerOfTwo(static_cast<int>(sampleRate * 0.04))),
      fftSize_(2 * window_),
      fft_(window_) {
    hann_.resize(static_cast<size_t>(window_));
    for (int i = 0; i < window_; ++i) hann_[static_cast<size_t>(i)] = 0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / window_);
    buf_.resize(static_cast<size_t>(window_));
    logMag_.resize(static_cast<size_t>(window_ + 1));
    twRe_.resize(static_cast<size_t>(window_ + 1));
    twIm_.resize(static_cast<size_t>(window_ + 1));
    for (int k = 0; k <= window_; ++k) {
        twRe_[static_cast<size_t>(k)] = std::cos(-2.0 * kPi * k / fftSize_);
        twIm_[static_cast<size_t>(k)] = std::sin(-2.0 * kPi * k / fftSize_);
    }
}

void HarmonicRefiner::spectrum(const float* x, std::int64_t n, std::int64_t center) {
    // Real-input FFT of size N = 2 * window (window zero-padded 2x) through one complex FFT of
    // size N / 2: pack even/odd samples as real/imaginary parts, then split the spectra.
    const int N = fftSize_, H = N / 2;
    const std::int64_t start = center - window_ / 2;
    auto sample = [&](int i) -> double {
        if (i >= window_) return 0.0;
        const std::int64_t idx = start + i;
        return (idx >= 0 && idx < n) ? x[idx] * hann_[static_cast<size_t>(i)] : 0.0;
    };
    for (int m = 0; m < H; ++m) buf_[static_cast<size_t>(m)] = {sample(2 * m), sample(2 * m + 1)};
    fft_.forward(buf_.data());
    for (int k = 0; k <= H; ++k) {
        const auto& zk = buf_[static_cast<size_t>(k % H)];
        const auto& zc = buf_[static_cast<size_t>((H - k) % H)];
        const double zr = zk.real(), zi = zk.imag(), cr = zc.real(), ci = -zc.imag();
        const double er = 0.5 * (zr + cr), ei = 0.5 * (zi + ci);  // spectrum of the even samples
        const double orr = 0.5 * (zi - ci), oi = -0.5 * (zr - cr);  // spectrum of the odd samples
        const double wr = twRe_[static_cast<size_t>(k)], wi = twIm_[static_cast<size_t>(k)];
        const double re = er + wr * orr - wi * oi, im = ei + wr * oi + wi * orr;
        logMag_[static_cast<size_t>(k)] = std::log(std::sqrt(re * re + im * im) + 1e-12);
    }
}

void HarmonicRefiner::harmonicPowers(const float* x, std::int64_t n, std::int64_t center, double f0, double* out, int count) {
    for (int i = 0; i < count; ++i) out[i] = 0.0;
    if (f0 <= 0.0) return;
    spectrum(x, n, center);
    const int N = fftSize_;
    const double binHz = sampleRate_ / N;
    const double fMax = std::min(6000.0, 0.45 * sampleRate_);
    for (int h = 1; h <= count && h * f0 < fMax; ++h) {
        const double fc = h * f0;
        const int k0 = std::max(1, static_cast<int>(std::floor(fc * 0.98 / binHz)));
        const int k1 = std::min(N / 2, static_cast<int>(std::ceil(fc * 1.02 / binHz)));
        double best = -1e300;
        for (int k = k0; k <= k1; ++k) best = std::max(best, logMag_[static_cast<size_t>(k)]);
        out[h - 1] = std::exp(2.0 * best);
    }
}

double HarmonicRefiner::refine(const float* x, std::int64_t n, std::int64_t center, double f0) {
    if (f0 <= 0.0) return f0;
    spectrum(x, n, center);
    const int N = fftSize_;
    const double binHz = sampleRate_ / N;

    // Hann main lobe half-width in Hz (two bins of the unpadded window).
    const double lobe = 2.0 * sampleRate_ / window_;
    const double semitone = std::exp2(1.0 / 12.0) - 1.0;
    const int hMin = std::max(1, static_cast<int>(std::ceil(1.5 * lobe / (semitone * f0))));
    const double fMax = std::min(6000.0, 0.45 * sampleRate_);
    double num = 0.0, den = 0.0;
    // Reference level: strongest component anywhere in the harmonic range (including the fundamental).
    double peakMax = -1e300;
    for (int k = std::max(1, static_cast<int>(0.5 * f0 / binHz)); k <= std::min(N / 2, static_cast<int>(fMax / binHz)); ++k)
        peakMax = std::max(peakMax, logMag_[static_cast<size_t>(k)]);
    struct H { double f; double logm; int h; };
    H hs[16];
    int count = 0;
    for (int h = hMin; h < hMin + 16 && h * f0 < fMax && count < 16; ++h) {
        const double fc = h * f0;
        const int k0 = std::max(1, static_cast<int>(std::floor(fc * std::exp2(-30.0 / 1200.0) / binHz)));
        const int k1 = std::min(N / 2 - 1, static_cast<int>(std::ceil(fc * std::exp2(30.0 / 1200.0) / binHz)));
        int best = -1;
        for (int k = k0; k <= k1; ++k)
            if (best < 0 || logMag_[static_cast<size_t>(k)] > logMag_[static_cast<size_t>(best)]) best = k;
        if (best <= k0 || best >= k1) continue;  // no interior peak
        const double a = logMag_[static_cast<size_t>(best - 1)], b = logMag_[static_cast<size_t>(best)],
                     c = logMag_[static_cast<size_t>(best + 1)];
        const double denom = a - 2.0 * b + c;
        if (denom >= 0.0) continue;
        // Require a real partial: clearly above the spectrum between partials.
        const int lo = std::max(1, static_cast<int>((h - 0.5) * f0 / binHz)), hi = std::min(N / 2, static_cast<int>((h + 0.5) * f0 / binHz));
        double floorLevel = 1e300;
        for (int k = lo; k <= hi; ++k) floorLevel = std::min(floorLevel, logMag_[static_cast<size_t>(k)]);
        if (b - floorLevel < 12.0 / 8.686) continue;
        const double p = 0.5 * (a - c) / denom;
        hs[count++] = {(best + p) * binHz, b - 0.25 * (a - c) * p, h};
    }
    for (int i = 0; i < count; ++i) {
        // Use partials within 40 dB of the strongest one, weighted by amplitude.
        if (hs[i].logm < peakMax - 40.0 / 8.686) continue;
        const double w = std::exp(hs[i].logm - peakMax) * hs[i].h;  // higher partials pin the period more finely
        num += w * hs[i].f / hs[i].h;
        den += w;
    }
    if (den <= 0.0 || count < 2) return f0;
    const double refined = num / den;
    if (std::abs(1200.0 * std::log2(refined / f0)) > 35.0) return f0;
    return refined;
}

int fixSubOctaves(const float* x, std::int64_t n, double sampleRate, int hopSize, double maxHz, std::vector<float>& f0) {
    constexpr double kOddBelowEven = 0.025;  // 16 dB
    constexpr double kContinuityCents = 80.0;
    HarmonicRefiner spec(sampleRate);
    const int T = static_cast<int>(f0.size());
    int changed = 0;
    int t = 0;
    while (t < T) {
        if (f0[static_cast<size_t>(t)] <= 0.0f) {
            ++t;
            continue;
        }
        const int s = t;
        ++t;
        while (t < T && f0[static_cast<size_t>(t)] > 0.0f &&
               std::abs(1200.0 * std::log2(static_cast<double>(f0[static_cast<size_t>(t)]) / f0[static_cast<size_t>(t - 1)])) <
                   kContinuityCents)
            ++t;
        // Run [s, t): harmonic power summed over (every other) frame.
        double P[8] = {};
        double maxF = 0.0;
        const int stride = t - s > 8 ? 2 : 1;
        for (int k = s; k < t; ++k) {
            maxF = std::max(maxF, static_cast<double>(f0[static_cast<size_t>(k)]));
            if ((k - s) % stride) continue;
            double p[8];
            spec.harmonicPowers(x, n, static_cast<std::int64_t>(k) * hopSize, f0[static_cast<size_t>(k)], p, 8);
            for (int i = 0; i < 8; ++i) P[i] += p[i];
        }
        float factor = 1.0f;
        const double odd1 = P[0] + P[2], even1 = P[1] + P[3];
        if (even1 > 0.0 && odd1 < kOddBelowEven * even1 && 2.0 * maxF <= maxHz) {
            factor = 2.0f;
            const double odd2 = P[1] + P[5], even2 = P[3] + P[7];  // harmonics 1, 3 vs 2, 4 of 2*f0
            if (even2 > 0.0 && odd2 < kOddBelowEven * even2 && 4.0 * maxF <= maxHz) factor = 4.0f;
        }
        if (factor != 1.0f) {
            for (int k = s; k < t; ++k) f0[static_cast<size_t>(k)] *= factor;
            changed += t - s;
        }
    }
    return changed;
}

}  // namespace pitchcore::detail
