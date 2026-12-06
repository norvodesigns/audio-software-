#include "ChordPitch.h"

#include <algorithm>
#include <cmath>

#include "Spectral.h"

namespace practicecore::detail {

namespace {

double centsToHz(double c) { return 440.0 * std::exp2((c - 6900.0) / 1200.0); }
double hzToCents(double hz) { return 6900.0 + 1200.0 * std::log2(hz / 440.0); }

double weightedMedian(std::vector<std::pair<double, double>> v) {  // (value, weight)
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    double total = 0;
    for (auto& p : v) total += p.second;
    double acc = 0;
    for (auto& p : v) {
        acc += p.second;
        if (acc >= 0.5 * total) return p.first;
    }
    return v.back().first;
}

}  // namespace

std::vector<VoiceMeasurement> measureVoices(const float* x, pitchcore::SampleIndex n, double sr, pitchcore::SampleIndex start,
                                            pitchcore::SampleIndex end, const std::vector<double>& expected, double search,
                                            double attackTrim, double releaseTrim) {
    const size_t V = expected.size();
    std::vector<VoiceMeasurement> out(V);
    if (V == 0 || end <= start) return out;

    const int win = dsp::nextPow2(static_cast<int>(0.07 * sr));
    const dsp::Fft fft(win * 2);
    const auto window = dsp::blackmanHarris(win);
    const double binHz = sr / fft.size();
    const double maxHz = std::min(0.45 * sr, 7000.0);

    pitchcore::SampleIndex a = start + static_cast<pitchcore::SampleIndex>(attackTrim * sr);
    pitchcore::SampleIndex b = end - static_cast<pitchcore::SampleIndex>(releaseTrim * sr);
    if (b - a < win / 2) {  // short note: centre one frame
        a = (start + end) / 2;
        b = a + 1;
    } else {
        a += win / 2;
        b -= win / 2;
        if (b <= a) { a = (start + end) / 2; b = a + 1; }
    }
    const pitchcore::SampleIndex hop = std::max<pitchcore::SampleIndex>(1, static_cast<pitchcore::SampleIndex>(0.01 * sr));

    std::vector<double> mag;
    std::vector<std::complex<double>> scratch;
    std::vector<std::vector<std::pair<double, double>>> frameCents(V);  // per voice: (cents, frame weight)
    std::vector<int> partialCount(V, 0), frameCount(V, 0);
    const double minSep = std::max(3.0 * binHz, 0.0);

    for (pitchcore::SampleIndex c = a; c < b; c += hop) {
        dsp::magnitudeSpectrum(x, n, c - win / 2, window, fft, mag, scratch);
        const int nb = static_cast<int>(mag.size());
        // Local noise floor estimate: median magnitude.
        std::vector<double> tmp(mag.begin(), mag.begin() + std::min(nb, static_cast<int>(maxHz / binHz)));
        std::nth_element(tmp.begin(), tmp.begin() + static_cast<long>(tmp.size() / 2), tmp.end());
        const double floorMag = tmp.empty() ? 0.0 : tmp[tmp.size() / 2];

        for (size_t v = 0; v < V; ++v) {
            const double f0 = centsToHz(expected[v]);
            std::vector<std::pair<double, double>> est;  // (cents of f0 implied by partial h, weight)
            for (int h = 1; h <= 12; ++h) {
                const double fh = f0 * h;
                if (fh > maxHz) break;
                bool shared = false;
                for (size_t u = 0; u < V && !shared; ++u) {
                    if (u == v) continue;
                    const double fu = centsToHz(expected[u]);
                    const double k = std::round(fh / fu);
                    if (k >= 1 && std::abs(k * fu - fh) < std::max(minSep, fh * 0.03)) shared = true;
                }
                if (shared) continue;
                const double lo = fh * std::exp2(-search / 1200.0), hi = fh * std::exp2(search / 1200.0);
                const int kLo = std::max(1, static_cast<int>(std::floor(lo / binHz)));
                const int kHi = std::min(nb - 2, static_cast<int>(std::ceil(hi / binHz)));
                int best = -1;
                double bestMag = 0;
                for (int k = kLo; k <= kHi; ++k)
                    if (mag[static_cast<size_t>(k)] > bestMag && mag[static_cast<size_t>(k)] >= mag[static_cast<size_t>(k - 1)] &&
                        mag[static_cast<size_t>(k)] >= mag[static_cast<size_t>(k + 1)]) {
                        bestMag = mag[static_cast<size_t>(k)];
                        best = k;
                    }
                if (best < 0 || bestMag < 6.0 * floorMag) continue;  // ~15 dB above the floor
                double bin, logMag;
                dsp::parabolicPeak(mag, best, bin, logMag);
                const double freq = bin * binHz;
                if (freq < lo || freq > hi) continue;
                const double cents = hzToCents(freq / h);
                est.emplace_back(cents, std::exp(logMag) * h);
            }
            if (est.empty()) continue;
            const double med = weightedMedian(est);
            double sw = 0, swx = 0, amp = 0;
            int used = 0;
            for (auto& e : est)
                if (std::abs(e.first - med) < 15.0) {
                    sw += e.second;
                    swx += e.second * e.first;
                    amp += e.second;
                    ++used;
                }
            if (sw <= 0) continue;
            frameCents[v].emplace_back(swx / sw, amp);
            partialCount[v] += used;
            ++frameCount[v];
        }
    }
    const int totalFrames = static_cast<int>(std::max<pitchcore::SampleIndex>(1, (b - a + hop - 1) / hop));
    for (size_t v = 0; v < V; ++v) {
        auto& fc = frameCents[v];
        if (fc.empty()) continue;
        double sw = 0, swx = 0;
        for (auto& p : fc) {
            sw += p.second;
            swx += p.second * p.first;
        }
        const double mean = swx / sw;
        double var = 0;
        for (auto& p : fc) var += p.second * (p.first - mean) * (p.first - mean);
        var /= sw;
        auto& r = out[v];
        r.valid = true;
        r.cents = mean;
        r.partials = partialCount[v] / std::max(1, frameCount[v]);
        r.vibratoDepthCents = std::sqrt(var) * std::sqrt(2.0);
        const double coverage = static_cast<double>(frameCount[v]) / totalFrames;
        const double partialScore = std::clamp((r.partials - 1.0) / 3.0, 0.0, 1.0);
        r.confidence = std::clamp(coverage, 0.0, 1.0) * (0.4 + 0.6 * partialScore);
    }
    return out;
}

}  // namespace practicecore::detail
