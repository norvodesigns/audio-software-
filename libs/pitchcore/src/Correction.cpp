#include "pitchcore/Correction.h"

#include <algorithm>
#include <cmath>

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
};

// Fill a per-frame parameter track: constant per note, interpolated through rests and across legato
// boundaries. `neutral` is the value used where no note is active.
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
    const int trans = framesForMs(A, S.transitionMs);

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
        if (hasRight && len <= trans) {
            // Legato: cross-fade over the transition time, centred on the boundary, never eating more
            // than half of either note.
            const int lenL = spans[i].last - spans[i].first, lenR = spans[i + 1].last - spans[i + 1].first;
            const int halfW = std::max(len / 2 + 1, std::min({trans / 2, lenL / 2 + len / 2, lenR / 2 + len / 2}));
            const double mid = 0.5 * (g0 + g1) - 0.5;
            const int from = static_cast<int>(std::floor(mid - halfW)), to = static_cast<int>(std::ceil(mid + halfW));
            for (int f = std::max(0, from); f <= std::min(T - 1, to); ++f) {
                const double x = (f - (mid - halfW)) / (2.0 * halfW);
                track[static_cast<size_t>(f)] = L + (R - L) * smoothStep(x);
            }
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
    for (float s : shiftCents)
        if (s != 0.0f) return false;
    for (float s : formantCents)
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
        spans.push_back({f0, f1});
        base.push_back(r.centerShiftCents);
        vib.push_back(r.vibratoScale);
        drift.push_back(r.driftCorrection);
        formant.push_back(r.formantShiftCents);
        for (int f = f0; f < f1; ++f) owner[static_cast<size_t>(f)] = static_cast<int>(i);
    }
    if (spans.empty()) return curve;

    const auto baseT = buildTrack(A, S, spans, base, 0.0);
    const auto vibT = buildTrack(A, S, spans, vib, 1.0);
    const auto driftT = buildTrack(A, S, spans, drift, 0.0);
    const auto formT = buildTrack(A, S, spans, formant, 0.0);

    for (int t = 0; t < T; ++t) {
        double s = baseT[static_cast<size_t>(t)];
        const int o = owner[static_cast<size_t>(t)];
        const double c = t < static_cast<int>(A.centerCents.size()) ? A.centerCents[static_cast<size_t>(t)] : NAN;
        if (o >= 0 && !std::isnan(c)) {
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

std::vector<float> correctedPitchCurve(const Analysis& A, const CorrectionCurve& curve) {
    std::vector<float> out(A.frames.size(), kNoPitch);
    for (size_t t = 0; t < A.frames.size(); ++t) {
        const float p = A.frameCents(t);
        if (!std::isnan(p)) out[t] = p + (t < curve.shiftCents.size() ? curve.shiftCents[t] : 0.0f);
    }
    return out;
}

std::vector<float> correctedPitchCurve(const Analysis& A, const PitchEdit& edit) {
    return correctedPitchCurve(A, buildCorrectionCurve(A, edit));
}

}  // namespace pitchcore
