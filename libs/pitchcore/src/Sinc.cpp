#include "Sinc.h"

namespace pitchcore::detail {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kKaiserBeta = 8.6;

double besselI0(double x) {
    double sum = 1.0, term = 1.0;
    const double q = x * x / 4.0;
    for (int k = 1; k < 64; ++k) {
        term *= q / (static_cast<double>(k) * k);
        sum += term;
        if (term < sum * 1e-17) break;
    }
    return sum;
}
}  // namespace

double SincInterpolator::kernel(double t) {
    const double h = static_cast<double>(kHalfWidth);
    if (std::abs(t) >= h) return 0.0;
    const double sinc = (t == 0.0) ? 1.0 : std::sin(kPi * t) / (kPi * t);
    const double r = t / h;
    const double w = besselI0(kKaiserBeta * std::sqrt(std::max(0.0, 1.0 - r * r))) / besselI0(kKaiserBeta);
    return sinc * w;
}

SincInterpolator::SincInterpolator() : table_(static_cast<size_t>((kPhases + 1) * kTaps)) {
    for (int p = 0; p <= kPhases; ++p) {
        const double frac = static_cast<double>(p) / kPhases;
        double h[kTaps];
        double sum = 0.0;
        for (int k = 0; k < kTaps; ++k) {
            // tap k multiplies x[i - H + 1 + k]; distance from read position = frac - (k - H + 1)
            h[k] = kernel(frac - static_cast<double>(k - kHalfWidth + 1));
            sum += h[k];
        }
        // Unity DC gain at every phase: interpolating slowly varying data (autocorrelations near
        // their peak, low notes) must not pick up a phase-dependent gain ripple.
        for (int k = 0; k < kTaps; ++k) table_[static_cast<size_t>(p * kTaps + k)] = static_cast<float>(h[k] / sum);
    }
}

const SincInterpolator& SincInterpolator::instance() {
    static const SincInterpolator inst;
    return inst;
}

void SincInterpolator::taps(double frac, float* out) const {
    if (frac <= 0.0) {
        for (int k = 0; k < kTaps; ++k) out[k] = 0.0f;
        out[kHalfWidth - 1] = 1.0f;
        return;
    }
    const double pos = frac * kPhases;
    int p = static_cast<int>(pos);
    if (p >= kPhases) p = kPhases - 1;
    const float a = static_cast<float>(pos - p);
    const float* t0 = &table_[static_cast<size_t>(p * kTaps)];
    const float* t1 = t0 + kTaps;
    for (int k = 0; k < kTaps; ++k) out[k] = t0[k] + a * (t1[k] - t0[k]);
}

float SincInterpolator::read(const float* x, std::int64_t n, double pos) const {
    const double fl = std::floor(pos);
    const std::int64_t i = static_cast<std::int64_t>(fl);
    const double frac = pos - fl;
    if (frac == 0.0) return (i >= 0 && i < n) ? x[i] : 0.0f;
    float tp[kTaps];
    taps(frac, tp);
    return applyTaps(x, n, i, tp);
}

double SincInterpolator::readSymmetric(const double* x, int n, double pos) const {
    const double fl = std::floor(pos);
    const int i = static_cast<int>(fl);
    const double frac = pos - fl;
    float tp[kTaps];
    taps(frac, tp);
    double acc = 0.0;
    for (int k = 0; k < kTaps; ++k) {
        int idx = i - kHalfWidth + 1 + k;
        if (idx < 0) idx = -idx;
        if (idx < n) acc += x[idx] * static_cast<double>(tp[k]);
    }
    return acc;
}

}  // namespace pitchcore::detail
