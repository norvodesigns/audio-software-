#pragma once

#include <cmath>
#include <cstdint>
#include <vector>

namespace pitchcore::detail {

/// Kaiser-windowed sinc interpolator for band-limited fractional delays.
/// The kernel spans 2 * kHalfWidth taps; at integer positions it reduces exactly to a copy.
class SincInterpolator {
public:
    static constexpr int kHalfWidth = 16;
    static constexpr int kTaps = 2 * kHalfWidth;
    static constexpr int kPhases = 1024;

    static const SincInterpolator& instance();

    /// Taps for reading at integer index i plus fraction frac in [0, 1): y = sum_k x[i - kHalfWidth + 1 + k] * taps[k].
    void taps(double frac, float* out) const;

    /// Interpolated value of x at fractional position pos (zero outside [0, n)).
    float read(const float* x, std::int64_t n, double pos) const;

    /// Band-limited interpolation of a double-valued sequence (used for autocorrelation refinement).
    /// Outside [0, n) the sequence is mirrored around 0 (autocorrelations are symmetric) and zero past n.
    double readSymmetric(const double* x, int n, double pos) const;

    /// Raw kernel value h(t) (t in samples).
    static double kernel(double t);

private:
    SincInterpolator();
    std::vector<float> table_;  // (kPhases + 1) x kTaps
};

/// Apply precomputed taps at integer position i (zero outside [0, n)).
inline float applyTaps(const float* x, std::int64_t n, std::int64_t i, const float* taps) {
    const std::int64_t first = i - SincInterpolator::kHalfWidth + 1;
    float acc = 0.0f;
    if (first >= 0 && first + SincInterpolator::kTaps <= n) {
        const float* p = x + first;
        for (int k = 0; k < SincInterpolator::kTaps; ++k) acc += p[k] * taps[k];
    } else {
        for (int k = 0; k < SincInterpolator::kTaps; ++k) {
            const std::int64_t idx = first + k;
            if (idx >= 0 && idx < n) acc += x[idx] * taps[k];
        }
    }
    return acc;
}

}  // namespace pitchcore::detail
