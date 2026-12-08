#include "Declick.h"

#include <algorithm>
#include <cmath>
#include <numeric>

#include "Common.h"

namespace repaircore::detail {

namespace {

/// Autocorrelation method + Levinson-Durbin. Returns a[0..order] with a[0] = 1 (prediction error
/// filter e(n) = sum a[i] x(n - i)), from the autocorrelation r[0..order].
std::vector<double> levinson(const std::vector<double>& r, int order) {
    std::vector<double> a(static_cast<size_t>(order + 1), 0.0), tmp;
    a[0] = 1.0;
    double err = r[0];
    if (err <= 0.0) return a;
    for (int i = 1; i <= order; ++i) {
        double acc = r[static_cast<size_t>(i)];
        for (int j = 1; j < i; ++j) acc += a[static_cast<size_t>(j)] * r[static_cast<size_t>(i - j)];
        const double k = -acc / err;
        tmp = a;
        for (int j = 1; j < i; ++j) a[static_cast<size_t>(j)] = tmp[static_cast<size_t>(j)] + k * tmp[static_cast<size_t>(i - j)];
        a[static_cast<size_t>(i)] = k;
        err *= (1.0 - k * k);
        if (err <= r[0] * 1e-12) break;
    }
    return a;
}

void addAutocorrelation(const double* x, int n, int order, std::vector<double>& r) {
    // Hann-windowed segment.
    std::vector<double> w(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) w[static_cast<size_t>(i)] = x[i] * (0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / n));
    for (int lag = 0; lag <= order; ++lag) {
        double s = 0.0;
        for (int i = lag; i < n; ++i) s += w[static_cast<size_t>(i)] * w[static_cast<size_t>(i - lag)];
        r[static_cast<size_t>(lag)] += s;
    }
}

/// Burg's method over several segments at once: a sharper model than the autocorrelation
/// method, which matters when a long gap has to be bridged. Returns a[0..order], a[0] = 1.
std::vector<double> burg(const std::vector<std::vector<double>>& segments, int order) {
    std::vector<double> a{1.0};
    std::vector<std::vector<double>> f = segments, b = segments;
    for (int m = 1; m <= order; ++m) {
        double num = 0.0, den = 0.0;
        for (size_t s = 0; s < f.size(); ++s)
            for (size_t n = static_cast<size_t>(m); n < f[s].size(); ++n) {
                num += f[s][n] * b[s][n - 1];
                den += f[s][n] * f[s][n] + b[s][n - 1] * b[s][n - 1];
            }
        if (den <= 0.0) break;
        const double k = -2.0 * num / den;
        a.push_back(0.0);
        const auto prev = a;
        for (int i = 0; i <= m; ++i) a[static_cast<size_t>(i)] = prev[static_cast<size_t>(i)] + k * prev[static_cast<size_t>(m - i)];
        for (size_t s = 0; s < f.size(); ++s)
            for (size_t n = f[s].size(); n-- > static_cast<size_t>(m);) {
                const double fn = f[s][n];
                f[s][n] = fn + k * b[s][n - 1];
                b[s][n] = b[s][n - 1] + k * fn;
            }
    }
    a.resize(static_cast<size_t>(order + 1), 0.0);
    return a;
}

/// Solves T x = b for the symmetric positive definite banded Toeplitz matrix with first row
/// c[0..p] (zero beyond), by banded Cholesky. In place on b.
void solveBandedToeplitz(const std::vector<double>& c, int p, std::vector<double>& b) {
    const int n = static_cast<int>(b.size());
    // L stored by rows, band p: L[i][j] for j in [i-p, i] at L[i*(p+1) + (j - i + p)].
    std::vector<double> L(static_cast<size_t>(n) * static_cast<size_t>(p + 1), 0.0);
    auto at = [&](int i, int j) -> double& { return L[static_cast<size_t>(i) * static_cast<size_t>(p + 1) + static_cast<size_t>(j - i + p)]; };
    for (int i = 0; i < n; ++i) {
        const int j0 = std::max(0, i - p);
        for (int j = j0; j <= i; ++j) {
            double s = (i - j) <= p ? c[static_cast<size_t>(i - j)] : 0.0;
            for (int k = std::max(j0, j - p); k < j; ++k) s -= at(i, k) * at(j, k);
            if (i == j)
                at(i, i) = std::sqrt(std::max(s, 1e-30));
            else
                at(i, j) = s / at(j, j);
        }
    }
    for (int i = 0; i < n; ++i) {
        double s = b[static_cast<size_t>(i)];
        for (int k = std::max(0, i - p); k < i; ++k) s -= at(i, k) * b[static_cast<size_t>(k)];
        b[static_cast<size_t>(i)] = s / at(i, i);
    }
    for (int i = n - 1; i >= 0; --i) {
        double s = b[static_cast<size_t>(i)];
        for (int k = i + 1; k <= std::min(n - 1, i + p); ++k) s -= at(k, i) * b[static_cast<size_t>(k)];
        b[static_cast<size_t>(i)] = s / at(i, i);
    }
}

}  // namespace

int declickOrder(SampleIndex gapLength) {
    // A violin's partials need a long model: about three times the gap (on the Bach recordings,
    // order 64 left planted clicks' music 5-8 dB worse than this).
    return static_cast<int>(std::clamp<SampleIndex>(3 * gapLength, 24, 256));
}

SampleIndex declickContext(SampleIndex gapLength) {
    const int p = declickOrder(gapLength);
    return std::max<SampleIndex>({static_cast<SampleIndex>(8 * p), 3 * gapLength, 512});
}

void interpolateGap(const float* x, SampleIndex bufStart, SampleIndex bufLen, SampleIndex sourceLength,
                    SampleIndex gapStart, SampleIndex gapEnd, std::vector<double>& out) {
    const SampleIndex L = gapEnd - gapStart;
    out.assign(static_cast<size_t>(std::max<SampleIndex>(0, L)), 0.0);
    if (L <= 0) return;
    const int p = declickOrder(L);
    const SampleIndex ctx = declickContext(L);

    auto sample = [&](SampleIndex s) -> double {
        if (s < 0 || s >= sourceLength || s < bufStart || s >= bufStart + bufLen) return 0.0;
        return static_cast<double>(x[s - bufStart]);
    };

    // AR model of the surroundings (both sides; just one at the ends of the source).
    std::vector<std::vector<double>> segments;
    const SampleIndex leftStart = std::max<SampleIndex>(0, gapStart - ctx);
    const SampleIndex rightEnd = std::min<SampleIndex>(sourceLength, gapEnd + ctx);
    double energy = 0.0;
    if (gapStart - leftStart > 2 * p) {
        segments.emplace_back();
        for (SampleIndex s = leftStart; s < gapStart; ++s) segments.back().push_back(sample(s));
    }
    if (rightEnd - gapEnd > 2 * p) {
        segments.emplace_back();
        for (SampleIndex s = gapEnd; s < rightEnd; ++s) segments.back().push_back(sample(s));
    }
    for (const auto& seg : segments)
        for (double v : seg) energy += v * v;
    if (energy <= 0.0) return;  // silence around: silence inside
    const auto a = burg(segments, p);

    // Least-squares AR interpolation: choose the missing samples that minimise the prediction
    // error over every equation touching them.
    std::vector<double> c(static_cast<size_t>(p + 1), 0.0);
    for (int m = 0; m <= p; ++m)
        for (int l = 0; l + m <= p; ++l) c[static_cast<size_t>(m)] += a[static_cast<size_t>(l)] * a[static_cast<size_t>(l + m)];
    c[0] *= 1.0 + 1e-12;

    // e_known(n) = sum_i a_i x(n - i) with the gap set to zero, n in [gapStart, gapEnd + p).
    std::vector<double> ek(static_cast<size_t>(L + p), 0.0);
    for (SampleIndex n = gapStart; n < gapEnd + p; ++n) {
        double s = 0.0;
        for (int i = 0; i <= p; ++i) {
            const SampleIndex q = n - i;
            if (q >= gapStart && q < gapEnd) continue;
            s += a[static_cast<size_t>(i)] * sample(q);
        }
        ek[static_cast<size_t>(n - gapStart)] = s;
    }
    for (SampleIndex j = 0; j < L; ++j) {
        double s = 0.0;
        for (int l = 0; l <= p; ++l) s += a[static_cast<size_t>(l)] * ek[static_cast<size_t>(j + l)];
        out[static_cast<size_t>(j)] = -s;
    }
    solveBandedToeplitz(c, p, out);
}

//==============================================================================
// Margins around a detected burst. Short gaps interpolate best; on real violin, longer ones
// (to cover the ringing after the burst) changed the music more than they removed.
constexpr double kClickLead = 0.0003;  // seconds before a detected click burst
constexpr double kClickTail = 0.001;   // and after it

std::vector<DetectedEvent> detectClicks(const float* x, SampleIndex numSamples, double sampleRate, double sensitivity,
                                        const std::vector<SampleIndex>& noteOnsets, const ProgressCallback& progress) {
    std::vector<DetectedEvent> events;
    constexpr int order = 32;
    const int block = sampleRate > 50000.0 ? 4096 : 2048;
    const int hop = block / 2;
    if (numSamples < block) return events;

    // Prediction error of a short-term AR model: the music is predictable, a click is not.
    std::vector<float> err(static_cast<size_t>(numSamples), 0.0f);
    std::vector<double> seg(static_cast<size_t>(block)), r(static_cast<size_t>(order + 1));
    for (SampleIndex b0 = 0; b0 + block <= numSamples + hop; b0 += hop) {
        if ((b0 / hop) % 64 == 0) checkProgress(progress, 0.75 + 0.2 * static_cast<double>(b0) / static_cast<double>(numSamples));
        const SampleIndex s0 = std::min<SampleIndex>(b0, numSamples - block);
        for (int i = 0; i < block; ++i) seg[static_cast<size_t>(i)] = x[s0 + i];
        std::fill(r.begin(), r.end(), 0.0);
        addAutocorrelation(seg.data(), block, order, r);
        if (r[0] <= 0.0) continue;
        r[0] *= 1.0 + 1e-6;
        const auto a = levinson(r, order);
        // Use this block's model for its middle half (the first and last blocks cover the ends).
        const SampleIndex from = b0 == 0 ? order : s0 + block / 4;
        const SampleIndex to = s0 + block >= numSamples ? numSamples : s0 + 3 * block / 4;
        for (SampleIndex n = std::max<SampleIndex>(from, order); n < to; ++n) {
            double e = 0.0;
            for (int i = 0; i <= order; ++i) e += a[static_cast<size_t>(i)] * x[n - i];
            err[static_cast<size_t>(n)] = static_cast<float>(std::abs(e));
        }
    }

    // Robust local scale of the error: median over 2048-sample segments, interpolated.
    const int segLen = 1024;
    const SampleIndex numSegs = (numSamples + segLen - 1) / segLen;
    std::vector<double> segMedian(static_cast<size_t>(numSegs));
    std::vector<double> tmp;
    for (SampleIndex s = 0; s < numSegs; ++s) {
        const SampleIndex a0 = std::max<SampleIndex>(0, s * segLen - segLen / 2);
        const SampleIndex a1 = std::min<SampleIndex>(numSamples, (s + 1) * segLen + segLen / 2);
        tmp.assign(err.begin() + a0, err.begin() + a1);
        // Never below -54 dB under the signal there, so that only bursts within about 30 dB of
        // the music count (anything quieter is masked by it, and the corners of a bowed string's
        // wave, which no short-term model predicts, stay below), nor below -120 dBFS (digital
        // silence).
        double sum = 0.0;
        for (SampleIndex i = a0; i < a1; ++i) sum += static_cast<double>(x[i]) * x[i];
        const double rms = std::sqrt(sum / static_cast<double>(std::max<SampleIndex>(1, a1 - a0)));
        segMedian[static_cast<size_t>(s)] = std::max({1e-6, 2e-3 * rms, percentile(tmp, 0.5) * 1.4826});
    }
    auto scaleAt = [&](SampleIndex n) {
        const double pos = (static_cast<double>(n) - segLen / 2.0) / segLen;
        const auto i = static_cast<SampleIndex>(std::floor(pos));
        const double f = pos - static_cast<double>(i);
        const auto i0 = std::clamp<SampleIndex>(i, 0, numSegs - 1), i1 = std::clamp<SampleIndex>(i + 1, 0, numSegs - 1);
        // The larger of the two neighbours: a click must stand out from both.
        return std::max(segMedian[static_cast<size_t>(i0)], segMedian[static_cast<size_t>(i1)]) * (1.0 - 0.0 * f);
    };

    const double k = 16.0 - 8.0 * sensitivity;  // 12 x the typical error at the default
    const SampleIndex bridge = static_cast<SampleIndex>(0.001 * sampleRate);
    const SampleIndex maxLen = static_cast<SampleIndex>(0.006 * sampleRate);
    const SampleIndex onsetGuard = static_cast<SampleIndex>(0.02 * sampleRate);

    // RMS of x over [a, b) (clipped to the signal).
    auto rmsOf = [&](SampleIndex a, SampleIndex b) {
        a = std::clamp<SampleIndex>(a, 0, numSamples);
        b = std::clamp<SampleIndex>(b, 0, numSamples);
        double sum = 0.0;
        for (SampleIndex i = a; i < b; ++i) sum += static_cast<double>(x[i]) * x[i];
        return b > a ? std::sqrt(sum / static_cast<double>(b - a)) : 0.0;
    };
    const SampleIndex sideGap = static_cast<SampleIndex>(0.002 * sampleRate);
    const SampleIndex sideLen = static_cast<SampleIndex>(0.025 * sampleRate);

    const double kRing = 6.0;  // a ring is followed while the error stays 6 x its usual size
    const SampleIndex maxRing = static_cast<SampleIndex>(0.010 * sampleRate);
    const SampleIndex ringGap = static_cast<SampleIndex>(0.0005 * sampleRate);

    SampleIndex runStart = -1, runEnd = -1;
    double runPeak = 0.0;
    auto flush = [&]() {
        if (runStart < 0) return;
        const SampleIndex len = runEnd - runStart + 1;
        bool nearOnset = false;
        for (auto o : noteOnsets) nearOnset = nearOnset || (runStart >= o - onsetGuard / 4 && runStart <= o + onsetGuard);
        // A click is a burst with the same sound on both sides. Where the level jumps (a note
        // starting after a rest, or ending into one) the model is simply surprised by the change:
        // only a burst well above the louder side is a click there.
        const double before = rmsOf(runStart - sideLen, runStart - sideGap), after = rmsOf(runEnd + 1 + sideGap, runEnd + 1 + sideLen);
        const double louder = std::max(before, after), quieter = std::min(before, after);
        bool levelChange = false;
        if (louder > 2.0 * quieter) {
            double peak = 0.0;
            for (SampleIndex i = runStart; i <= runEnd; ++i) peak = std::max(peak, static_cast<double>(std::abs(x[i])));
            levelChange = peak < 4.0 * louder;
        }
        if (len <= maxLen && !levelChange && (!nearOnset || runPeak >= 2.0 * k)) {
            // The burst often sets something ringing (the body, the string): follow the error
            // down to a few times its usual size, so the repair takes the ring out too.
            SampleIndex end = runEnd;
            const SampleIndex limit = std::min(numSamples - 1, runStart + maxRing);
            for (SampleIndex n = runEnd + 1; n <= limit; ++n) {
                SampleIndex m = n;
                double strongest = 0.0;
                for (; m <= std::min(limit, n + ringGap); ++m) strongest = std::max(strongest, err[static_cast<size_t>(m)] / scaleAt(m));
                if (strongest < kRing) break;
                end = n;
            }
            DetectedEvent e;
            e.kind = EventKind::click;
            e.range.start = std::max<SampleIndex>(0, runStart - static_cast<SampleIndex>(kClickLead * sampleRate));
            e.range.end = std::min<SampleIndex>(numSamples, end + 1 + static_cast<SampleIndex>(kClickTail * sampleRate));
            e.lowHz = 0.0f;
            e.highHz = 0.0f;
            e.levelDb = static_cast<float>(20.0 * std::log10(runPeak));
            e.confidence = static_cast<float>(std::clamp(0.35 + (runPeak - k) / (2.0 * k), 0.05, 1.0));
            events.push_back(e);
        }
        runStart = -1;
        runPeak = 0.0;
    };
    for (SampleIndex n = 0; n < numSamples; ++n) {
        const double ratio = err[static_cast<size_t>(n)] / scaleAt(n);
        if (ratio >= k) {
            if (runStart >= 0 && n - runEnd > bridge) flush();
            if (runStart < 0) runStart = n;
            runEnd = n;
            runPeak = std::max(runPeak, ratio);
        }
    }
    flush();
    return events;
}

}  // namespace repaircore::detail
