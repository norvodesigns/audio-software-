#include "Segmenter.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace pitchcore::detail {

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Extremum {
    int frame;
    double value;
    bool isMax;
};

bool isNaN(double v) { return std::isnan(v); }

int framesFor(const Analysis& a, double seconds) {
    return std::max(1, static_cast<int>(std::lround(seconds * a.sampleRate / a.hopSize)));
}

// Alternating extrema with hysteresis `h` over v[a, b).
std::vector<Extremum> findExtrema(const std::vector<double>& v, int a, int b, double h) {
    std::vector<Extremum> out;
    if (b - a < 3) return out;
    int mode = 0;  // 0 unknown, +1 looking for a maximum, -1 looking for a minimum
    double hi = v[static_cast<size_t>(a)], lo = hi;
    int hiI = a, loI = a;
    for (int i = a + 1; i < b; ++i) {
        const double x = v[static_cast<size_t>(i)];
        if (x > hi) { hi = x; hiI = i; }
        if (x < lo) { lo = x; loI = i; }
        if (mode >= 0 && x < hi - h) {
            if (hiI > a) out.push_back({hiI, hi, true});
            mode = -1;
            lo = x;
            loI = i;
        } else if (mode <= 0 && x > lo + h) {
            if (loI > a) out.push_back({loI, lo, false});
            mode = +1;
            hi = x;
            hiI = i;
        }
    }
    return out;
}

double median(std::vector<double> v) {
    if (v.empty()) return 0.0;
    const size_t m = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + static_cast<long>(m), v.end());
    return v[m];
}

// Vibrato-free centre curve for a voiced run [a, b) of pitch p (no NaN inside the run).
void centreCurve(const Analysis& A, const AnalysisSettings& S, const std::vector<double>& p, int a, int b,
                 std::vector<double>& c) {
    const double hopSec = A.hopSize / A.sampleRate;
    // Light smoothing for extremum picking.
    std::vector<double> ps(p.size(), 0.0);
    for (int i = a; i < b; ++i) {
        double sum = 0.0;
        int n = 0;
        for (int k = std::max(a, i - 1); k <= std::min(b - 1, i + 1); ++k) { sum += p[static_cast<size_t>(k)]; ++n; }
        ps[static_cast<size_t>(i)] = sum / n;
    }
    // Default: 5-frame moving average (keeps note changes and trills sharp).
    for (int i = a; i < b; ++i) {
        double sum = 0.0;
        int n = 0;
        for (int k = std::max(a, i - 2); k <= std::min(b - 1, i + 2); ++k) { sum += p[static_cast<size_t>(k)]; ++n; }
        c[static_cast<size_t>(i)] = sum / n;
    }

    const auto ext = findExtrema(ps, a, b, 3.0);
    if (ext.size() < 4) return;
    // A trill alternates between two held pitches with quick finger changes; vibrato is a smooth,
    // roughly sinusoidal oscillation. Compare the steepest slope of each half cycle with that of a
    // sinusoid of the same extent and duration (pi/2 * extent / duration).
    auto isTrill = [&](const std::vector<double>& sm, const std::vector<Extremum>& ex, size_t from, size_t to) {
        std::vector<double> ratios;
        for (size_t j = from; j < to; ++j) {
            const int f0 = ex[j].frame, f1 = ex[j + 1].frame;
            const double extent = std::abs(ex[j + 1].value - ex[j].value);
            if (f1 - f0 < 2 || extent < 1.0) continue;
            double steepest = 0.0;
            for (int f = f0 + 1; f < f1; ++f)
                steepest = std::max(steepest, 0.5 * std::abs(sm[static_cast<size_t>(f + 1)] - sm[static_cast<size_t>(f - 1)]));
            ratios.push_back(steepest * (f1 - f0) / extent);
        }
        if (ratios.size() < 3) return false;
        std::nth_element(ratios.begin(), ratios.begin() + static_cast<long>(ratios.size() / 2), ratios.end());
        return ratios[ratios.size() / 2] > 2.2;  // sinusoid: 1.57
    };
    const double minHalf = 0.5 / S.maxVibratoRateHz, maxHalf = 0.5 / S.minVibratoRateHz;
    auto validPair = [&](size_t k) {
        const double dt = (ext[k + 1].frame - ext[k].frame) * hopSec;
        const double dv = std::abs(ext[k + 1].value - ext[k].value);
        return dt >= minHalf && dt <= maxHalf && dv <= S.maxVibratoExtentCents;
    };
    // Consecutive vibrato half-cycles oscillate around the same centre; a note change moves the
    // midpoint of the half-cycle by about half the interval, which ends the chain.
    auto continues = [&](size_t k) {
        const double m0 = 0.5 * (ext[k - 1].value + ext[k].value);
        const double m1 = 0.5 * (ext[k].value + ext[k + 1].value);
        return std::abs(m1 - m0) <= 25.0;
    };
    size_t k = 0;
    int lastChainEnd = a - 1;
    while (k + 1 < ext.size()) {
        if (!validPair(k)) { ++k; continue; }
        size_t e = k;  // chain covers extrema k .. e+1
        while (e + 1 < ext.size() && validPair(e) && (e == k || continues(e))) ++e;
        // extrema k .. e are connected by valid half cycles (e - k half cycles)
        if (e - k >= 3 && isTrill(ps, ext, k, e)) {
            k = e;  // a trill: keep its notes (the 5-frame average stays sharp)
            continue;
        }
        if (e - k >= 3) {
            std::vector<std::pair<int, double>> pts;
            for (size_t j = k + 1; j + 1 <= e; ++j) {
                const int f0 = ext[j - 1].frame, f1 = ext[j + 1].frame;
                double sum = 0.0;
                for (int f = f0; f < f1; ++f) sum += p[static_cast<size_t>(f)];
                pts.emplace_back(ext[j].frame, sum / std::max(1, f1 - f0));
            }
            int from = ext[k].frame, to = ext[e].frame;
            // Extend the centre over the rest of the vibrato (before the first and after the last
            // extremum) for as long as the pitch keeps oscillating around the same centre.
            double maxDev = 0.0;
            for (size_t j = k; j <= e; ++j) {
                const double ref = ext[j].frame <= pts.front().first ? pts.front().second
                                  : ext[j].frame >= pts.back().first ? pts.back().second : ext[j].value;
                maxDev = std::max(maxDev, std::abs(ext[j].value - ref));
            }
            while (from - 1 >= a && from - 1 > lastChainEnd &&
                   std::abs(ps[static_cast<size_t>(from - 1)] - pts.front().second) <= maxDev + 6.0)
                --from;
            while (to + 1 < b && std::abs(ps[static_cast<size_t>(to + 1)] - pts.back().second) <= maxDev + 6.0) ++to;
            lastChainEnd = to;
            size_t seg = 0;
            for (int f = from; f <= to; ++f) {
                double val;
                if (f <= pts.front().first) {
                    val = pts.front().second;
                } else if (f >= pts.back().first) {
                    val = pts.back().second;
                } else {
                    while (seg + 1 < pts.size() && pts[seg + 1].first < f) ++seg;
                    const auto& p0 = pts[seg];
                    const auto& p1 = pts[seg + 1];
                    const double t = static_cast<double>(f - p0.first) / (p1.first - p0.first);
                    val = p0.second + t * (p1.second - p0.second);
                }
                c[static_cast<size_t>(f)] = val;
            }
        }
        k = (e > k) ? e : k + 1;
    }
}

// Vibrato also swings the level through the body resonances, often by several dB, and the swing
// can be steep. Such a dip comes back every vibrato cycle: true when the vibrato excursion
// (pitch minus its vibrato-free centre) around frame i is clear and an equally deep dip lies one
// vibrato period before or after i.
bool vibratoDipRecurs(const Analysis& A, const std::vector<double>& p, const std::vector<double>& c, int s0, int s1,
                      int i, int w, int lastSplit, double tolDb) {
    const int lo = std::max(s0, i - 2 * w), hi = std::min(s1 - 1, i + 2 * w);
    // Vibrato period from the autocorrelation of the excursion; it must be clearly periodic.
    std::vector<double> v;
    v.reserve(static_cast<size_t>(hi - lo + 1));
    double vv = 0.0;
    for (int k = lo; k <= hi; ++k) {
        const double e = p[static_cast<size_t>(k)] - c[static_cast<size_t>(k)];
        v.push_back(isNaN(e) ? 0.0 : e);
        vv += v.back() * v.back();
    }
    const int len = static_cast<int>(v.size());
    if (len < 8 || std::sqrt(vv / len) < 5.0) return false;
    const double fps = A.sampleRate / A.hopSize;
    const int minLag = std::max(2, static_cast<int>(fps / 8.5)), maxLag = std::min(len / 2, static_cast<int>(fps / 4.5));
    double best = 0.0;
    int bestLag = 0;
    for (int L = minLag; L <= maxLag; ++L) {
        double xy = 0.0, xx = 0.0, yy = 0.0;
        for (int k = 0; k + L < len; ++k) {
            xy += v[static_cast<size_t>(k)] * v[static_cast<size_t>(k + L)];
            xx += v[static_cast<size_t>(k)] * v[static_cast<size_t>(k)];
            yy += v[static_cast<size_t>(k + L)] * v[static_cast<size_t>(k + L)];
        }
        const double r = xx > 0.0 && yy > 0.0 ? xy / std::sqrt(xx * yy) : 0.0;
        if (r > best) {
            best = r;
            bestLag = L;
        }
    }
    // A clear peak strictly inside the vibrato range (4.5 to 8.5 Hz).
    if (best < 0.6 || bestLag <= minLag || bestLag >= maxLag) return false;
    const float ri = A.frames[static_cast<size_t>(i)].rmsDb;
    const int P = bestLag, slack = std::max(1, P / 5);
    for (int side = -1; side <= 1; side += 2) {
        const int centre = i + side * P;
        float m = 1e9f;
        // (The previous re-articulation is a note boundary, not a vibrato dip.)
        for (int k = centre - slack; k <= centre + slack; ++k)
            if (k >= s0 && k < s1 && std::abs(k - lastSplit) > slack) m = std::min(m, A.frames[static_cast<size_t>(k)].rmsDb);
        if (m <= ri + tolDb) return true;
    }
    return false;
}

}  // namespace

void framesOf(const Analysis& A, SampleIndex start, SampleIndex end, int& first, int& last) {
    const SampleIndex half = A.hopSize / 2;
    const int T = static_cast<int>(A.frames.size());
    first = static_cast<int>(std::clamp<SampleIndex>((start + half) / A.hopSize, 0, T));
    last = static_cast<int>(std::clamp<SampleIndex>((end + half) / A.hopSize, 0, T));
    if (end >= A.numSamples) last = T;
}

PitchMeasurement measureFrames(const Analysis& A, int a, int b, int head, int tail, double minRate, double maxRate) {
    PitchMeasurement m;
    const int T = static_cast<int>(A.frames.size());
    a = std::clamp(a, 0, T);
    b = std::clamp(b, a, T);
    const int from = std::min(b, a + std::max(0, head)), to = std::max(from, b - std::max(0, tail));
    const double hopSec = A.hopSize / A.sampleRate;
    if (to <= from) return m;

    std::vector<double> c, raw;
    std::vector<int> idx;
    double conf = 0.0;
    for (int f = from; f < to; ++f) {
        const auto& fr = A.frames[static_cast<size_t>(f)];
        if (fr.voiced()) conf += fr.voicedProb * std::clamp(1.0 - fr.aperiodicity, 0.0, 1.0) * 0.5 + 0.5 * fr.voicedProb;
        const double cc = f < static_cast<int>(A.centerCents.size()) ? A.centerCents[static_cast<size_t>(f)] : NAN;
        if (isNaN(cc)) continue;
        const double pc = A.frameCents(static_cast<size_t>(f));
        c.push_back(cc);
        raw.push_back(isNaN(pc) ? cc : pc);
        idx.push_back(f);
    }
    m.confidence = conf / (to - from);
    m.voicedSeconds = static_cast<double>(c.size()) * hopSec;
    m.valid = c.size() >= 4 && 4 * c.size() >= static_cast<size_t>(to - from);
    if (c.empty()) return m;

    // Perceived centre: confidence-weighted mean of the vibrato-free curve, outliers (transitions,
    // scoops) excluded around the median.
    const double med = median(c);
    float peak = -200.0f;
    for (int f : idx) peak = std::max(peak, A.frames[static_cast<size_t>(f)].rmsDb);
    double sum = 0.0, wsum = 0.0;
    for (size_t i = 0; i < c.size(); ++i) {
        const double dev = std::abs(c[i] - med);
        if (dev > 35.0) continue;
        const auto& fr = A.frames[static_cast<size_t>(idx[i])];
        const double vp = fr.voicedProb;
        // Quiet release / ring-out frames say little about the note the listener heard.
        const double level = std::clamp((fr.rmsDb - (peak - 30.0)) / 10.0, 0.05, 1.0);
        const double w = (0.05 + vp * vp) * level * std::clamp((35.0 - dev) / 15.0, 0.0, 1.0);
        sum += w * c[i];
        wsum += w;
    }
    m.perceivedCents = wsum > 0.0 ? sum / wsum : med;

    // Drift: least-squares slope of the vibrato-free curve over the stable part.
    {
        double sx = 0, sy = 0, sxx = 0, sxy = 0;
        int n = 0;
        for (size_t i = 0; i < c.size(); ++i) {
            if (std::abs(c[i] - med) > 35.0) continue;
            const double x = idx[i];
            sx += x; sy += c[i]; sxx += x * x; sxy += x * c[i];
            ++n;
        }
        if (n >= 3) {
            const double den = n * sxx - sx * sx;
            if (den > 0) m.driftCents = (n * sxy - sx * sy) / den * (idx.back() - idx.front());
        }
    }

    // Vibrato from the residual raw - centre: depth from its RMS, rate from its autocorrelation.
    {
        const size_t n = c.size();
        std::vector<double> r(n);
        double ss = 0.0;
        for (size_t i = 0; i < n; ++i) {
            r[i] = raw[i] - c[i];
            ss += r[i] * r[i];
        }
        const double depth = std::sqrt(2.0 * ss / static_cast<double>(n));
        const int lagMin = std::max(2, static_cast<int>(std::floor(1.0 / (maxRate * hopSec))));
        // Need about one and a half cycles of the slowest rate searched.
        const int lagMax = std::min(static_cast<int>(std::ceil(1.0 / (minRate * hopSec))), static_cast<int>(2 * n / 3));
        if (depth >= 4.0 && lagMax > lagMin + 1) {
            std::vector<double> ac(static_cast<size_t>(lagMax + 2), 0.0);
            for (int lag = 0; lag <= lagMax + 1; ++lag) {
                double acc = 0.0;
                for (size_t i = 0; i + static_cast<size_t>(lag) < n; ++i) acc += r[i] * r[i + static_cast<size_t>(lag)];
                ac[static_cast<size_t>(lag)] = acc / static_cast<double>(n - static_cast<size_t>(lag));
            }
            int best = -1;
            for (int lag = lagMin; lag <= lagMax; ++lag) {
                const double v = ac[static_cast<size_t>(lag)];
                if (v > ac[static_cast<size_t>(lag - 1)] && v >= ac[static_cast<size_t>(lag + 1)] && v > 0.3 * ac[0]) {
                    best = lag;
                    break;
                }
            }
            if (best > 0) {
                const double y0 = ac[static_cast<size_t>(best - 1)], y1 = ac[static_cast<size_t>(best)], y2 = ac[static_cast<size_t>(best + 1)];
                const double den = y0 - 2.0 * y1 + y2;
                const double off = den < 0.0 ? 0.5 * (y0 - y2) / den : 0.0;
                m.vibratoRateHz = 1.0 / ((best + off) * hopSec);
                m.vibratoDepthCents = depth;
            }
        }
    }
    return m;
}

void computeNoteStats(const Analysis& A, const AnalysisSettings& S, Note& note) {
    int a, b;
    framesOf(A, note.start, note.end, a, b);
    note.centerCents = 0.0;
    note.vibratoRateHz = note.vibratoDepthCents = note.driftCents = 0.0;
    note.confidence = 0.0f;
    if (b <= a) return;
    const int T = static_cast<int>(A.frames.size());
    // Leave out legato transitions, where the previous note and its reverb still sound.
    const int guard = framesFor(A, 0.03);
    const bool legatoIn = a > 0 && A.frames[static_cast<size_t>(a - 1)].voiced();
    const bool legatoOut = b < T && A.frames[static_cast<size_t>(b)].voiced();
    const int head = legatoIn && (b - a) > 4 * guard ? guard : 0;
    const int tail = legatoOut && (b - a) > 4 * guard ? guard : 0;
    const auto m = measureFrames(A, a, b, head, tail, S.minVibratoRateHz, S.maxVibratoRateHz);

    double conf = 0.0, aper = 0.0;
    for (int f = a; f < b; ++f) {
        conf += A.frames[static_cast<size_t>(f)].voicedProb;
        aper += A.frames[static_cast<size_t>(f)].aperiodicity;
    }
    note.confidence = static_cast<float>(conf / (b - a));
    aper /= (b - a);
    if (m.voicedSeconds <= 0.0) return;
    note.centerCents = m.perceivedCents;
    note.vibratoRateHz = m.vibratoRateHz;
    note.vibratoDepthCents = m.vibratoDepthCents;
    note.driftCents = m.driftCents;
    note.correctable = note.confidence >= S.minCorrectableConfidence && aper < 0.4;

    // Double stop: most of the note's inner frames show the same second pitch.
    note.secondCents = std::numeric_limits<double>::quiet_NaN();
    if (A.secondCents.size() == A.frames.size()) {
        const int edge = (b - a) > 4 * framesFor(A, 0.04) ? framesFor(A, 0.04) : 0;
        std::vector<double> second;
        int voiced = 0;
        for (int f = a + edge; f < b - edge; ++f) {
            if (!A.frames[static_cast<size_t>(f)].voiced()) continue;
            ++voiced;
            const float c2 = A.secondCents[static_cast<size_t>(f)];
            if (!std::isnan(c2)) second.push_back(c2);
        }
        if (voiced >= 4 && second.size() * 2 >= static_cast<size_t>(voiced)) {
            const double med = median(second);
            size_t agree = 0;
            for (double c2 : second)
                if (std::abs(c2 - med) <= 70.0) ++agree;
            if (agree * 5 >= second.size() * 3) {
                note.secondCents = med;
                note.correctable = false;
            }
        }
    }
}

void segmentNotes(Analysis& A, const AnalysisSettings& S) {
    const int T = static_cast<int>(A.frames.size());
    A.notes.clear();
    A.centerCents.assign(static_cast<size_t>(T), kNoPitch);
    if (T == 0) return;

    std::vector<double> p(static_cast<size_t>(T), NAN);
    for (int t = 0; t < T; ++t)
        if (A.frames[static_cast<size_t>(t)].voiced()) p[static_cast<size_t>(t)] = hzToCents(A.frames[static_cast<size_t>(t)].f0Hz);

    // Bridge short dropouts.
    const int gapMax = framesFor(A, S.maxGapFillSeconds);
    for (int t = 0; t < T;) {
        if (!isNaN(p[static_cast<size_t>(t)])) { ++t; continue; }
        int u = t;
        while (u < T && isNaN(p[static_cast<size_t>(u)])) ++u;
        if (t > 0 && u < T && u - t <= gapMax &&
            std::abs(p[static_cast<size_t>(t - 1)] - p[static_cast<size_t>(u)]) < 150.0) {
            const double p0 = p[static_cast<size_t>(t - 1)], p1 = p[static_cast<size_t>(u)];
            for (int k = t; k < u; ++k) p[static_cast<size_t>(k)] = p0 + (p1 - p0) * (k - t + 1) / (u - t + 1);
        }
        t = u;
    }

    const int minNote = framesFor(A, S.minNoteSeconds);
    std::vector<double> c(static_cast<size_t>(T), NAN);

    struct Seg {
        int start, end;
    };
    std::vector<Seg> segments;

    for (int t = 0; t < T;) {
        if (isNaN(p[static_cast<size_t>(t)])) { ++t; continue; }
        int a = t;
        int b = t;
        while (b < T && !isNaN(p[static_cast<size_t>(b)])) ++b;
        t = b;
        if (b - a < minNote) continue;

        centreCurve(A, S, p, a, b, c);

        // Pitch-change boundaries on the vibrato-free curve: a new note starts when the curve leaves
        // the current note's own centre by more than half a semitone plus hysteresis and settles
        // there for at least a minimum note length. Judging against the note's own centre (not an
        // equal-tempered grid) keeps out-of-tune notes and any reference pitch (A=415, 430, 442)
        // segmenting the same way, and intonation adjustments within a note never split it.
        std::vector<int> bounds;
        {
            const double leave = 50.0 + S.noteHysteresisCents;
            const int refWindow = framesFor(A, 0.2);
            float runPeak = -200.0f;
            for (int i = a; i < b; ++i) runPeak = std::max(runPeak, A.frames[static_cast<size_t>(i)].rmsDb);
            // refStart: where the current pitch began. It differs from segStart when the segment
            // opened with a head too short to be a note (a scoop, or a few octave-error frames).
            int segStart = a, refStart = a, pendingStart = -1;
            double pendingLevel = 0.0;
            // Median of the recent centre: the first frames of a next note (a slow legato change)
            // must not pull the reference towards it before the change is recognised.
            std::vector<double> window;
            auto reference = [&](int upTo) {
                const int from = std::max(refStart, upTo - refWindow);
                if (upTo <= from) return c[static_cast<size_t>(refStart)];
                window.assign(c.begin() + from, c.begin() + upTo);
                const auto m = window.begin() + static_cast<long>(window.size() / 2);
                std::nth_element(window.begin(), m, window.end());
                return *m;
            };
            for (int i = a + 1; i < b; ++i) {
                const double ci = c[static_cast<size_t>(i)];
                // Ring-out and reverb tails far below the phrase level never start a new note.
                if (A.frames[static_cast<size_t>(i)].rmsDb < runPeak - 30.0f) {
                    pendingStart = -1;
                    continue;
                }
                const double ref = reference(pendingStart >= 0 ? pendingStart : i);
                if (std::abs(ci - ref) < leave - (pendingStart >= 0 ? 15.0 : 0.0)) {
                    pendingStart = -1;
                    continue;
                }
                if (pendingStart < 0 || std::abs(ci - pendingLevel) > 50.0) {
                    pendingStart = i;  // (re)start: the pitch is still moving (glide) or just arrived
                    pendingLevel = ci;
                    continue;
                }
                pendingLevel += (ci - pendingLevel) / std::max(1, i - pendingStart + 1);
                if (i - pendingStart + 1 >= minNote) {
                    const double mid = 0.5 * (ref + pendingLevel);
                    const bool up = pendingLevel > ref;
                    int j = pendingStart;
                    while (j - 1 > segStart && (up ? c[static_cast<size_t>(j - 1)] >= mid : c[static_cast<size_t>(j - 1)] <= mid)) --j;
                    if (j - segStart >= minNote) {
                        bounds.push_back(j);
                        segStart = j;
                    }
                    refStart = j;
                    pendingStart = -1;
                }
            }
        }

        // Re-articulations of the same pitch: level dips (bow changes, separate strokes).
        std::vector<int> all;
        {
            std::vector<int> edges;
            edges.push_back(a);
            edges.insert(edges.end(), bounds.begin(), bounds.end());
            edges.push_back(b);
            const int w = framesFor(A, 0.12);
            const int localW = framesFor(A, 0.02);
            const int attackW = framesFor(A, 0.03);
            for (size_t e = 0; e + 1 < edges.size(); ++e) {
                const int s0 = edges[e], s1 = edges[e + 1];
                all.push_back(s0);
                int last = s0;
                for (int i = s0 + minNote; i <= s1 - minNote; ++i) {
                    const float ri = A.frames[static_cast<size_t>(i)].rmsDb;
                    bool isMin = true;
                    for (int k = std::max(s0, i - localW); k <= std::min(s1 - 1, i + localW) && isMin; ++k)
                        if (A.frames[static_cast<size_t>(k)].rmsDb < ri) isMin = false;
                    if (!isMin) continue;
                    float before = ri, after = ri;
                    for (int k = std::max(s0, i - w); k < i; ++k) before = std::max(before, A.frames[static_cast<size_t>(k)].rmsDb);
                    for (int k = i + 1; k <= std::min(s1 - 1, i + w); ++k) after = std::max(after, A.frames[static_cast<size_t>(k)].rmsDb);
                    // Vibrato modulates the level through the body resonances, so a dip alone is not
                    // enough: a bow change or new stroke also disturbs periodicity at the dip.
                    float vpAround = 0.0f, apAround = 1.0f;
                    for (int k = std::max(s0, i - w); k <= std::min(s1 - 1, i + w); ++k) {
                        vpAround = std::max(vpAround, A.frames[static_cast<size_t>(k)].voicedProb);
                        apAround = std::min(apAround, A.frames[static_cast<size_t>(k)].aperiodicity);
                    }
                    // A new stroke also attacks quickly: the level climbs back within ~30 ms, where a
                    // vibrato-driven level swing takes a good part of a vibrato cycle (measured on
                    // Telmanyi and Garner recordings against score-aligned repeated notes).
                    float rise = ri;
                    for (int k = i + 1; k <= std::min(s1 - 1, i + attackW); ++k) rise = std::max(rise, A.frames[static_cast<size_t>(k)].rmsDb);
                    rise -= ri;
                    const auto& fi = A.frames[static_cast<size_t>(i)];
                    const float depth = std::min(before - ri, after - ri);
                    // A quick rise alone is weaker evidence: a steep vibrato level swing looks alike.
                    const bool disturbed = fi.voicedProb < 0.5f * vpAround || fi.aperiodicity > apAround + 0.12f ||
                                           depth >= 2.0 * S.rearticulationDipDb;
                    const bool attack = rise >= S.rearticulationDipDb;
                    if (depth >= S.rearticulationDipDb && i - last >= minNote &&
                        (disturbed || (attack && !vibratoDipRecurs(A, p, c, s0, s1, i, w, last, 0.5 * S.rearticulationDipDb)))) {
                        all.push_back(i);
                        last = i;
                        i += minNote - 1;
                    }
                }
            }
            all.push_back(b);
        }
        for (size_t e = 0; e + 1 < all.size(); ++e) segments.push_back({all[e], all[e + 1]});
    }

    for (int t = 0; t < T; ++t) A.centerCents[static_cast<size_t>(t)] = static_cast<float>(c[static_cast<size_t>(t)]);

    const SampleIndex half = A.hopSize / 2;
    for (const auto& s : segments) {
        Note n;
        n.start = std::max<SampleIndex>(0, static_cast<SampleIndex>(s.start) * A.hopSize - half);
        n.end = std::min<SampleIndex>(A.numSamples, static_cast<SampleIndex>(s.end) * A.hopSize - half);
        if (s.end >= T) n.end = A.numSamples;
        if (n.end <= n.start) continue;
        A.notes.push_back(n);
    }
    for (auto& n : A.notes) computeNoteStats(A, S, n);
}

}  // namespace pitchcore::detail
