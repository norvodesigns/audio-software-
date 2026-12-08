#include "Spectral.h"

namespace repaircore::detail {

void spectralFloor(const double* power, int bins, int radius, std::vector<double>& out) {
    std::vector<double> eroded(static_cast<size_t>(bins));
    out.resize(static_cast<size_t>(bins));
    for (int k = 0; k < bins; ++k) {
        double m = power[k];
        for (int j = std::max(0, k - radius); j <= std::min(bins - 1, k + radius); ++j) m = std::min(m, power[j]);
        eroded[static_cast<size_t>(k)] = m;
    }
    for (int k = 0; k < bins; ++k) {
        double m = eroded[static_cast<size_t>(k)];
        for (int j = std::max(0, k - radius); j <= std::min(bins - 1, k + radius); ++j) m = std::max(m, eroded[static_cast<size_t>(j)]);
        out[static_cast<size_t>(k)] = std::min(m, power[k]);
    }
}

bool findMusic(const double* power, const std::vector<double>& floor, const StftGrid& grid, std::vector<char>& peak,
               std::vector<char>& harmonic, std::vector<double>* f0s) {
    const int bins = grid.numBins();
    bool found = false;
    if (f0s != nullptr) f0s->clear();
    peak.assign(static_cast<size_t>(bins), 0);
    harmonic.assign(static_cast<size_t>(bins), 0);

    // The opened floor dips a lot from bin to bin; peaks are judged against its local average.
    std::vector<double> ref(static_cast<size_t>(bins));
    {
        constexpr int half = 6;
        double sum = 0.0;
        int count = 0;
        for (int k = 0; k < std::min(bins, half); ++k, ++count) sum += floor[static_cast<size_t>(k)];
        for (int k = 0; k < bins; ++k) {
            if (k + half < bins) { sum += floor[static_cast<size_t>(k + half)]; ++count; }
            if (k - half - 1 >= 0) { sum -= floor[static_cast<size_t>(k - half - 1)]; --count; }
            ref[static_cast<size_t>(k)] = sum / std::max(1, count);
        }
    }

    struct Peak { int bin; double hz; double weight; bool used; bool strong; };
    std::vector<Peak> peaks;
    const int maxBin = grid.binOf(std::min(12000.0, 0.45 * grid.sampleRate));
    for (int k = 2; k < maxBin; ++k) {
        const double p = power[k];
        if (p <= power[k - 1] || p < power[k + 1]) continue;
        const double prominence = p / std::max(ref[static_cast<size_t>(k)], 1e-30);
        if (prominence < 4.0) continue;  // 6 dB
        // Parabolic interpolation of the peak frequency (in dB).
        const double a = toDb(power[k - 1]), b = toDb(p), c = toDb(power[k + 1]);
        const double d = (a - 2 * b + c) != 0.0 ? 0.5 * (a - c) / (a - 2 * b + c) : 0.0;
        // Only clear partials (18 dB over the floor, about 10 dB over the noise) can define a
        // series: random noise peaks would line up with some harmonics by chance.
        peaks.push_back({k, grid.binHz(k) + std::clamp(d, -0.5, 0.5) * grid.sampleRate / grid.fftSize, std::log10(prominence), false,
                         prominence >= 63.0});
        for (int j = std::max(0, k - 2); j <= std::min(bins - 1, k + 2); ++j) peak[static_cast<size_t>(j)] = 1;
    }
    // Weaker peaks can't define a series, but those on a series found from the strong ones are
    // partials too (the quiet upper harmonics).
    std::vector<Peak> weak;
    for (const auto& p : peaks)
        if (!p.strong && p.weight >= 1.0) weak.push_back(p);  // 10 dB over the floor
    peaks.erase(std::remove_if(peaks.begin(), peaks.end(), [](const Peak& p) { return !p.strong; }), peaks.end());
    if (peaks.size() < 3) return false;

    // Harmonic sieve: try f0 = (one of the strongest peaks) / h and count the peaks that sit on
    // its harmonics. Up to two series (double stops).
    std::vector<size_t> order(peaks.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t x, size_t y) { return peaks[x].weight > peaks[y].weight; });
    const double binHz = grid.sampleRate / grid.fftSize;

    for (int series = 0; series < 2; ++series) {
        double bestF0 = 0.0, bestScore = 0.0;
        int bestCount = 0;
        for (size_t oi = 0; oi < std::min<size_t>(order.size(), 10); ++oi) {
            const auto& cand = peaks[order[oi]];
            if (cand.used) continue;
            for (int h = 1; h <= 6; ++h) {
                const double f0 = cand.hz / h;
                if (f0 < 180.0 || f0 > 2200.0) continue;
                double score = 0.0;
                int count = 0, low = 0;
                for (const auto& p : peaks) {
                    if (p.used) continue;
                    const double n = std::round(p.hz / f0);
                    if (n < 1.0 || n > 24.0) continue;
                    const double tol = std::max(1.2 * binHz, n * f0 * 0.012);  // about 20 cents, at least a bin
                    if (std::abs(p.hz - n * f0) <= tol) {
                        score += p.weight;
                        ++count;
                        low += n <= 4.0 ? 1 : 0;
                    }
                }
                // A violin note has strong low harmonics; prefer the series that explains the most.
                if (count >= 3 && low >= 2 && score > bestScore * 1.05) {
                    bestScore = score;
                    bestF0 = f0;
                    bestCount = count;
                }
            }
        }
        if (bestCount < 3) break;
        found = true;
        if (f0s != nullptr) f0s->push_back(bestF0);
        auto mark = [&](std::vector<Peak>& list, char value) {
            for (auto& p : list) {
                if (p.used) continue;
                const double n = std::round(p.hz / bestF0);
                // Strong partials within about 20 cents, weak ones within 10 (at least a bin).
                const double tol = std::max(1.2 * binHz, n * bestF0 * (value == 2 ? 0.012 : 0.006));
                if (n >= 1.0 && n <= 24.0 && std::abs(p.hz - n * bestF0) <= tol) {
                    p.used = true;
                    // Upper partials move further with vibrato within a frame; a weak partial's
                    // skirt is soon under the noise.
                    const int halfWidth = value == 1 ? 1 : n >= 4.0 ? 3 : 2;
                    for (int j = std::max(0, p.bin - halfWidth); j <= std::min(bins - 1, p.bin + halfWidth); ++j)
                        harmonic[static_cast<size_t>(j)] = std::max(harmonic[static_cast<size_t>(j)], value);
                }
            }
        };
        mark(peaks, 2);
        mark(weak, 1);
    }
    return found;
}

void markHarmonicBands(const std::vector<double>& f0s, const StftGrid& grid, std::vector<char>& mask) {
    const int bins = grid.numBins();
    mask.assign(static_cast<size_t>(bins), 0);
    const double binHz = grid.sampleRate / grid.fftSize, nyquist = grid.sampleRate / 2.0;
    for (double f0 : f0s) {
        if (f0 <= 0.0) continue;
        for (double n = 1.0; n * f0 < nyquist; n += 1.0) {
            const double half = std::max(2.0 * binHz, n * f0 * 0.02);  // about 35 cents of vibrato
            const int k0 = std::max(0, static_cast<int>(std::floor((n * f0 - half) / binHz)));
            const int k1 = std::min(bins - 1, static_cast<int>(std::ceil((n * f0 + half) / binHz)));
            for (int k = k0; k <= k1; ++k) mask[static_cast<size_t>(k)] = 1;
        }
    }
}

}  // namespace repaircore::detail
