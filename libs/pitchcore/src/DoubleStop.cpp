#include "DoubleStop.h"

#include <algorithm>
#include <cmath>
#include <array>
#include <complex>
#include <limits>

#include "Segmenter.h"

namespace pitchcore::detail {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kWindowSeconds = 0.048;   ///< fit window (two hops)
constexpr double kReturnSeconds = 0.05;    ///< phase return at the end of the note
constexpr double kTrackTolerance = 80.0;   ///< cents: a frame pitch belongs to a note within this
constexpr double kBandHz = 300.0;          ///< partials further apart than this are treated as orthogonal
constexpr double kRegularisation = 1e-3;   ///< relative ridge, keeps the solve stable
constexpr int kMaxHarmonics = 40;
/// Partials of the two notes closer than this many cycles per window cannot be fitted apart
/// reliably (a small error of either pitch track decides the split); they are fitted as one.
constexpr double kMergeCycles = 0.75;

double nan() { return std::numeric_limits<double>::quiet_NaN(); }

/// Fill NaN entries by linear interpolation (holding the first / last known value); `fallback`
/// when nothing is known.
void fillGaps(std::vector<double>& v, double fallback) {
    int prev = -1;
    const int n = static_cast<int>(v.size());
    for (int i = 0; i <= n; ++i) {
        if (i < n && std::isnan(v[static_cast<size_t>(i)])) continue;
        if (prev < 0 && i == n) {
            std::fill(v.begin(), v.end(), fallback);
            return;
        }
        const double a = prev >= 0 ? v[static_cast<size_t>(prev)] : v[static_cast<size_t>(i)];
        const double b = i < n ? v[static_cast<size_t>(i)] : a;
        for (int k = prev + 1; k < i; ++k)
            v[static_cast<size_t>(k)] = prev < 0 ? b : (i == n ? a : a + (b - a) * (k - prev) / static_cast<double>(i - prev));
        prev = i;
    }
}

double smoothStep(double x) {
    x = std::clamp(x, 0.0, 1.0);
    return 0.5 - 0.5 * std::cos(kPi * x);
}

/// Solve (G + ridge) x = b for symmetric positive (semi)definite G, in place (Cholesky). G is K x K.
bool choleskySolve(std::vector<double>& G, int K, std::vector<std::vector<double>>& rhs) {
    for (int j = 0; j < K; ++j) {
        double d = G[static_cast<size_t>(j) * K + j];
        for (int k = 0; k < j; ++k) d -= G[static_cast<size_t>(j) * K + k] * G[static_cast<size_t>(j) * K + k];
        if (!(d > 0.0)) return false;
        d = std::sqrt(d);
        G[static_cast<size_t>(j) * K + j] = d;
        for (int i = j + 1; i < K; ++i) {
            double s = G[static_cast<size_t>(i) * K + j];
            for (int k = 0; k < j; ++k) s -= G[static_cast<size_t>(i) * K + k] * G[static_cast<size_t>(j) * K + k];
            G[static_cast<size_t>(i) * K + j] = s / d;
        }
    }
    for (auto& b : rhs) {
        for (int i = 0; i < K; ++i) {
            double s = b[static_cast<size_t>(i)];
            for (int k = 0; k < i; ++k) s -= G[static_cast<size_t>(i) * K + k] * b[static_cast<size_t>(k)];
            b[static_cast<size_t>(i)] = s / G[static_cast<size_t>(i) * K + i];
        }
        for (int i = K - 1; i >= 0; --i) {
            double s = b[static_cast<size_t>(i)];
            for (int k = i + 1; k < K; ++k) s -= G[static_cast<size_t>(k) * K + i] * b[static_cast<size_t>(k)];
            b[static_cast<size_t>(i)] = s / G[static_cast<size_t>(i) * K + i];
        }
    }
    return true;
}

}  // namespace

DoubleStopShifter::DoubleStopShifter(const Analysis& A, int noteIndex, const std::vector<float>& shiftMain,
                                     const std::vector<float>& shiftSecond) {
    sampleRate_ = A.sampleRate;
    numSamples_ = A.numSamples;
    if (noteIndex < 0 || noteIndex >= static_cast<int>(A.notes.size()) || A.hopSize <= 0) return;
    const pitchcore::Note& n = A.notes[static_cast<size_t>(noteIndex)];
    if (!n.isDoubleStop()) return;
    begin_ = n.start;
    end_ = n.end;
    hop_ = std::max<SampleIndex>(16, static_cast<SampleIndex>(std::lround(0.5 * kWindowSeconds * sampleRate_)));
    windowLength_ = 2 * hop_;
    const SampleIndex len = end_ - begin_;
    if (len < 2 * windowLength_) return;

    int f0, f1;
    framesOf(A, begin_, end_, f0, f1);
    f1 = std::min(f1, static_cast<int>(A.frames.size()));
    if (f1 - f0 < 2) return;
    auto at = [](const std::vector<float>& v, int f) { return f >= 0 && f < static_cast<int>(v.size()) ? static_cast<double>(v[static_cast<size_t>(f)]) : 0.0; };
    bool any[2] = {false, false};
    for (int f = f0; f < f1; ++f) {
        any[0] = any[0] || at(shiftMain, f) != 0.0;
        any[1] = any[1] || at(shiftSecond, f) != 0.0;
    }
    if (!any[0] && !any[1]) return;

    // Pitch of each note per frame. The tracker may follow either string, so the main pitch is
    // whichever frame measurement lies near the note's centre; the second note's own track
    // (refineSecondPitches) is kept as an interval to the main one, gaps interpolated.
    const double centre[2] = {n.centerCents, n.secondCents};
    const int F = f1 - f0;
    std::vector<double> main(static_cast<size_t>(F), nan()), interval(static_cast<size_t>(F), nan());
    for (int i = 0; i < F; ++i) {
        const size_t t = static_cast<size_t>(f0 + i);
        const double p = A.frameCents(t);
        const double q = t < A.secondCents.size() ? static_cast<double>(A.secondCents[t]) : nan();
        if (std::abs(p - centre[0]) < kTrackTolerance) main[static_cast<size_t>(i)] = p;
        else if (std::abs(q - centre[0]) < kTrackTolerance) main[static_cast<size_t>(i)] = q;
    }
    fillGaps(main, centre[0]);
    for (int i = 0; i < F; ++i) {
        const size_t t = static_cast<size_t>(f0 + i);
        const double q = t < A.secondCents.size() ? static_cast<double>(A.secondCents[t]) : nan();
        if (std::abs(q - centre[1]) < kTrackTolerance) interval[static_cast<size_t>(i)] = q - main[static_cast<size_t>(i)];
    }
    fillGaps(interval, centre[1] - centre[0]);

    // Per-sample tracks over [begin - window, end + window).
    trackStart_ = begin_ - windowLength_;
    const SampleIndex trackLength = len + 2 * windowLength_;
    maxPartialHz_ = std::min(8000.0, 0.45 * sampleRate_);
    auto frameValue = [&](const std::vector<double>& v, SampleIndex s) {
        const double x = std::clamp(static_cast<double>(s) / A.hopSize - f0, 0.0, static_cast<double>(F - 1));
        const int i = std::min(static_cast<int>(x), F - 1);
        const int j = std::min(i + 1, F - 1);
        return v[static_cast<size_t>(i)] + (x - i) * (v[static_cast<size_t>(j)] - v[static_cast<size_t>(i)]);
    };
    auto shiftValue = [&](const std::vector<float>& v, SampleIndex s) {
        if (s < begin_ || s >= end_) return 0.0;
        const double x = static_cast<double>(s) / A.hopSize;
        const int i = std::clamp(static_cast<int>(x), f0, f1 - 1);
        const int j = std::min(i + 1, f1 - 1);
        const double a = std::clamp(x - i, 0.0, 1.0);
        return at(v, i) + a * (at(v, j) - at(v, i));
    };
    for (int k = 0; k < 2; ++k) {
        Note& nt = notes_[k];
        nt.shifted = any[k];
        nt.phase.assign(static_cast<size_t>(trackLength), 0.0);
        nt.offset.assign(static_cast<size_t>(trackLength), 0.0);
        double ph = 0.0, off = 0.0, maxHz = 0.0;
        for (SampleIndex i = 0; i < trackLength; ++i) {
            const SampleIndex s = trackStart_ + i;
            const double cents = frameValue(main, s) + (k == 1 ? frameValue(interval, s) : 0.0);
            const double hz = centsToHz(cents);
            const double ratio = std::exp2((k == 0 ? shiftValue(shiftMain, s) : shiftValue(shiftSecond, s)) / 1200.0);
            ph += kTwoPi * hz / sampleRate_;
            if (s >= begin_ && s < end_) off += kTwoPi * hz * (ratio - 1.0) / sampleRate_;
            nt.phase[static_cast<size_t>(i)] = ph;
            nt.offset[static_cast<size_t>(i)] = off;
            if (s >= begin_ && s < end_) maxHz = std::max(maxHz, hz * std::max(1.0, ratio));
        }
        nt.endOffset = off;
        nt.harmonics = std::clamp(static_cast<int>(maxPartialHz_ / std::max(1.0, maxHz)), 1, kMaxHarmonics);
    }
    firstWindow_ = 0;
    lastWindow_ = static_cast<int>((len + hop_ - 1) / hop_);
    for (int k = 0; k < 2; ++k) {
        meanHz_[k].assign(static_cast<size_t>(lastWindow_ + 1), 0.0);
        for (int w = 0; w <= lastWindow_; ++w) {
            const SampleIndex a = begin_ + (w - 1) * hop_ - trackStart_;
            const double dph = notes_[k].phase[static_cast<size_t>(a + windowLength_ - 1)] - notes_[k].phase[static_cast<size_t>(a)];
            meanHz_[k][static_cast<size_t>(w)] = dph / kTwoPi * sampleRate_ / static_cast<double>(windowLength_ - 1);
        }
    }
    returnLength_ = std::max<SampleIndex>(1, std::min<SampleIndex>(static_cast<SampleIndex>(std::lround(kReturnSeconds * sampleRate_)), len / 4));
    active_ = true;
}

void DoubleStopShifter::windowChange(int w, const float* const* source, SampleIndex srcStart, SampleIndex srcLength,
                                     int numChannels, std::vector<std::vector<double>>& out) const {
    const int L = static_cast<int>(windowLength_);
    const SampleIndex w0 = begin_ + (w - 1) * hop_;
    const int H[2] = {notes_[0].harmonics, notes_[1].harmonics};
    const double f[2] = {meanHz_[0][static_cast<size_t>(w)], meanHz_[1][static_cast<size_t>(w)]};

    // Fitted components. Each is a partial of one note (its basis: cos and sin of h * phase of
    // that note), and belongs to one or, when two partials of the two notes (nearly) coincide, to
    // both notes: such a pair is fitted as one component, with t * cos and t * sin columns
    // (t = time in the window) that absorb the small frequency difference, and shared between
    // the notes in proportion to their neighbouring partials (spectral envelopes are smooth).
    struct Component {
        int note, h, col, cols;
        double hz;
        int otherH = 0;      ///< merged: harmonic number of the other note's partial
        double share = 1.0;  ///< merged: share of `note` (the rest belongs to the other note)
    };
    std::vector<Component> comps;
    std::array<std::vector<int>, 2> compOf;  // compOf[k][h - 1] = component holding partial h of note k
    compOf[0].assign(static_cast<size_t>(H[0]), -1);
    compOf[1].assign(static_cast<size_t>(H[1]), -1);
    const double mergeHz = kMergeCycles * sampleRate_ / static_cast<double>(L);
    int K = 0;
    for (int h = 1; h <= H[0]; ++h) {
        const double hz = h * f[0];
        const int hb = static_cast<int>(std::lround(hz / f[1]));
        Component c{0, h, K, 2, hz};
        if (hb >= 1 && hb <= H[1] && compOf[1][static_cast<size_t>(hb - 1)] < 0 && std::abs(hz - hb * f[1]) < mergeHz) {
            c.otherH = hb;
            c.cols = 4;
            compOf[1][static_cast<size_t>(hb - 1)] = static_cast<int>(comps.size());
        }
        compOf[0][static_cast<size_t>(h - 1)] = static_cast<int>(comps.size());
        comps.push_back(c);
        K += c.cols;
    }
    for (int h = 1; h <= H[1]; ++h) {
        if (compOf[1][static_cast<size_t>(h - 1)] >= 0) continue;
        Component c{1, h, K, 2, h * f[1]};
        compOf[1][static_cast<size_t>(h - 1)] = static_cast<int>(comps.size());
        comps.push_back(c);
        K += c.cols;
    }

    std::vector<double> X(static_cast<size_t>(L) * K), tt(static_cast<size_t>(L)), weight(static_cast<size_t>(L));
    std::vector<std::complex<double>> zh[2] = {std::vector<std::complex<double>>(static_cast<size_t>(H[0]) + 1),
                                                std::vector<std::complex<double>>(static_cast<size_t>(H[1]) + 1)};
    auto harmonicsAt = [&](size_t idx) {
        for (int k = 0; k < 2; ++k) {
            const double ph = notes_[k].phase[idx];
            const std::complex<double> z1(std::cos(ph), std::sin(ph));
            std::complex<double> z(1.0, 0.0);
            for (int h = 1; h <= H[k]; ++h) {
                z *= z1;
                zh[k][static_cast<size_t>(h)] = z;
            }
        }
    };
    for (int i = 0; i < L; ++i) {
        weight[static_cast<size_t>(i)] = 0.5 - 0.5 * std::cos(kTwoPi * (i + 0.5) / L);
        tt[static_cast<size_t>(i)] = (i + 0.5) / L - 0.5;
        harmonicsAt(static_cast<size_t>(w0 + i - trackStart_));
        double* row = &X[static_cast<size_t>(i) * K];
        for (const auto& c : comps) {
            const std::complex<double> z = zh[c.note][static_cast<size_t>(c.h)];
            row[c.col] = z.real();
            row[c.col + 1] = z.imag();
            if (c.cols == 4) {
                row[c.col + 2] = tt[static_cast<size_t>(i)] * z.real();
                row[c.col + 3] = tt[static_cast<size_t>(i)] * z.imag();
            }
        }
    }
    // Normal equations; partials far apart in frequency are orthogonal under the window.
    std::vector<double> freq(static_cast<size_t>(K));
    for (const auto& c : comps)
        for (int q = 0; q < c.cols; ++q) freq[static_cast<size_t>(c.col + q)] = c.hz;
    std::vector<std::pair<int, int>> pairs;
    for (int a = 0; a < K; ++a)
        for (int b = 0; b <= a; ++b)
            if (std::abs(freq[static_cast<size_t>(a)] - freq[static_cast<size_t>(b)]) < kBandHz) pairs.emplace_back(a, b);
    std::vector<double> G(static_cast<size_t>(K) * K, 0.0);
    std::vector<std::vector<double>> rhs(static_cast<size_t>(numChannels), std::vector<double>(static_cast<size_t>(K), 0.0));
    for (int i = 0; i < L; ++i) {
        const double wi = weight[static_cast<size_t>(i)];
        const double* row = &X[static_cast<size_t>(i) * K];
        for (const auto& [a, b] : pairs) G[static_cast<size_t>(a) * K + b] += wi * row[a] * row[b];
        const SampleIndex s = w0 + i;
        for (int ch = 0; ch < numChannels; ++ch) {
            const SampleIndex o = s - srcStart;
            const double x = (s >= 0 && s < numSamples_ && o >= 0 && o < srcLength) ? source[ch][o] : 0.0;
            if (x == 0.0) continue;
            auto& r = rhs[static_cast<size_t>(ch)];
            for (int c = 0; c < K; ++c) r[static_cast<size_t>(c)] += wi * x * row[c];
        }
    }
    // Ridge relative to the plain (cos / sin) columns, the same for every column.
    double meanDiag = 0.0;
    for (const auto& c : comps) meanDiag += G[static_cast<size_t>(c.col) * K + c.col] + G[static_cast<size_t>(c.col + 1) * K + c.col + 1];
    meanDiag /= 2.0 * static_cast<double>(comps.size());
    for (int a = 0; a < K; ++a) {
        G[static_cast<size_t>(a) * K + a] += kRegularisation * meanDiag + 1e-12;
        for (int b = 0; b < a; ++b) G[static_cast<size_t>(b) * K + a] = G[static_cast<size_t>(a) * K + b];
    }
    for (auto& o : out) std::fill(o.begin(), o.end(), 0.0);
    if (!choleskySolve(G, K, rhs)) return;

    // Shares of merged components, per channel: each note's own (unmerged) partials around it.
    std::vector<std::vector<double>> share(static_cast<size_t>(numChannels), std::vector<double>(comps.size(), 1.0));
    for (int ch = 0; ch < numChannels; ++ch) {
        const auto& th = rhs[static_cast<size_t>(ch)];
        auto own = [&](int k, int h) {  // magnitude of partial h of note k if it has its own component, else -1
            if (h < 1 || h > H[k]) return -1.0;
            const Component& c = comps[static_cast<size_t>(compOf[k][static_cast<size_t>(h - 1)])];
            if (c.otherH != 0) return -1.0;
            return std::hypot(th[static_cast<size_t>(c.col)], th[static_cast<size_t>(c.col + 1)]);
        };
        auto envelope = [&](int k, int h) {  // geometric mean of the nearest own partials below and above
            double lo = -1.0, hi = -1.0;
            for (int d = 1; d <= 3 && lo < 0.0; ++d) lo = own(k, h - d);
            for (int d = 1; d <= 3 && hi < 0.0; ++d) hi = own(k, h + d);
            if (lo < 0.0 && hi < 0.0) return -1.0;
            if (lo < 0.0) return std::max(1e-30, hi);
            if (hi < 0.0) return std::max(1e-30, lo);
            return std::sqrt(std::max(1e-30, lo) * std::max(1e-30, hi));
        };
        for (size_t j = 0; j < comps.size(); ++j) {
            const Component& c = comps[j];
            if (c.otherH == 0) continue;
            const double ea = envelope(c.note, c.h), eb = envelope(1 - c.note, c.otherH);
            share[static_cast<size_t>(ch)][j] = (ea < 0.0 || eb < 0.0) ? 0.5 : ea / (ea + eb);
        }
    }

    // Change = shifted partials - partials as played, under the synthesis window (Hann, sums to
    // one at half overlap). Zero outside the note.
    const SampleIndex returnStart = end_ - returnLength_;
    std::vector<std::complex<double>> move[2] = {std::vector<std::complex<double>>(static_cast<size_t>(H[0]) + 1),
                                                  std::vector<std::complex<double>>(static_cast<size_t>(H[1]) + 1)};
    std::vector<double> d(static_cast<size_t>(numChannels));
    for (int i = 0; i < L; ++i) {
        const SampleIndex s = w0 + i;
        if (s < begin_ || s >= end_) continue;
        const double sw = 0.5 - 0.5 * std::cos(kTwoPi * i / L);
        const double ti = tt[static_cast<size_t>(i)];
        const size_t idx = static_cast<size_t>(s - trackStart_);
        const double g = s >= returnStart ? smoothStep((static_cast<double>(s - returnStart) + 0.5) / static_cast<double>(returnLength_)) : 0.0;
        harmonicsAt(idx);
        // move[k][h] = phase rotation that moves partial h of note k, minus one.
        for (int k = 0; k < 2; ++k) {
            const Note& nt = notes_[k];
            if (!nt.shifted) continue;
            const double off = nt.offset[idx];
            const std::complex<double> u1(std::cos(off), std::sin(off));
            std::complex<double> u(1.0, 0.0);
            for (int h = 1; h <= H[k]; ++h) {
                u *= u1;
                std::complex<double> uh = u;
                if (g > 0.0) {
                    // Return each partial to its recorded phase (nearest whole turn).
                    const double c = std::remainder(h * nt.endOffset, kTwoPi);
                    uh *= std::complex<double>(std::cos(g * c), -std::sin(g * c));
                }
                move[k][static_cast<size_t>(h)] = uh - 1.0;
            }
        }
        std::fill(d.begin(), d.end(), 0.0);
        for (size_t j = 0; j < comps.size(); ++j) {
            const Component& c = comps[j];
            const bool movesOwn = notes_[c.note].shifted, movesOther = c.otherH != 0 && notes_[1 - c.note].shifted;
            if (!movesOwn && !movesOther) continue;
            const std::complex<double> z = zh[c.note][static_cast<size_t>(c.h)];
            const std::complex<double> mOwn = movesOwn ? move[c.note][static_cast<size_t>(c.h)] : 0.0;
            const std::complex<double> mOther = movesOther ? move[1 - c.note][static_cast<size_t>(c.otherH)] : 0.0;
            for (int ch = 0; ch < numChannels; ++ch) {
                const auto& th = rhs[static_cast<size_t>(ch)];
                // Component = Re{A(t) z} with A(t) = (a - i b) + t (a' - i b').
                std::complex<double> A(th[static_cast<size_t>(c.col)], -th[static_cast<size_t>(c.col + 1)]);
                if (c.cols == 4) A += ti * std::complex<double>(th[static_cast<size_t>(c.col + 2)], -th[static_cast<size_t>(c.col + 3)]);
                const double r = share[static_cast<size_t>(ch)][j];
                d[static_cast<size_t>(ch)] += (A * z * (r * mOwn + (1.0 - r) * mOther)).real();
            }
        }
        for (int ch = 0; ch < numChannels; ++ch) out[static_cast<size_t>(ch)][static_cast<size_t>(i)] = sw * d[static_cast<size_t>(ch)];
    }
}

void DoubleStopShifter::addChange(const float* const* source, SampleIndex srcStart, SampleIndex srcLength,
                                  int numChannels, SampleIndex from, SampleIndex to, float* const* dest,
                                  SampleIndex destStart) const {
    if (!active_ || numChannels <= 0) return;
    from = std::max(from, begin_);
    to = std::min(to, end_);
    if (to <= from) return;
    // Window w covers [begin + (w - 1) hop, begin + (w + 1) hop).
    const int wa = std::max(firstWindow_, static_cast<int>(std::floor(static_cast<double>(from - begin_) / static_cast<double>(hop_))));
    const int wb = std::min(lastWindow_, static_cast<int>(std::ceil(static_cast<double>(to - begin_) / static_cast<double>(hop_))));
    std::vector<std::vector<double>> out(static_cast<size_t>(numChannels), std::vector<double>(static_cast<size_t>(windowLength_)));
    for (int w = wa; w <= wb; ++w) {
        const SampleIndex w0 = begin_ + (w - 1) * hop_;
        if (w0 + windowLength_ <= from || w0 >= to) continue;
        windowChange(w, source, srcStart, srcLength, numChannels, out);
        const SampleIndex s0 = std::max(from, w0), s1 = std::min(to, w0 + windowLength_);
        for (int ch = 0; ch < numChannels; ++ch)
            for (SampleIndex s = s0; s < s1; ++s)
                dest[ch][s - destStart] += static_cast<float>(out[static_cast<size_t>(ch)][static_cast<size_t>(s - w0)]);
    }
}

}  // namespace pitchcore::detail
