#pragma once

#include <cmath>
#include <vector>

#include "Events.h"

namespace repaircore::test {

constexpr double kPi = 3.14159265358979323846;

/// A violin-like phrase: notes with vibrato, harmonics, bow noise and rests, at about -20 dBFS RMS.
/// `restEvery` notes are followed by a rest of `restSeconds`.
inline std::vector<float> violinPhrase(double sr, double seconds, unsigned seed, int restEvery = 4, double restSeconds = 0.8) {
    tools::Rng rng(seed);
    const auto n = static_cast<size_t>(seconds * sr);
    std::vector<float> out(n, 0.0f);
    const double scale[] = {293.66, 329.63, 369.99, 392.0, 440.0, 493.88, 554.37, 587.33, 659.26, 739.99};
    double t = 0.2;
    int count = 0;
    while (t < seconds - 0.5) {
        const double dur = 0.35 + 0.8 * rng.uniform();
        const double f0 = scale[static_cast<int>(rng.uniform() * 10)];
        const double depth = 12.0 + 10.0 * rng.uniform(), rate = 5.0 + 1.5 * rng.uniform();
        double phase = 0;
        const auto s0 = static_cast<size_t>(t * sr), s1 = std::min(n, static_cast<size_t>((t + dur) * sr));
        for (size_t i = s0; i < s1; ++i) {
            const double lt = (i - s0) / sr;
            const double env = std::min(1.0, lt / 0.04) * std::min(1.0, (dur - lt) / 0.08);
            const double f = f0 * std::pow(2.0, depth * std::sin(2 * kPi * rate * lt) / 1200.0);
            phase += f / sr;
            double x = 0;
            for (int h = 1; h <= 12 && h * f < 0.45 * sr; ++h)
                x += std::sin(2 * kPi * h * phase) / std::pow(h, 1.1) * (h == 2 ? 1.2 : 1.0);
            x += 0.01 * rng.gauss();  // bow noise
            out[i] += static_cast<float>(0.08 * env * x);
        }
        t += dur;
        if (++count % restEvery == 0) t += restSeconds;
    }
    return out;
}

inline double rmsDb(const std::vector<float>& v, size_t from, size_t to) {
    double s = 0;
    for (size_t i = from; i < to && i < v.size(); ++i) s += double(v[i]) * v[i];
    return 10.0 * std::log10(std::max(1e-30, s / std::max<size_t>(1, to - from)));
}

inline double diffRmsDb(const std::vector<float>& a, const std::vector<float>& b, size_t from, size_t to) {
    double s = 0;
    for (size_t i = from; i < to && i < a.size(); ++i) s += (double(a[i]) - b[i]) * (double(a[i]) - b[i]);
    return 10.0 * std::log10(std::max(1e-30, s / std::max<size_t>(1, to - from)));
}

}  // namespace repaircore::test
