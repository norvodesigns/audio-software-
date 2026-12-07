#include "pitchcore/Correction.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "Segmenter.h"

namespace pitchcore {

namespace {

constexpr double kPi = 3.14159265358979323846;

double smoothStep(double x) {
    x = std::clamp(x, 0.0, 1.0);
    return 0.5 - 0.5 * std::cos(kPi * x);
}

int framesForMs(const Analysis& a, double ms) {
    return std::max(0, static_cast<int>(std::lround(ms * 0.001 * a.sampleRate / a.hopSize)));
}

struct NoteSpan {
    int first, last;  // frames [first, last)
    double centre;    // note centre (cents)
};

constexpr double kFollowMinInterval = 25.0;  // cents: smaller steps (repeated notes) cross-fade in time
constexpr double kFollowDeadZone = 0.15;     // fraction of the interval at each end treated as "still on the note"
constexpr double kLegatoMaxGapMs = 60.0;
constexpr double kRepeatHalfFadeMs = 10.0;

// Weight (0 = left note, 1 = right note) of every frame in [from, to) between two connected notes.
// For a real interval it follows the played transition on the vibrato-free centre curve: the
// correction changes exactly while the pitch itself moves from one note to the next (finger
// change, slide, shift), so an edit never leaks into the stable part of a neighbour and never
// adds a scoop where the player held the pitch. Repeated notes (no interval) cross-fade over a
// short time centred on the re-articulation.
std::vector<double> joinWeights(const Analysis& A, const NoteSpan& l, const NoteSpan& r, int from, int to, int halfCrossfade) {
    const int n = std::max(0, to - from);
    std::vector<double> w(static_cast<size_t>(n), 0.0);
    if (n == 0) return w;
    const double interval = r.centre - l.centre;
    if (!(std::abs(interval) >= kFollowMinInterval)) {
        const double mid = 0.5 * (l.last + r.first) - 0.5;
        for (int i = 0; i < n; ++i) {
            const double x = (from + i - (mid - halfCrossfade)) / (2.0 * halfCrossfade);
            w[static_cast<size_t>(i)] = smoothStep(x);
        }
        return w;
    }
    std::vector<double> p(static_cast<size_t>(n), std::numeric_limits<double>::quiet_NaN());
    for (int i = 0; i < n; ++i) {
        const size_t f = static_cast<size_t>(from + i);
        if (f >= A.centerCents.size()) continue;
        const double c = A.centerCents[f];
        if (std::isnan(c)) continue;
        const double prog = (c - l.centre) / interval;
        p[static_cast<size_t>(i)] = std::clamp((prog - kFollowDeadZone) / (1.0 - 2.0 * kFollowDeadZone), 0.0, 1.0);
    }
    // Unvoiced frames (a gap, a noisy bow change): interpolate in time; before the first known
    // value the left note holds, after the last one the right note holds.
    int prev = -1;
    for (int i = 0; i <= n; ++i) {
        if (i < n && std::isnan(p[static_cast<size_t>(i)])) continue;
        const double a = prev >= 0 ? p[static_cast<size_t>(prev)] : 0.0;
        const double b = i < n ? p[static_cast<size_t>(i)] : 1.0;
        for (int k = prev + 1; k < i; ++k) p[static_cast<size_t>(k)] = a + (b - a) * (k - prev) / static_cast<double>(i - prev);
        prev = i;
    }
    // Monotone: average of the running maximum from the left and the running minimum from the right.
    std::vector<double> up(static_cast<size_t>(n)), down(static_cast<size_t>(n));
    double m = 0.0;
    for (int i = 0; i < n; ++i) up[static_cast<size_t>(i)] = m = std::max(m, p[static_cast<size_t>(i)]);
    m = 1.0;
    for (int i = n - 1; i >= 0; --i) down[static_cast<size_t>(i)] = m = std::min(m, p[static_cast<size_t>(i)]);
    for (int i = 0; i < n; ++i) w[static_cast<size_t>(i)] = smoothStep(0.5 * (up[static_cast<size_t>(i)] + down[static_cast<size_t>(i)]));
    return w;
}

// Fill a per-frame parameter track: constant per note, following the played transition across
// legato boundaries and fading through rests. `neutral` is the value used where no note is active.
std::vector<double> buildTrack(const Analysis& A, const CorrectionSettings& S, const std::vector<NoteSpan>& spans,
                               const std::vector<double>& values, double neutral) {
    const int T = static_cast<int>(A.frames.size());
    std::vector<double> track(static_cast<size_t>(T), neutral);
    if (spans.empty()) return track;

    for (size_t i = 0; i < spans.size(); ++i)
        for (int f = spans[i].first; f < spans[i].last; ++f) track[static_cast<size_t>(f)] = values[i];

    const int hold = framesForMs(A, S.releaseHoldMs);
    const int rel = std::max(1, framesForMs(A, S.releaseRampMs));
    const int att = std::max(1, framesForMs(A, S.attackRampMs));
    const int legatoGap = std::max(framesForMs(A, S.transitionMs), framesForMs(A, kLegatoMaxGapMs));
    // Same-pitch re-articulations cross-fade inside the bow change itself, where the level is lowest.
    const int halfCrossfade = std::max(1, framesForMs(A, std::min(0.5 * S.transitionMs, kRepeatHalfFadeMs)));

    // Leading rest: fade in before the first note.
    {
        const int g1 = spans.front().first;
        for (int f = std::max(0, g1 - att); f < g1; ++f)
            track[static_cast<size_t>(f)] = neutral + (values.front() - neutral) * smoothStep((f - (g1 - att) + 1.0) / (att + 1.0));
    }
    for (size_t i = 0; i < spans.size(); ++i) {
        const int g0 = spans[i].last;
        const int g1 = i + 1 < spans.size() ? spans[i + 1].first : T;
        const double L = values[i];
        const bool hasRight = i + 1 < spans.size();
        const double R = hasRight ? values[i + 1] : neutral;
        const int len = g1 - g0;
        if (hasRight && len <= legatoGap) {
            // Connected notes: from the middle of this note to the middle of the next.
            const int from = (spans[i].first + spans[i].last) / 2;
            const int to = std::min(T, (spans[i + 1].first + spans[i + 1].last) / 2);
            if (L == R) {
                for (int f = from; f < to; ++f) track[static_cast<size_t>(f)] = L;
                continue;
            }
            const auto w = joinWeights(A, spans[i], spans[i + 1], from, to, halfCrossfade);
            for (int f = from; f < to; ++f) track[static_cast<size_t>(f)] = L + (R - L) * w[static_cast<size_t>(f - from)];
        } else if (hasRight && len <= hold + rel + att) {
            for (int f = g0; f < g1; ++f)
                track[static_cast<size_t>(f)] = L + (R - L) * smoothStep((f - g0 + 1.0) / (len + 1.0));
        } else {
            for (int f = g0; f < g1; ++f) {
                const int d = f - g0;
                double v;
                if (d < hold) v = L;
                else if (d < hold + rel) v = L + (neutral - L) * smoothStep((d - hold + 1.0) / (rel + 1.0));
                else v = neutral;
                if (hasRight && f >= g1 - att) v = neutral + (R - neutral) * smoothStep((f - (g1 - att) + 1.0) / (att + 1.0));
                track[static_cast<size_t>(f)] = v;
            }
        }
    }
    return track;
}

// Pure (beatless) interval nearest to `interval` cents, within 30 c, from the intervals strings tune
// double stops to; NaN when there is none (seconds, sevenths, tritone).
double pureInterval(double interval) {
    static const double kPure[] = {0.0, 315.64, 386.31, 498.04, 701.96, 813.69, 884.36};
    const double sign = interval < 0.0 ? -1.0 : 1.0;
    const double a = std::abs(interval);
    const double octaves = std::floor((a + 50.0) / 1200.0);
    double best = std::numeric_limits<double>::quiet_NaN(), bestD = 30.0;
    for (double o = std::max(0.0, octaves - 1.0); o <= octaves; o += 1.0)
        for (double p : kPure) {
            const double c = 1200.0 * o + p;
            if (std::abs(a - c) <= bestD) {
                bestD = std::abs(a - c);
                best = c;
            }
        }
    return sign * best;
}

constexpr double kDoubleStopRampMs = 30.0;

}  // namespace

const NoteEdit* PitchEdit::findEdit(const Note& note) const {
    const NoteEdit* best = nullptr;
    SampleIndex bestOverlap = 0;
    for (const auto& e : noteEdits) {
        const SampleIndex ov = std::min(e.end, note.end) - std::max(e.start, note.start);
        if (ov > bestOverlap) {
            bestOverlap = ov;
            best = &e;
        }
    }
    if (best && 2 * bestOverlap >= note.length()) return best;
    return nullptr;
}

bool CorrectionCurve::isIdentity() const {
    for (const auto* v : {&shiftCents, &formantCents, &doubleStopMainCents, &doubleStopSecondCents})
        for (float s : *v)
            if (s != 0.0f) return false;
    return true;
}

CorrectionCurve buildCorrectionCurve(const Analysis& A, const PitchEdit& E) {
    return buildCorrectionCurve(A, E, detectedNoteTargets(A, E.settings.tuning, E.settings.targets));
}

CorrectionCurve buildCorrectionCurve(const Analysis& A, const PitchEdit& E, const DetectedTargets& targets) {
    const int T = static_cast<int>(A.frames.size());
    CorrectionCurve curve;
    curve.shiftCents.assign(static_cast<size_t>(T), 0.0f);
    curve.formantCents.assign(static_cast<size_t>(T), 0.0f);
    curve.notes.resize(A.notes.size());
    const auto& S = E.settings;

    std::vector<NoteSpan> spans;
    std::vector<double> base, vib, drift, formant;
    std::vector<int> owner(static_cast<size_t>(T), -1);
    struct MovedDoubleStop {
        int first, last;
        double mainShift, secondShift;
    };
    std::vector<MovedDoubleStop> doubleStops;

    curve.keys = targets.keys;
    curve.keysEstimated = targets.keysEstimated;

    for (size_t i = 0; i < A.notes.size(); ++i) {
        const Note& n = A.notes[i];
        ResolvedNote& r = curve.notes[i];
        r.noteIndex = static_cast<int>(i);
        const NoteEdit* e = E.findEdit(n);
        const bool explicitTarget = e && e->targetCents.has_value();
        static const DetectedTarget kNone{};
        const DetectedTarget& auto_ = i < targets.notes.size() ? targets.notes[i] : kNone;
        r.spelling = auto_.spelling;
        r.scaleDegree = auto_.scaleDegree;
        r.keyIndex = auto_.keyIndex;
        r.explicitTarget = explicitTarget;
        if (explicitTarget) {
            r.targetCents = *e->targetCents;
            r.targetMidi = static_cast<int>(std::lround(r.targetCents / 100.0));
            if (r.targetMidi != auto_.midi) {
                r.spelling = Spelling{};
                r.scaleDegree = 0;
            }
        } else {
            r.targetCents = auto_.cents;
            r.targetMidi = auto_.midi;
            r.referenceCents = auto_.referenceCents;
            r.targetReasons = auto_.reasons;
        }
        r.amount = std::clamp(e && e->amount ? *e->amount : S.amount, 0.0, 1.0);
        r.vibratoScale = std::clamp(e && e->vibratoScale ? *e->vibratoScale : S.vibratoScale, 0.0, 2.0);
        r.driftCorrection = std::clamp(e && e->driftCorrection ? *e->driftCorrection : S.driftCorrection, 0.0, 1.0);
        r.formantShiftCents = std::clamp(e && e->formantShiftCents ? *e->formantShiftCents : S.formantShiftCents, -1200.0, 1200.0);

        // Double stops move note by note (sinusoidal re-synthesis at render), never through the
        // pitch-synchronous path, which would chop the other string.
        const bool explicitSecond = e && e->secondTargetCents.has_value();
        if (n.isDoubleStop() && E.enabled && !(e && e->bypass) && (explicitTarget || explicitSecond || S.correctDoubleStops)) {
            const double dist = r.targetCents - n.centerCents;
            double mainShift = 0.0;
            if (explicitTarget) mainShift = r.amount * dist;
            else if (S.correctDoubleStops && std::abs(dist) > S.toleranceCents) mainShift = r.amount * dist;
            double secondTarget = n.secondCents;
            if (explicitSecond) {
                secondTarget = *e->secondTargetCents;
            } else if (S.correctDoubleStops) {
                const double pure = pureInterval(n.secondCents - n.centerCents);
                secondTarget = std::isnan(pure) ? n.secondCents + dist : r.targetCents + pure;
            }
            const double secondDist = secondTarget - n.secondCents;
            const double secondShift = (!explicitSecond && std::abs(secondDist) <= S.toleranceCents) ? 0.0 : r.amount * secondDist;
            r.doubleStop = true;
            r.vibratoScale = 1.0;
            r.driftCorrection = 0.0;
            r.formantShiftCents = 0.0;
            r.centerShiftCents = mainShift;
            r.secondTargetCents = secondTarget;
            r.secondShiftCents = secondShift;
            r.corrected = mainShift != 0.0 || secondShift != 0.0;
            int f0, f1;
            detail::framesOf(A, n.start, n.end, f0, f1);
            if (!spans.empty()) f0 = std::max(f0, spans.back().last);
            if (f1 <= f0) continue;
            spans.push_back({f0, f1, n.centerCents});
            base.push_back(0.0);
            vib.push_back(1.0);
            drift.push_back(0.0);
            formant.push_back(0.0);
            for (int f = f0; f < f1; ++f) owner[static_cast<size_t>(f)] = static_cast<int>(i);
            if (r.corrected) doubleStops.push_back({f0, std::min(f1, T), mainShift, secondShift});
            continue;
        }

        const bool skip = !E.enabled || (e && e->bypass) || (!n.correctable && !explicitTarget);
        if (skip) {
            r.amount = 0.0;
            r.vibratoScale = 1.0;
            r.driftCorrection = 0.0;
            r.formantShiftCents = 0.0;
            r.centerShiftCents = 0.0;
        } else {
            const double dist = r.targetCents - n.centerCents;
            r.centerShiftCents = (!explicitTarget && std::abs(dist) <= S.toleranceCents) ? 0.0 : r.amount * dist;
        }
        r.corrected = r.centerShiftCents != 0.0 || r.vibratoScale != 1.0 || r.driftCorrection != 0.0 ||
                      r.formantShiftCents != 0.0;

        int f0, f1;
        detail::framesOf(A, n.start, n.end, f0, f1);
        if (!spans.empty()) f0 = std::max(f0, spans.back().last);
        if (f1 <= f0) continue;
        spans.push_back({f0, f1, n.centerCents});
        base.push_back(r.centerShiftCents);
        vib.push_back(r.vibratoScale);
        drift.push_back(r.driftCorrection);
        formant.push_back(r.formantShiftCents);
        for (int f = f0; f < f1; ++f) owner[static_cast<size_t>(f)] = static_cast<int>(i);
    }
    if (spans.empty()) return curve;

    if (!doubleStops.empty()) {
        curve.doubleStopMainCents.assign(static_cast<size_t>(T), 0.0f);
        curve.doubleStopSecondCents.assign(static_cast<size_t>(T), 0.0f);
        for (const auto& d : doubleStops) {
            // Glide in from the played pitch; the renderer returns each partial to its recorded
            // phase at the note's end.
            const int ramp = std::max(1, std::min(framesForMs(A, kDoubleStopRampMs), (d.last - d.first) / 4));
            for (int f = d.first; f < d.last; ++f) {
                const double env = f - d.first < ramp ? smoothStep((f - d.first + 1.0) / (ramp + 1.0)) : 1.0;
                curve.doubleStopMainCents[static_cast<size_t>(f)] = static_cast<float>(env * d.mainShift);
                curve.doubleStopSecondCents[static_cast<size_t>(f)] = static_cast<float>(env * d.secondShift);
            }
        }
    }

    const auto baseT = buildTrack(A, S, spans, base, 0.0);
    const auto vibT = buildTrack(A, S, spans, vib, 1.0);
    const auto driftT = buildTrack(A, S, spans, drift, 0.0);
    const auto formT = buildTrack(A, S, spans, formant, 0.0);

    for (int t = 0; t < T; ++t) {
        double s = baseT[static_cast<size_t>(t)];
        const int o = owner[static_cast<size_t>(t)];
        const double c = t < static_cast<int>(A.centerCents.size()) ? A.centerCents[static_cast<size_t>(t)] : NAN;
        if (o >= 0 && !std::isnan(c) && !curve.notes[static_cast<size_t>(o)].doubleStop) {
            const double centre = A.notes[static_cast<size_t>(o)].centerCents;
            // Drift is only flattened on the stable part of the note, never across transitions.
            const double wd = std::clamp((50.0 - std::abs(c - centre)) / 15.0, 0.0, 1.0);
            s += driftT[static_cast<size_t>(t)] * wd * (centre - c);
            const double p = A.frameCents(static_cast<size_t>(t));
            if (!std::isnan(p)) s += (vibT[static_cast<size_t>(t)] - 1.0) * (p - c);
        }
        curve.shiftCents[static_cast<size_t>(t)] = static_cast<float>(s);
        double fm = formT[static_cast<size_t>(t)];
        if (!S.preserveFormants) fm += s;
        curve.formantCents[static_cast<size_t>(t)] = static_cast<float>(fm);
    }
    return curve;
}

namespace {
/// Adds the shifts of double stops moved note by note to a pitch curve. Either measurement can
/// follow either string, so each frame takes the shift of the note it lies nearer to.
void addDoubleStopShifts(const Analysis& A, const CorrectionCurve& curve, std::vector<float>& out) {
    if (curve.doubleStopMainCents.empty() && curve.doubleStopSecondCents.empty()) return;
    auto at = [](const std::vector<float>& v, size_t t) { return t < v.size() ? v[t] : 0.0f; };
    for (const auto& n : A.notes) {
        if (!n.isDoubleStop()) continue;
        int f0, f1;
        detail::framesOf(A, n.start, n.end, f0, f1);
        for (int f = std::max(0, f0); f < f1 && f < static_cast<int>(out.size()); ++f) {
            const size_t t = static_cast<size_t>(f);
            const float p = out[t];
            if (std::isnan(p)) continue;
            const bool nearSecond = std::abs(p - n.secondCents) < std::abs(p - n.centerCents);
            out[t] = p + (nearSecond ? at(curve.doubleStopSecondCents, t) : at(curve.doubleStopMainCents, t));
        }
    }
}
}  // namespace

std::vector<float> correctedPitchCurve(const Analysis& A, const CorrectionCurve& curve) {
    std::vector<float> out(A.frames.size(), kNoPitch);
    for (size_t t = 0; t < A.frames.size(); ++t) {
        const float p = A.frameCents(t);
        if (!std::isnan(p)) out[t] = p + (t < curve.shiftCents.size() ? curve.shiftCents[t] : 0.0f);
    }
    addDoubleStopShifts(A, curve, out);
    return out;
}

std::vector<float> correctedSecondPitchCurve(const Analysis& A, const CorrectionCurve& curve) {
    std::vector<float> out(A.frames.size(), kNoPitch);
    for (size_t t = 0; t < A.frames.size() && t < A.secondCents.size(); ++t) out[t] = A.secondCents[t];
    addDoubleStopShifts(A, curve, out);
    return out;
}

std::vector<float> correctedPitchCurve(const Analysis& A, const PitchEdit& edit) {
    return correctedPitchCurve(A, buildCorrectionCurve(A, edit));
}

}  // namespace pitchcore
