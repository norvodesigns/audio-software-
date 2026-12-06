#include "PitchTracker.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "Sinc.h"

namespace pitchcore::detail {

namespace {

constexpr float kNegInf = -std::numeric_limits<float>::infinity();

}  // namespace

// ---------------------------------------------------------------------------------------------
// YinFrameAnalyzer
// ---------------------------------------------------------------------------------------------

// CDF of Beta(2, b), the pYIN prior over YIN thresholds; closed form for a = 2.
double YinFrameAnalyzer::betaCdf(double x) const {
    if (x <= 0.0) return 0.0;
    if (x >= 1.0) return 1.0;
    const double y = 1.0 - x;
    const double yb = std::pow(y, betaB_);
    return 1.0 - yb * y - (betaB_ + 1.0) * x * yb;
}

YinFrameAnalyzer::YinFrameAnalyzer(double sampleRate, const AnalysisSettings& s)
    : sampleRate_(sampleRate),
      betaB_(2.0 / std::clamp(s.voicingThresholdMean, 0.02, 0.5) - 2.0),
      hop_(std::max(1, static_cast<int>(std::lround(sampleRate * s.hopSeconds)))),
      window_(std::max(64, static_cast<int>(std::lround(sampleRate * s.windowSeconds)))),
      minLag_(std::max(2, static_cast<int>(std::floor(sampleRate / s.maxFrequencyHz)))),
      maxLag_(static_cast<int>(std::ceil(sampleRate / s.minFrequencyHz)) + 1),
      frameLength_(window_ + maxLag_ + SincInterpolator::kHalfWidth + 2),
      fft_(Fft::nextPowerOfTwo(frameLength_)) {
    const auto n = static_cast<size_t>(fft_.size());
    spectrum_.resize(n);
    frame_.resize(n);
    energyPrefix_.resize(n + 1);
    corr_.resize(n);
    diff_.resize(static_cast<size_t>(maxLag_ + SincInterpolator::kHalfWidth + 1));
    cmnd_.resize(diff_.size());
}

float YinFrameAnalyzer::analyze(const float* x, std::int64_t n, std::int64_t center, std::vector<PitchCandidate>& out,
                                float& minAperiodicity) {
    const int N = fft_.size();
    const std::int64_t start = center - (window_ + maxLag_) / 2;
    for (int k = 0; k < N; ++k) {
        const std::int64_t idx = start + k;
        frame_[static_cast<size_t>(k)] = (k < frameLength_ && idx >= 0 && idx < n) ? static_cast<double>(x[idx]) : 0.0;
    }
    energyPrefix_[0] = 0.0;
    for (int k = 0; k < N; ++k)
        energyPrefix_[static_cast<size_t>(k + 1)] =
            energyPrefix_[static_cast<size_t>(k)] + frame_[static_cast<size_t>(k)] * frame_[static_cast<size_t>(k)];

    const double e0 = energyPrefix_[static_cast<size_t>(window_)];
    const float rmsDb =
        e0 > 1e-20 ? static_cast<float>(10.0 * std::log10(e0 / window_)) : -120.0f;
    minAperiodicity = 1.0f;
    if (e0 < 1e-14) return rmsDb;

    // Cross-correlation of the first `window_` samples with the whole frame via one complex FFT.
    for (int k = 0; k < N; ++k) {
        const double a = k < window_ ? frame_[static_cast<size_t>(k)] : 0.0;
        spectrum_[static_cast<size_t>(k)] = {a, frame_[static_cast<size_t>(k)]};
    }
    fft_.forward(spectrum_.data());
    // Separate spectra of the two real signals, then form conj(A) * B in place.
    for (int k = 0; k <= N / 2; ++k) {
        const int kk = (N - k) % N;
        // Real arithmetic (see Fft.cpp): zn = conj(Z[N-k]), A = (zk + zn) / 2, B = -i (zk - zn) / 2,
        // C = conj(A) * B.
        const double zr = spectrum_[static_cast<size_t>(k)].real(), zi = spectrum_[static_cast<size_t>(k)].imag();
        const double nr = spectrum_[static_cast<size_t>(kk)].real(), ni = -spectrum_[static_cast<size_t>(kk)].imag();
        const double ar = 0.5 * (zr + nr), ai = 0.5 * (zi + ni);
        const double br = 0.5 * (zi - ni), bi = -0.5 * (zr - nr);
        const double cr = ar * br + ai * bi, ci = ar * bi - ai * br;
        spectrum_[static_cast<size_t>(k)] = {cr, ci};
        if (kk != k) spectrum_[static_cast<size_t>(kk)] = {cr, -ci};
    }
    fft_.inverse(spectrum_.data());
    for (int k = 0; k < N; ++k) corr_[static_cast<size_t>(k)] = spectrum_[static_cast<size_t>(k)].real();

    const int lastLag = static_cast<int>(diff_.size()) - 1;
    for (int tau = 0; tau <= lastLag; ++tau) {
        const double et = energyPrefix_[static_cast<size_t>(tau + window_)] - energyPrefix_[static_cast<size_t>(tau)];
        diff_[static_cast<size_t>(tau)] = std::max(0.0, e0 + et - 2.0 * corr_[static_cast<size_t>(tau)]);
    }
    cmnd_[0] = 1.0;
    double running = 0.0;
    for (int tau = 1; tau <= lastLag; ++tau) {
        running += diff_[static_cast<size_t>(tau)];
        cmnd_[static_cast<size_t>(tau)] = running > 0.0 ? diff_[static_cast<size_t>(tau)] * tau / running : 1.0;
    }

    // Collect dips (local minima of the CMND) in the admissible lag range.
    struct Dip {
        int tau;
        double value;
    };
    Dip dips[256];
    int numDips = 0;
    for (int tau = std::max(1, minLag_); tau <= maxLag_ && numDips < 256; ++tau) {
        const double v = cmnd_[static_cast<size_t>(tau)];
        if (v < cmnd_[static_cast<size_t>(tau - 1)] && v <= cmnd_[static_cast<size_t>(tau + 1)] && v < 1.0)
            dips[numDips++] = {tau, v};
    }
    if (numDips == 0) return rmsDb;

    // pYIN: for a threshold s ~ Beta(2,18), the chosen period is the first dip below s.
    double probs[256];
    double prevMin = 1.0;
    int globalMin = 0;
    for (int d = 0; d < numDips; ++d) {
        const double v = dips[d].value;
        probs[d] = v < prevMin ? betaCdf(prevMin) - betaCdf(v) : 0.0;
        prevMin = std::min(prevMin, v);
        if (v < dips[globalMin].value) globalMin = d;
    }
    // Thresholds below every dip: fall back to the global minimum with a small trust factor.
    probs[globalMin] += 0.01 * betaCdf(dips[globalMin].value);
    minAperiodicity = static_cast<float>(dips[globalMin].value);

    for (int d = 0; d < numDips; ++d) {
        if (probs[d] < 1e-5) continue;
        const double tau = refinePeriod(dips[d].tau);
        PitchCandidate c;
        c.f0Hz = static_cast<float>(sampleRate_ / tau);
        c.prob = static_cast<float>(probs[d]);
        c.aperiodicity = static_cast<float>(dips[d].value);
        out.push_back(c);
    }
    return rmsDb;
}

double YinFrameAnalyzer::timeOffset(double periodSamples) const {
    const double start = static_cast<double>((window_ + maxLag_) / 2);
    return (window_ + periodSamples) / 2.0 - start;
}

double YinFrameAnalyzer::differenceAt(double tau) const {
    const auto& sinc = SincInterpolator::instance();
    const double r = sinc.readSymmetric(corr_.data(), static_cast<int>(corr_.size()), tau);
    const double fl = std::floor(tau);
    const int i = static_cast<int>(fl);
    const double a = tau - fl;
    const int lastLag = static_cast<int>(diff_.size()) - 1;
    const auto energyAt = [&](int t) {
        t = std::clamp(t, 0, lastLag);
        return energyPrefix_[static_cast<size_t>(t + window_)] - energyPrefix_[static_cast<size_t>(t)];
    };
    // The lagged window energy is a W-sample moving sum and therefore very smooth: 4-point cubic
    // (Lagrange) interpolation keeps the minimum of the difference function unbiased.
    const double em1 = energyAt(i - 1), e0i = energyAt(i), e1 = energyAt(i + 1), e2 = energyAt(i + 2);
    const double et = e0i + a * (-em1 / 3.0 - e0i / 2.0 + e1 - e2 / 6.0) + a * a * (em1 / 2.0 - e0i + e1 / 2.0) +
                      a * a * a * (-em1 / 6.0 + e0i / 2.0 - e1 / 2.0 + e2 / 6.0);
    const double e0 = energyPrefix_[static_cast<size_t>(window_)];
    return e0 + et - 2.0 * r;
}

double YinFrameAnalyzer::refinePeriod(int tau0) const {
    // Golden-section search for the minimum of the band-limited difference function.
    const double phi = 0.6180339887498949;
    double lo = std::max(1.0, tau0 - 1.0), hi = std::min(static_cast<double>(maxLag_ + 1), tau0 + 1.0);
    double x1 = hi - phi * (hi - lo), x2 = lo + phi * (hi - lo);
    double f1 = differenceAt(x1), f2 = differenceAt(x2);
    for (int it = 0; it < 24; ++it) {
        if (f1 < f2) {
            hi = x2;
            x2 = x1;
            f2 = f1;
            x1 = hi - phi * (hi - lo);
            f1 = differenceAt(x1);
        } else {
            lo = x1;
            x1 = x2;
            f1 = f2;
            x2 = lo + phi * (hi - lo);
            f2 = differenceAt(x2);
        }
    }
    const double best = 0.5 * (lo + hi);
    // Guard against a degenerate refinement (should not happen for band-limited input).
    return differenceAt(best) <= diff_[static_cast<size_t>(tau0)] + 1e-12 ? best : static_cast<double>(tau0);
}

// ---------------------------------------------------------------------------------------------
// PitchHmm
// ---------------------------------------------------------------------------------------------

PitchHmm::PitchHmm(double minHz, double maxHz, double hopSeconds) {
    binCents_ = 20.0;
    minCents_ = hzToCents(minHz) - 2.0 * binCents_;
    bins_ = static_cast<int>(std::ceil((hzToCents(maxHz) + 2.0 * binCents_ - minCents_) / binCents_)) + 1;
    // Allow up to ~240 cents of movement per 5 ms frame within the pitched states.
    band_ = std::max(3, static_cast<int>(std::lround(12.0 * hopSeconds / 0.005)));
}

int PitchHmm::binOf(double hz) const {
    const int b = static_cast<int>(std::lround((hzToCents(hz) - minCents_) / binCents_));
    return std::clamp(b, 0, bins_ - 1);
}

std::vector<float> PitchHmm::decode(const std::vector<std::vector<PitchCandidate>>& candidates,
                                    const ProgressCallback& progress, double progressStart,
                                    double progressSpan) const {
    const int T = static_cast<int>(candidates.size());
    std::vector<float> f0(static_cast<size_t>(T), 0.0f);
    if (T == 0) return f0;

    const int B = bins_;
    const int W = band_;
    const double eps = 1e-3;           // probability mass reserved for large leaps (string crossings)
    const double yinTrust = 0.5;       // pYIN default
    const float logStay = static_cast<float>(std::log(0.99));
    const float logSwitch = static_cast<float>(std::log(0.01));
    const float logFar = static_cast<float>(std::log(eps / B));

    std::vector<float> logT(static_cast<size_t>(W + 1));
    {
        double sum = 0.0;
        for (int d = -W; d <= W; ++d) sum += W + 1 - std::abs(d);
        for (int d = 0; d <= W; ++d)
            logT[static_cast<size_t>(d)] =
                static_cast<float>(std::log((1.0 - eps) * (W + 1 - d) / sum + eps / B));
    }

    const int lag = 400, block = 200, ringRows = lag + block + 1;
    std::vector<std::uint16_t> psi(static_cast<size_t>(ringRows) * static_cast<size_t>(2 * B));
    std::vector<int> path(static_cast<size_t>(T), 0);

    std::vector<float> dV(static_cast<size_t>(B), kNegInf), dU(static_cast<size_t>(B)), nV(static_cast<size_t>(B)),
        nU(static_cast<size_t>(B)), bestU(static_cast<size_t>(B)), fromVtoU(static_cast<size_t>(B));
    std::vector<int> argBestU(static_cast<size_t>(B)), argFromVtoU(static_cast<size_t>(B));
    std::vector<int> activePrev, activeNow;
    std::vector<float> obsV(static_cast<size_t>(B), kNegInf);
    std::vector<int> obsBins;

    auto setObservation = [&](int t, std::vector<int>& active) -> float {
        for (int b : obsBins) obsV[static_cast<size_t>(b)] = kNegInf;
        obsBins.clear();
        active.clear();
        double total = 0.0;
        for (const auto& c : candidates[static_cast<size_t>(t)]) {
            if (c.prob <= 0.0f || c.f0Hz <= 0.0f) continue;
            const int b = binOf(c.f0Hz);
            const float add = static_cast<float>(yinTrust * c.prob);
            float& o = obsV[static_cast<size_t>(b)];
            if (o == kNegInf) {
                active.push_back(b);
                obsBins.push_back(b);
                o = std::log(add);
            } else {
                o = std::log(std::exp(o) + add);
            }
            total += c.prob;
        }
        total = std::min(total, 1.0);
        return static_cast<float>(std::log(std::max(1e-12, (1.0 - yinTrust * total) / B)));
    };

    // Initial frame.
    {
        const float obsU = setObservation(0, activeNow);
        const float init = static_cast<float>(std::log(0.5 / B));
        for (int b = 0; b < B; ++b) dU[static_cast<size_t>(b)] = init + obsU;
        for (int b : activeNow) dV[static_cast<size_t>(b)] = init + obsV[static_cast<size_t>(b)];
        activePrev = activeNow;
    }

    auto row = [&](int t) { return psi.data() + static_cast<size_t>(t % ringRows) * static_cast<size_t>(2 * B); };
    int committed = 0;

    auto backtrack = [&](int fromFrame, int toFrame, int startState) {
        // Writes path[toFrame .. fromFrame]
        int s = startState;
        for (int t = fromFrame; t >= toFrame; --t) {
            path[static_cast<size_t>(t)] = s;
            if (t > 0) s = row(t)[s];
        }
    };
    auto bestState = [&]() {
        int best = B;
        float bv = dU[0];
        for (int b = 0; b < B; ++b) {
            if (dV[static_cast<size_t>(b)] > bv) { bv = dV[static_cast<size_t>(b)]; best = b; }
            if (dU[static_cast<size_t>(b)] > bv) { bv = dU[static_cast<size_t>(b)]; best = B + b; }
        }
        return best;
    };

    for (int t = 1; t < T; ++t) {
        const float obsU = setObservation(t, activeNow);
        std::uint16_t* back = row(t);

        float maxV = kNegInf, maxU = kNegInf;
        int argMaxV = 0, argMaxU = 0;
        for (int b : activePrev)
            if (dV[static_cast<size_t>(b)] > maxV) { maxV = dV[static_cast<size_t>(b)]; argMaxV = b; }
        for (int b = 0; b < B; ++b)
            if (dU[static_cast<size_t>(b)] > maxU) { maxU = dU[static_cast<size_t>(b)]; argMaxU = b; }

        // Best predecessor among unpitched states (dense banded max).
        for (int j = 0; j < B; ++j) {
            float best = maxU + logFar;
            int arg = argMaxU;
            const int lo = std::max(0, j - W), hi = std::min(B - 1, j + W);
            for (int i = lo; i <= hi; ++i) {
                const float v = dU[static_cast<size_t>(i)] + logT[static_cast<size_t>(std::abs(i - j))];
                if (v > best) { best = v; arg = i; }
            }
            bestU[static_cast<size_t>(j)] = best;
            argBestU[static_cast<size_t>(j)] = arg;
        }
        // Best predecessor among pitched states (sparse).
        for (int j = 0; j < B; ++j) {
            fromVtoU[static_cast<size_t>(j)] = maxV + logFar;
            argFromVtoU[static_cast<size_t>(j)] = argMaxV;
        }
        for (int i : activePrev) {
            const float dv = dV[static_cast<size_t>(i)];
            const int lo = std::max(0, i - W), hi = std::min(B - 1, i + W);
            for (int j = lo; j <= hi; ++j) {
                const float v = dv + logT[static_cast<size_t>(std::abs(i - j))];
                if (v > fromVtoU[static_cast<size_t>(j)]) {
                    fromVtoU[static_cast<size_t>(j)] = v;
                    argFromVtoU[static_cast<size_t>(j)] = i;
                }
            }
        }

        // Unpitched targets.
        for (int j = 0; j < B; ++j) {
            const float a = bestU[static_cast<size_t>(j)] + logStay;
            const float b = fromVtoU[static_cast<size_t>(j)] + logSwitch;
            if (a >= b) {
                nU[static_cast<size_t>(j)] = a + obsU;
                back[B + j] = static_cast<std::uint16_t>(B + argBestU[static_cast<size_t>(j)]);
            } else {
                nU[static_cast<size_t>(j)] = b + obsU;
                back[B + j] = static_cast<std::uint16_t>(argFromVtoU[static_cast<size_t>(j)]);
            }
        }
        // Pitched targets (only bins with a candidate have non-zero observation probability).
        for (int b : activePrev) nV[static_cast<size_t>(b)] = kNegInf;
        for (int j : activeNow) {
            const float a = fromVtoU[static_cast<size_t>(j)] + logStay;  // from pitched, same transition shape
            const float c = bestU[static_cast<size_t>(j)] + logSwitch;
            if (a >= c) {
                nV[static_cast<size_t>(j)] = a + obsV[static_cast<size_t>(j)];
                back[j] = static_cast<std::uint16_t>(argFromVtoU[static_cast<size_t>(j)]);
            } else {
                nV[static_cast<size_t>(j)] = c + obsV[static_cast<size_t>(j)];
                back[j] = static_cast<std::uint16_t>(B + argBestU[static_cast<size_t>(j)]);
            }
        }

        // Normalise and swap.
        float mx = kNegInf;
        for (int j = 0; j < B; ++j) mx = std::max(mx, nU[static_cast<size_t>(j)]);
        for (int j : activeNow) mx = std::max(mx, nV[static_cast<size_t>(j)]);
        for (int b : activePrev) dV[static_cast<size_t>(b)] = kNegInf;
        for (int j = 0; j < B; ++j) dU[static_cast<size_t>(j)] = nU[static_cast<size_t>(j)] - mx;
        for (int j : activeNow) dV[static_cast<size_t>(j)] = nV[static_cast<size_t>(j)] - mx;
        std::swap(activePrev, activeNow);

        // Fixed-lag commit.
        if (t + 1 - committed >= lag + block) {
            int s = bestState();
            for (int k = t; k > committed + block - 1; --k) s = row(k)[s];
            backtrack(committed + block - 1, committed, s);
            committed += block;
        }
        if (progress && (t % 2048) == 0) {
            if (!progress(progressStart + progressSpan * t / T)) throw Cancelled{};
        }
    }
    backtrack(T - 1, committed, bestState());

    for (int t = 0; t < T; ++t) {
        const int s = path[static_cast<size_t>(t)];
        if (s >= B) continue;
        float bestP = -1.0f;
        float bestF = 0.0f;
        double bestDist = 1e9;
        for (const auto& c : candidates[static_cast<size_t>(t)]) {
            if (c.prob <= 0.0f) continue;
            const double dist = std::abs((hzToCents(c.f0Hz) - minCents_) / binCents_ - s);
            if (dist < bestDist - 1e-9 || (std::abs(dist - bestDist) < 1e-9 && c.prob > bestP)) {
                bestDist = dist;
                bestP = c.prob;
                bestF = c.f0Hz;
            }
        }
        f0[static_cast<size_t>(t)] = bestF;
    }
    return f0;
}

}  // namespace pitchcore::detail
