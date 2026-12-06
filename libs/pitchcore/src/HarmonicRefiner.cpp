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
      fft_(2 * window_) {
    hann_.resize(static_cast<size_t>(window_));
    for (int i = 0; i < window_; ++i) hann_[static_cast<size_t>(i)] = 0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / window_);
    buf_.resize(static_cast<size_t>(2 * window_));
    logMag_.resize(static_cast<size_t>(window_ + 1));
}

double HarmonicRefiner::refine(const float* x, std::int64_t n, std::int64_t center, double f0) {
    if (f0 <= 0.0) return f0;
    const int N = fft_.size();
    const std::int64_t start = center - window_ / 2;
    for (int i = 0; i < N; ++i) {
        double v = 0.0;
        if (i < window_) {
            const std::int64_t idx = start + i;
            if (idx >= 0 && idx < n) v = x[idx] * hann_[static_cast<size_t>(i)];
        }
        buf_[static_cast<size_t>(i)] = v;
    }
    fft_.forward(buf_.data());
    const double binHz = sampleRate_ / N;
    for (int k = 0; k <= N / 2; ++k) logMag_[static_cast<size_t>(k)] = std::log(std::abs(buf_[static_cast<size_t>(k)]) + 1e-12);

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

}  // namespace pitchcore::detail
