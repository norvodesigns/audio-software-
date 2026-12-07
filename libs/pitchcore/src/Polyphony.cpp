#include "Polyphony.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <memory>

#include "Fft.h"
#include "Segmenter.h"

namespace pitchcore::detail {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kMatchCents = 45.0;       ///< Partial within this distance of h * f0 belongs to f0.
constexpr double kPeakRangeDb = 50.0;      ///< Peaks this far below the strongest one are ignored.
constexpr double kMaxPartialHz = 7000.0;
constexpr double kSecondMinShare = 0.08;   ///< Second note must carry at least this share of the power...
constexpr double kSecondExplains = 0.6;    ///< ...and explain this much of what f0 leaves unexplained.
constexpr double kSubharmonicResidual = 0.06;  ///< Power allowed off the two notes' harmonics.
/// A quieter note on the subharmonic's multiples of 2 or 4 (4 or 6), not shared with the louder
/// note, must carry this share of the harmonic power to count as the second note of a double stop.
constexpr double kPartnerShare = 0.05;

double centsBetween(double a, double b) { return 1200.0 * std::log2(a / b); }

}  // namespace

PolyphonyDetector::PolyphonyDetector(double sampleRate, double minHz, double maxHz)
    : sampleRate_(sampleRate), minHz_(minHz), maxHz_(maxHz) {
    window_ = Fft::nextPowerOfTwo(static_cast<int>(sampleRate * 0.08));
    fftSize_ = window_;
    hann_.resize(static_cast<size_t>(window_));
    for (int i = 0; i < window_; ++i) hann_[static_cast<size_t>(i)] = 0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / window_);
    db_.resize(static_cast<size_t>(fftSize_ / 2 + 1));
}

void PolyphonyDetector::spectrum(const float* x, std::int64_t n, std::int64_t center) {
    static thread_local std::vector<std::complex<double>> buf;
    static thread_local std::unique_ptr<Fft> fft;
    if (!fft || fft->size() != fftSize_) fft = std::make_unique<Fft>(fftSize_);
    buf.assign(static_cast<size_t>(fftSize_), {0.0, 0.0});
    const std::int64_t start = center - window_ / 2;
    for (int i = 0; i < window_; ++i) {
        const std::int64_t idx = start + i;
        if (idx >= 0 && idx < n) buf[static_cast<size_t>(i)] = {x[idx] * hann_[static_cast<size_t>(i)], 0.0};
    }
    fft->forward(buf.data());
    for (int k = 0; k <= fftSize_ / 2; ++k) db_[static_cast<size_t>(k)] = 10.0 * std::log10(std::norm(buf[static_cast<size_t>(k)]) + 1e-20);
}

void PolyphonyDetector::findPeaks() {
    peaks_.clear();
    const double binHz = sampleRate_ / fftSize_;
    const int k0 = std::max(2, static_cast<int>(0.9 * minHz_ / binHz));
    const int k1 = std::min(fftSize_ / 2 - 2, static_cast<int>(std::min(kMaxPartialHz, 0.45 * sampleRate_) / binHz));
    double top = -1e9;
    for (int k = k0; k <= k1; ++k) top = std::max(top, db_[static_cast<size_t>(k)]);
    const double floorDb = top - kPeakRangeDb;
    for (int k = k0; k <= k1; ++k) {
        const double a = db_[static_cast<size_t>(k - 1)], b = db_[static_cast<size_t>(k)], c = db_[static_cast<size_t>(k + 1)];
        if (b < floorDb || b < a || b <= c) continue;
        const double den = a - 2.0 * b + c;
        const double p = den < 0.0 ? 0.5 * (a - c) / den : 0.0;
        const double level = b - 0.25 * (a - c) * p;
        peaks_.push_back({(k + p) * binHz, std::pow(10.0, level / 10.0)});
    }
}

bool PolyphonyDetector::isHarmonic(double hz, double f) const {
    const int h = static_cast<int>(std::lround(hz / f));
    if (h < 1) return false;
    const double binHz = sampleRate_ / fftSize_;
    const double tol = std::max(kMatchCents, std::abs(centsBetween(h * f + 0.7 * binHz, h * f)));
    return std::abs(centsBetween(hz, h * f)) <= tol;
}

double PolyphonyDetector::harmonicPower(double f, const std::vector<char>* taken, std::vector<char>* mark) const {
    double p = 0.0;
    for (size_t j = 0; j < peaks_.size(); ++j) {
        if (taken && (*taken)[j]) continue;
        if (!isHarmonic(peaks_[j].hz, f)) continue;
        p += peaks_[j].power;
        if (mark) (*mark)[j] = 1;
    }
    return p;
}

SecondPitch PolyphonyDetector::analyseUnpitched(const float* x, std::int64_t n, std::int64_t center) {
    SecondPitch out;
    spectrum(x, n, center);
    findPeaks();
    if (peaks_.size() < 4) return out;
    double total = 0.0;
    for (const auto& p : peaks_) total += p.power;
    // Best single explanation among peaks that can be a fundamental.
    double best1 = 0.0, f1 = 0.0;
    for (const auto& p : peaks_) {
        if (p.hz < minHz_ || p.hz > maxHz_) continue;
        const double e = harmonicPower(p.hz, nullptr, nullptr);
        if (e > best1) {
            best1 = e;
            f1 = p.hz;
        }
    }
    if (f1 <= 0.0 || best1 < 0.2 * total) return out;
    std::vector<char> taken(peaks_.size(), 0);
    harmonicPower(f1, nullptr, &taken);
    double best2 = 0.0, f2 = 0.0;
    for (size_t i = 0; i < peaks_.size(); ++i) {
        const double hz = peaks_[i].hz;
        if (taken[i] || hz < minHz_ || hz > maxHz_) continue;
        bool related = false;
        for (int k = 1; k <= 8 && !related; ++k)
            related = std::abs(centsBetween(hz, k * f1)) < 60.0 || std::abs(centsBetween(hz * k, f1)) < 60.0;
        if (related) continue;
        const double g = harmonicPower(hz, &taken, nullptr);
        if (g > best2) {
            best2 = g;
            f2 = hz;
        }
    }
    if (f2 <= 0.0 || best2 < 0.1 * total || best1 + best2 < 0.85 * total) return out;
    out.mainHz = static_cast<float>(std::max(f1, f2));
    out.cents = static_cast<float>(hzToCents(std::min(f1, f2)));
    out.share = static_cast<float>((f2 > f1 ? best1 : best2) / total);
    return out;
}

SecondPitch PolyphonyDetector::analyse(const float* x, std::int64_t n, std::int64_t center, double f0) {
    SecondPitch out;
    if (f0 <= 0.0) return out;
    spectrum(x, n, center);
    findPeaks();
    if (peaks_.size() < 2) return out;
    const double binHz = sampleRate_ / fftSize_;

    // Harmonic number of a peak relative to `f`, or 0 when it is not a harmonic of `f`.
    auto harmonicOf = [&](double hz, double f) -> int {
        const int h = static_cast<int>(std::lround(hz / f));
        if (h < 1) return 0;
        const double tol = std::max(kMatchCents, std::abs(centsBetween(h * f + 0.7 * binHz, h * f)));
        return std::abs(centsBetween(hz, h * f)) <= tol ? h : 0;
    };

    double total = 0.0, explained = 0.0;
    std::vector<int> harm(peaks_.size(), 0);
    for (size_t i = 0; i < peaks_.size(); ++i) {
        total += peaks_[i].power;
        harm[i] = harmonicOf(peaks_[i].hz, f0);
        if (harm[i] > 0) explained += peaks_[i].power;
    }
    if (total <= 0.0) return out;
    const double unexplained = total - explained;
    out.unexplained = static_cast<float>(unexplained / total);

    constexpr int kMaxH = 24;
    double H[kMaxH + 1] = {};
    for (size_t i = 0; i < peaks_.size(); ++i)
        if (harm[i] > 0 && harm[i] <= kMaxH) H[harm[i]] += peaks_[i].power;
    double sumH = 0.0;
    int present = 0;
    for (int h = 1; h <= kMaxH; ++h) {
        sumH += H[h];
        if (H[h] > 0.0) ++present;
    }
    // A single note tracked at a third or fifth of its pitch: only every 3rd (5th) harmonic sounds.
    // Unless a quieter second note sounds a fifth / fourth (thirds) away, on its own multiples:
    // then this is the common subharmonic of a double stop (case 2).
    if (sumH > 0.0 && present >= 2) {
        for (int m : {3, 5}) {
            if (m * f0 > maxHz_) continue;
            double on = 0.0;
            for (int h = m; h <= kMaxH; h += m) on += H[h];
            // (Reverb of earlier notes can land on the other harmonics, hence not 100%; a real
            // note at the low pitch has strong 1st and 2nd harmonics.)
            if (on < 0.8 * sumH) continue;
            double partner = 0.0;
            for (int p : {m - 1, m + 1}) {
                double only = 0.0;
                for (int h = p; h <= kMaxH; h += p)
                    if (h % m != 0) only += H[h];
                partner = std::max(partner, only);
            }
            if (partner >= kPartnerShare * sumH) continue;
            out.upper = m;
            out.lower = 0;
            return out;
        }
    }

    // Case 2: the tracker found the common subharmonic of two notes (a fifth: only harmonics that
    // are multiples of 2 or 3 sound; a fourth: multiples of 3 or 4; thirds: 4 and 5, 5 and 6). The
    // second note may also be the reverb of the previous one (rejectRingingStrings sorts that out).
    static constexpr int kPairs[4][2] = {{2, 3}, {3, 4}, {4, 5}, {5, 6}};
    for (const auto& pr : kPairs) {
        const int a = pr[0], b = pr[1];
        if (sumH <= 0.0 || present < 4 || b * f0 > maxHz_) continue;
        double rest = 0.0, onA = 0.0, onB = 0.0;
        for (int h = 1; h <= kMaxH; ++h) {
            if (h % a == 0) onA += H[h];
            if (h % b == 0) onB += H[h];
            if (h % a != 0 && h % b != 0) rest += H[h];
        }
        if (H[1] <= 0.01 * sumH && rest <= kSubharmonicResidual * sumH && onA >= 0.1 * sumH && onB >= 0.1 * sumH) {
            out.upper = b;
            out.lower = a;
            out.cents = static_cast<float>(hzToCents(a * f0));
            return out;
        }
    }

    // Case 3: the tracker follows one note, the other note's partials are left over.
    if (unexplained >= kSecondMinShare * total) {
        double bestGain = 0.0, bestHz = 0.0;
        for (size_t i = 0; i < peaks_.size(); ++i) {
            if (harm[i] > 0) continue;
            const double f2 = peaks_[i].hz;
            if (f2 < minHz_ || f2 > maxHz_) continue;
            // Octave-related pitches cannot be told apart from a change of tone colour.
            bool related = false;
            for (int k = 1; k <= 8 && !related; ++k)
                related = std::abs(centsBetween(f2, k * f0)) < 60.0 || std::abs(centsBetween(f2 * k, f0)) < 60.0;
            if (related) continue;
            double gain = 0.0;
            for (size_t j = 0; j < peaks_.size(); ++j)
                if (harm[j] == 0 && harmonicOf(peaks_[j].hz, f2) > 0) gain += peaks_[j].power;
            if (gain > bestGain) {
                bestGain = gain;
                bestHz = f2;
            }
        }
        out.share = static_cast<float>(bestGain / total);
        out.secondDb = static_cast<float>(10.0 * std::log10(bestGain + 1e-30));
        if (bestHz > 0.0 && bestGain >= kSecondExplains * unexplained && bestGain >= kSecondMinShare * total)
            out.cents = static_cast<float>(hzToCents(bestHz));
    }

    return out;
}

void detectDoubleStops(const float* x, std::int64_t n, double sampleRate, int hopSize, double minHz, double maxHz,
                       const std::vector<float>& levelDb, std::vector<float>& f0, std::vector<float>& secondCents,
                       std::vector<float>& secondLevelDb) {
    const int T = static_cast<int>(f0.size());
    secondCents.assign(static_cast<size_t>(T), kNoPitch);
    secondLevelDb.assign(static_cast<size_t>(T), kNoPitch);
    if (T == 0) return;
    PolyphonyDetector det(sampleRate, minHz, maxHz);
    const int halfFrames = std::max(1, det.window() / 2 / hopSize);
    std::vector<int> upper(static_cast<size_t>(T), 0), lower(static_cast<size_t>(T), 0);
    constexpr int kStep = 2;
    // Loud frames the tracker left unvoiced may be a double stop whose common period lies below
    // the tracking range (e.g. open D and A strings together).
    float loud = -200.0f;
    {
        std::vector<float> lv;
        for (size_t t = 0; t < levelDb.size(); ++t)
            if (levelDb[t] > -75.0f) lv.push_back(levelDb[t]);
        if (!lv.empty()) {
            const size_t k = static_cast<size_t>(0.95 * static_cast<double>(lv.size() - 1));
            std::nth_element(lv.begin(), lv.begin() + static_cast<long>(k), lv.end());
            loud = lv[k];
        }
    }
    std::vector<float> rescued(static_cast<size_t>(T), 0.0f), rescuedSecond(static_cast<size_t>(T), kNoPitch);
    for (int t = 0; t < T; t += kStep) {
        if (f0[static_cast<size_t>(t)] <= 0.0f) {
            if (static_cast<size_t>(t) >= levelDb.size() || levelDb[static_cast<size_t>(t)] < loud - 12.0f) continue;
            const auto r = det.analyseUnpitched(x, n, static_cast<std::int64_t>(t) * hopSize);
            if (r.mainHz <= 0.0f) continue;
            for (int k = t; k < std::min(T, t + kStep); ++k) {
                if (f0[static_cast<size_t>(k)] > 0.0f) continue;
                rescued[static_cast<size_t>(k)] = r.mainHz;
                rescuedSecond[static_cast<size_t>(k)] = r.cents;
                secondLevelDb[static_cast<size_t>(k)] = r.share > 0.0f ? 10.0f * std::log10(r.share) : kNoPitch;
            }
            continue;
        }
        // Average pitch over the analysis window (same note only), so vibrato does not smear the match.
        const double ct = hzToCents(f0[static_cast<size_t>(t)]);
        double sum = 0.0;
        int count = 0;
        for (int k = std::max(0, t - halfFrames); k <= std::min(T - 1, t + halfFrames); ++k) {
            const float fk = f0[static_cast<size_t>(k)];
            if (fk <= 0.0f) continue;
            const double ck = hzToCents(fk);
            if (std::abs(ck - ct) > 100.0) continue;
            sum += ck;
            ++count;
        }
        const double f = centsToHz(count > 0 ? sum / count : ct);
        const auto r = det.analyse(x, n, static_cast<std::int64_t>(t) * hopSize, f);
        for (int k = t; k < std::min(T, t + kStep); ++k) {
            if (f0[static_cast<size_t>(k)] <= 0.0f) continue;
            secondCents[static_cast<size_t>(k)] = r.cents;
            if (r.share > 0.0f) secondLevelDb[static_cast<size_t>(k)] = 10.0f * std::log10(r.share);
            upper[static_cast<size_t>(k)] = r.upper;
            lower[static_cast<size_t>(k)] = r.lower;
        }
    }
    // Rescued runs need at least 100 ms of consistent pitches, and must not just continue the
    // single note before them (its reverb or a noisy bow change). Continuing the same double stop
    // (the tracker lost it part-way) is fine.
    const int minRun = std::max(2, static_cast<int>(std::lround(0.1 * sampleRate / hopSize)));
    for (int t = 0; t < T;) {
        if (rescued[static_cast<size_t>(t)] <= 0.0f) { ++t; continue; }
        int u = t + 1;
        while (u < T && rescued[static_cast<size_t>(u)] > 0.0f &&
               std::abs(centsBetween(rescued[static_cast<size_t>(u)], rescued[static_cast<size_t>(u - 1)])) < 60.0)
            ++u;
        bool continues = false;
        for (int k = t - 1; k >= std::max(0, t - minRun); --k) {
            const float fk = f0[static_cast<size_t>(k)];
            if (fk <= 0.0f) continue;
            const double ck = hzToCents(fk), main = hzToCents(rescued[static_cast<size_t>(t)]);
            const double second = rescuedSecond[static_cast<size_t>(t)];
            const bool onMain = std::abs(ck - main) < 60.0, onSecond = std::abs(ck - second) < 60.0;
            const float prevSecond = secondCents[static_cast<size_t>(k)];
            const double other = onMain ? second : main;
            const bool samePair = !std::isnan(prevSecond) && std::abs(prevSecond - other) < 60.0;
            continues = (onMain || onSecond) && !samePair;
            break;
        }
        if (u - t >= minRun && !continues) {
            for (int k = t; k < u; ++k) {
                f0[static_cast<size_t>(k)] = rescued[static_cast<size_t>(k)];
                secondCents[static_cast<size_t>(k)] = rescuedSecond[static_cast<size_t>(k)];
            }
        }
        t = u;
    }
    // A subharmonic track is replaced by the upper note where at least three evaluations in a row
    // agree (isolated hits are more likely a single note with a weak fundamental).
    for (int t = 0; t < T;) {
        if (upper[static_cast<size_t>(t)] == 0) { ++t; continue; }
        int u = t;
        while (u < T && upper[static_cast<size_t>(u)] == upper[static_cast<size_t>(t)] && lower[static_cast<size_t>(u)] == lower[static_cast<size_t>(t)]) ++u;
        for (int k = t; k < u; ++k) {
            auto& f = f0[static_cast<size_t>(k)];
            if (u - t >= 3 * kStep) {
                const auto up = static_cast<float>(upper[static_cast<size_t>(k)]);
                const auto lo = static_cast<float>(lower[static_cast<size_t>(k)]);
                secondCents[static_cast<size_t>(k)] = lo > 0.0f ? static_cast<float>(hzToCents(f * lo)) : kNoPitch;
                f *= up;
            } else {
                secondCents[static_cast<size_t>(k)] = kNoPitch;
            }
        }
        t = u;
    }
}

void rejectRingingStrings(Analysis& A, const std::vector<float>& level, const AnalysisSettings& S) {
    if (A.secondCents.size() != A.frames.size() || level.size() != A.frames.size()) return;
    constexpr double kMaxFadeDbPerSecond = -20.0;
    constexpr double kMaxFadeRecentDbPerSecond = -10.0;
    constexpr double kRecentSeconds = 0.6;
    constexpr double kMinRecentSeconds = 0.25;  ///< Shorter notes cannot show whether it fades.
    const int edge = std::max(1, static_cast<int>(std::lround(0.04 * A.sampleRate / A.hopSize)));
    for (size_t i = 0; i < A.notes.size(); ++i) {
        Note& n = A.notes[i];
        if (!n.isDoubleStop()) continue;
        int a, b;
        framesOf(A, n.start, n.end, a, b);
        const int e = (b - a) > 4 * edge ? edge : 0;
        double st = 0, sl = 0, stt = 0, stl = 0;
        int count = 0;
        for (int f = a + e; f < b - e; ++f) {
            const float c2 = A.secondCents[static_cast<size_t>(f)], l = level[static_cast<size_t>(f)];
            if (std::isnan(c2) || std::isnan(l) || std::abs(c2 - n.secondCents) > 70.0) continue;
            const double t = A.frameTime(static_cast<size_t>(f));
            st += t;
            sl += l;
            stt += t * t;
            stl += t * l;
            ++count;
        }
        const double den = count * stt - st * st;
        const double slope = count >= 4 && den > 0.0 ? (count * stl - st * sl) / den : 0.0;
        // The second pitch is a note played shortly before (its own string or the room still sounding it).
        bool recent = false;
        for (size_t j = i; j-- > 0;) {
            const Note& p = A.notes[j];
            if (static_cast<double>(n.start - p.end) > kRecentSeconds * A.sampleRate) break;
            if (std::abs(p.centerCents - n.secondCents) < 60.0) recent = true;
        }
        const double seconds = static_cast<double>(n.length()) / A.sampleRate;
        const bool keep = recent ? (seconds >= kMinRecentSeconds && slope >= kMaxFadeRecentDbPerSecond) : slope >= kMaxFadeDbPerSecond;
        if (keep) continue;
        for (int f = a; f < b; ++f) A.secondCents[static_cast<size_t>(f)] = kNoPitch;
        computeNoteStats(A, S, n);
    }
}

void absorbTransitionOverlaps(Analysis& A, const AnalysisSettings& S) {
    constexpr double kMaxSeconds = 0.15;
    constexpr double kSameCents = 60.0;
    const SampleIndex contiguous = 3 * static_cast<SampleIndex>(A.hopSize);
    for (size_t i = 1; i + 1 < A.notes.size();) {
        const Note& n = A.notes[i];
        Note& p = A.notes[i - 1];
        Note& q = A.notes[i + 1];
        const bool shortOverlap = n.isDoubleStop() && static_cast<double>(n.length()) < kMaxSeconds * A.sampleRate &&
                                  n.start - p.end <= contiguous && q.start - n.end <= contiguous;
        auto near = [&](double a, double b) { return std::abs(a - b) < kSameCents; };
        if (!shortOverlap || !((near(n.centerCents, p.centerCents) && near(n.secondCents, q.centerCents)) ||
                               (near(n.secondCents, p.centerCents) && near(n.centerCents, q.centerCents)))) {
            ++i;
            continue;
        }
        int a, b;
        framesOf(A, n.start, n.end, a, b);
        for (int f = a; f < b; ++f)
            if (static_cast<size_t>(f) < A.secondCents.size()) A.secondCents[static_cast<size_t>(f)] = kNoPitch;
        const SampleIndex mid = (n.start + n.end) / 2;
        p.end = mid;
        q.start = mid;
        A.notes.erase(A.notes.begin() + static_cast<long>(i));
        computeNoteStats(A, S, A.notes[i - 1]);
        computeNoteStats(A, S, A.notes[i]);
    }
}

void refineSecondPitches(const float* x, std::int64_t n, Analysis& A, const AnalysisSettings& S) {
    if (A.secondCents.size() != A.frames.size()) return;
    constexpr double kTolerance = 80.0, kMinShare = 0.01, kConfirmShare = 0.5;
    const double sr = A.sampleRate;
    const int L = std::max(64, static_cast<int>(std::lround(0.032 * sr)));
    // Harmonics within this distance of the other note's partials are left out: over the short
    // window they leak into each other and pull the estimate towards the other note.
    const double kClearHz = 2.5 * sr / L;
    std::vector<double> w(static_cast<size_t>(L));
    for (int i = 0; i < L; ++i) w[static_cast<size_t>(i)] = 0.5 - 0.5 * std::cos(2.0 * kPi * (i + 0.5) / L);
    std::vector<double> seg(static_cast<size_t>(L));
    std::vector<std::complex<double>> base;

    // Load the window around frame t; returns its energy.
    auto load = [&](size_t t) {
        const std::int64_t s0 = static_cast<std::int64_t>(t) * A.hopSize - L / 2;
        double energy = 0.0;
        for (int k = 0; k < L; ++k) {
            const std::int64_t s = s0 + k;
            seg[static_cast<size_t>(k)] = (s >= 0 && s < n ? x[s] : 0.0f) * w[static_cast<size_t>(k)];
            energy += seg[static_cast<size_t>(k)] * seg[static_cast<size_t>(k)];
        }
        return energy;
    };
    // Harmonic energy of the second note on a grid of offsets (cents) around a pitch track that
    // moves by `glide(k)` cents over the window (k = sample in window): sum over its harmonics
    // clear of the main note's. Returns the refined offset, or NaN without a clear peak.
    auto search = [&](double centreCents, double mainHz, double energy, double range, double step, double maxHz,
                      const std::vector<double>* glide) {
        const double fc = centsToHz(centreCents);
        const int H = std::max(1, static_cast<int>(std::min(maxHz, 0.45 * sr) / fc));
        // Partials as played along the track: base[h][k] = seg[k] * exp(-i h phi(k)).
        base.assign(static_cast<size_t>(H) * L, {0.0, 0.0});
        double ph = 0.0;
        std::vector<char> clear(static_cast<size_t>(H) + 1, 1);
        for (int h = 1; h <= H; ++h) {
            const double hz = h * fc, m = std::round(hz / mainHz);
            clear[static_cast<size_t>(h)] = !(m >= 1.0 && std::abs(hz - m * mainHz) < kClearHz);
        }
        for (int k = 0; k < L; ++k) {
            const double cents = glide ? (*glide)[static_cast<size_t>(k)] : 0.0;
            ph += 2.0 * kPi * fc * std::exp2(cents / 1200.0) / sr;
            const std::complex<double> z1(std::cos(ph), -std::sin(ph));
            std::complex<double> z(seg[static_cast<size_t>(k)], 0.0);
            for (int h = 1; h <= H; ++h) {
                z *= z1;
                base[static_cast<size_t>(h - 1) * L + k] = z;
            }
        }
        const int steps = static_cast<int>(std::lround(2.0 * range / step)) + 1;
        std::vector<double> E(static_cast<size_t>(steps), 0.0);
        for (int j = 0; j < steps; ++j) {
            const double dw = 2.0 * kPi * fc * (std::exp2((-range + j * step) / 1200.0) - 1.0) / sr;
            for (int h = 1; h <= H; ++h) {
                if (!clear[static_cast<size_t>(h)]) continue;
                const std::complex<double> rot(std::cos(h * dw), -std::sin(h * dw));
                std::complex<double> z(1.0, 0.0), acc(0.0, 0.0);
                const std::complex<double>* b = &base[static_cast<size_t>(h - 1) * L];
                for (int k = 0; k < L; ++k) {
                    acc += b[k] * z;
                    z *= rot;
                }
                E[static_cast<size_t>(j)] += std::norm(acc);
            }
        }
        const int best = static_cast<int>(std::max_element(E.begin(), E.end()) - E.begin());
        if (best == 0 || best == steps - 1) return std::numeric_limits<double>::quiet_NaN();
        // A partial of amplitude a gives |X|^2 = a^2 L^2 / 16 against its windowed energy 3 a^2 L / 16.
        if (E[static_cast<size_t>(best)] < kMinShare * energy * L / 3.0) return std::numeric_limits<double>::quiet_NaN();
        const double ya = E[static_cast<size_t>(best - 1)], yb = E[static_cast<size_t>(best)], yc = E[static_cast<size_t>(best + 1)];
        const double den = ya - 2.0 * yb + yc;
        const double off = den < 0.0 ? std::clamp(0.5 * (ya - yc) / den, -0.5, 0.5) : 0.0;
        return -range + (best + off) * step;
    };
    auto interpolateOdd = [](std::vector<double>& v) {
        const int F = static_cast<int>(v.size());
        for (int i = 1; i < F; i += 2) {
            const double a = v[static_cast<size_t>(i - 1)], b = i + 1 < F ? v[static_cast<size_t>(i + 1)] : a;
            if (!std::isnan(a) && !std::isnan(b)) v[static_cast<size_t>(i)] = 0.5 * (a + b);
        }
    };

    for (auto& note : A.notes) {
        if (!note.isDoubleStop()) continue;
        int f0, f1;
        framesOf(A, note.start, note.end, f0, f1);
        f1 = std::min(f1, static_cast<int>(A.frames.size()));
        const int F = f1 - f0;
        if (F < 3) continue;
        // Main pitch per frame (whichever measurement lies near the note's centre), gaps filled.
        std::vector<double> mainC(static_cast<size_t>(F), NAN);
        for (int i = 0; i < F; ++i) {
            const size_t t = static_cast<size_t>(f0 + i);
            const double p = A.frameCents(t), q = A.secondCents[t];
            if (std::abs(p - note.centerCents) < kTolerance) mainC[static_cast<size_t>(i)] = p;
            else if (std::abs(q - note.centerCents) < kTolerance) mainC[static_cast<size_t>(i)] = q;
        }
        auto fill = [](std::vector<double>& v, double fallback) {
            const int N = static_cast<int>(v.size());
            int prev = -1;
            for (int i = 0; i <= N; ++i) {
                if (i < N && std::isnan(v[static_cast<size_t>(i)])) continue;
                if (prev < 0 && i == N) {
                    std::fill(v.begin(), v.end(), fallback);
                    return false;
                }
                const double a = prev >= 0 ? v[static_cast<size_t>(prev)] : v[static_cast<size_t>(i)];
                const double b = i < N ? v[static_cast<size_t>(i)] : a;
                for (int k = prev + 1; k < i; ++k) v[static_cast<size_t>(k)] = prev < 0 ? b : (i == N ? a : a + (b - a) * (k - prev) / static_cast<double>(i - prev));
                prev = i;
            }
            return true;
        };
        fill(mainC, note.centerCents);

        // Pass 1: steady pitch within the window, +-25 c around the expected second pitch.
        std::vector<double> track(static_cast<size_t>(F), NAN);
        for (int i = 0; i < F; i += 2) {
            const size_t t = static_cast<size_t>(f0 + i);
            const double q = A.secondCents[t];
            const double expected = std::abs(q - note.secondCents) < kTolerance
                                        ? q
                                        : note.secondCents + (mainC[static_cast<size_t>(i)] - note.centerCents);
            const double energy = load(t);
            if (energy <= 0.0) continue;
            const double d = search(expected, centsToHz(mainC[static_cast<size_t>(i)]), energy, 25.0, 5.0, 4000.0, nullptr);
            if (!std::isnan(d)) track[static_cast<size_t>(i)] = expected + d;
        }
        interpolateOdd(track);
        std::vector<double> present = track;  // where the second note was found
        if (!fill(track, note.secondCents)) continue;

        // Pass 2: follow the pass-1 track through the window (vibrato), finer and with more
        // harmonics, close around it.
        std::vector<double> refined(static_cast<size_t>(F), NAN), glide(static_cast<size_t>(L));
        for (int i = 0; i < F; i += 2) {
            if (std::isnan(present[static_cast<size_t>(i)])) continue;
            const size_t t = static_cast<size_t>(f0 + i);
            const double energy = load(t);
            const double centre = track[static_cast<size_t>(i)];
            for (int k = 0; k < L; ++k) {
                const double fr = std::clamp(i + (k - L / 2) / static_cast<double>(A.hopSize), 0.0, F - 1.0);
                const int a = static_cast<int>(fr), b = std::min(a + 1, F - 1);
                glide[static_cast<size_t>(k)] = track[static_cast<size_t>(a)] + (fr - a) * (track[static_cast<size_t>(b)] - track[static_cast<size_t>(a)]) - centre;
            }
            const double d = search(centre, centsToHz(mainC[static_cast<size_t>(i)]), energy, 6.0, 2.0, 6000.0, &glide);
            refined[static_cast<size_t>(i)] = std::isnan(d) ? centre : centre + d;
        }
        interpolateOdd(refined);
        // The search confirms the second note: where it is found on most frames the detector saw
        // it on, the detector's own measurement stays on the others (weak, or masked over this
        // short window); where it is rarely found, this was not a double stop.
        int detected = 0, confirmed = 0;
        for (int i = 0; i < F; ++i) {
            if (std::isnan(A.secondCents[static_cast<size_t>(f0 + i)])) continue;
            ++detected;
            if (!std::isnan(refined[static_cast<size_t>(i)])) ++confirmed;
        }
        const bool keepDetected = confirmed >= kConfirmShare * detected;
        for (int i = 0; i < F; ++i) {
            const double r = refined[static_cast<size_t>(i)];
            if (!std::isnan(r) || !keepDetected) A.secondCents[static_cast<size_t>(f0 + i)] = static_cast<float>(r);
        }

        // The main pitch the same way (the tracker's period estimate is pulled by the other
        // string's partials), on frames where it was tracked.
        std::vector<double> secondFilled = refined;
        fill(secondFilled, note.secondCents);
        std::vector<double> mainRefined(static_cast<size_t>(F), NAN);
        for (int i = 0; i < F; i += 2) {
            const size_t t = static_cast<size_t>(f0 + i);
            if (!(std::abs(A.frameCents(t) - note.centerCents) < kTolerance)) continue;
            const double energy = load(t);
            const double centre = mainC[static_cast<size_t>(i)];
            for (int k = 0; k < L; ++k) {
                const double fr = std::clamp(i + (k - L / 2) / static_cast<double>(A.hopSize), 0.0, F - 1.0);
                const int a = static_cast<int>(fr), b = std::min(a + 1, F - 1);
                glide[static_cast<size_t>(k)] = mainC[static_cast<size_t>(a)] + (fr - a) * (mainC[static_cast<size_t>(b)] - mainC[static_cast<size_t>(a)]) - centre;
            }
            const double d = search(centre, centsToHz(secondFilled[static_cast<size_t>(i)]), energy, 6.0, 2.0, 6000.0, &glide);
            if (!std::isnan(d)) mainRefined[static_cast<size_t>(i)] = centre + d;
        }
        interpolateOdd(mainRefined);
        for (int i = 0; i < F; ++i) {
            const double m = mainRefined[static_cast<size_t>(i)];
            auto& fr = A.frames[static_cast<size_t>(f0 + i)];
            if (!std::isnan(m) && fr.f0Hz > 0.0f && std::abs(A.frameCents(static_cast<size_t>(f0 + i)) - note.centerCents) < kTolerance)
                fr.f0Hz = static_cast<float>(centsToHz(m));
        }
        computeNoteStats(A, S, note);
    }
}

}  // namespace pitchcore::detail

