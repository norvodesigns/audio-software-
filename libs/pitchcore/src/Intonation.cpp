#include "pitchcore/Intonation.h"

#include <algorithm>
#include <cmath>
#include <map>

#include "Segmenter.h"

namespace pitchcore {

namespace {

int letterBasePc(char l) {
    switch (l) {
        case 'C': return 0;
        case 'D': return 2;
        case 'E': return 4;
        case 'F': return 5;
        case 'G': return 7;
        case 'A': return 9;
        case 'B': return 11;
        default: return -1;
    }
}

// Position on the chain of fifths (C = 0, G = 1, F = -1, F# = 6, Gb = -6).
int fifthsOf(const Spelling& s) {
    static const int base[7] = {3, 5, 0, 2, 4, -1, 1};  // A B C D E F G
    return base[s.letter - 'A'] + 7 * s.accidental;
}

Spelling defaultSpelling(int pitchClass, bool preferFlats) {
    static const Spelling sharps[12] = {{'C', 0}, {'C', 1}, {'D', 0}, {'D', 1}, {'E', 0}, {'F', 0},
                                        {'F', 1}, {'G', 0}, {'G', 1}, {'A', 0}, {'A', 1}, {'B', 0}};
    static const Spelling flats[12] = {{'C', 0}, {'D', -1}, {'D', 0}, {'E', -1}, {'E', 0}, {'F', 0},
                                       {'G', -1}, {'G', 0}, {'A', -1}, {'A', 0}, {'B', -1}, {'B', 0}};
    const int pc = ((pitchClass % 12) + 12) % 12;
    return preferFlats ? flats[pc] : sharps[pc];
}

// Conventional spelling of a key/root pitch class (C, Db, D, Eb, E, F, F#, G, Ab, A, Bb, B).
Spelling rootSpelling(int pitchClass) {
    const int pc = ((pitchClass % 12) + 12) % 12;
    const bool flat = pc == 1 || pc == 3 || pc == 8 || pc == 10;
    return defaultSpelling(pc, flat);
}

double regularFifth(Temperament t) {
    const double pure = 1200.0 * std::log2(1.5);
    const double comma = 1200.0 * std::log2(81.0 / 80.0);
    switch (t) {
        case Temperament::Pythagorean: return pure;
        case Temperament::QuarterCommaMeantone: return pure - comma / 4.0;
        case Temperament::SixthCommaMeantone: return pure - comma / 6.0;
        default: return 0.0;
    }
}

std::string timeLabel(double seconds) {
    const int s = static_cast<int>(std::floor(seconds + 0.5));
    return std::to_string(s / 60) + ":" + (s % 60 < 10 ? "0" : "") + std::to_string(s % 60);
}

}  // namespace

int Spelling::pitchClass() const {
    if (!known()) return -1;
    return ((letterBasePc(letter) + accidental) % 12 + 12) % 12;
}

std::string Spelling::name() const {
    if (!known()) return "?";
    std::string n(1, letter);
    for (int i = 0; i < accidental; ++i) n += '#';
    for (int i = 0; i < -accidental; ++i) n += 'b';
    return n;
}

double targetCents(const Tuning& tuning, int midiNote, const Spelling& spelling, const Spelling& tonic) {
    const double fifth = regularFifth(tuning.temperament);
    const int pc = ((midiNote % 12) + 12) % 12;
    if (fifth > 0.0 && spelling.known() && spelling.pitchClass() == pc) {
        const Spelling root = tonic.known() ? tonic : rootSpelling(tuning.root);
        const Spelling anchor = rootSpelling(tuning.anchorPitchClass);
        const double perFifth = fifth - 700.0;
        const int k = fifthsOf(spelling) - fifthsOf(root);
        const int kAnchor = fifthsOf(anchor) - fifthsOf(root);
        const double refOffset = 1200.0 * std::log2(tuning.referenceHz / 440.0);
        return 100.0 * midiNote + (k - kAnchor) * perFifth + refOffset;
    }
    if (tonic.known() && tonic.pitchClass() != tuning.root) {
        Tuning t = tuning;
        t.root = tonic.pitchClass();
        return t.noteCents(midiNote);
    }
    return tuning.noteCents(midiNote);
}

PitchMeasurement measurePitch(const Analysis& analysis, SampleIndex start, SampleIndex end, const MeasureOptions& o) {
    int a, b;
    detail::framesOf(analysis, std::max<SampleIndex>(0, start), std::min(end, analysis.numSamples), a, b);
    const double hopSec = analysis.hopSize / analysis.sampleRate;
    int head = static_cast<int>(std::lround(o.attackTrimSeconds / hopSec));
    int tail = static_cast<int>(std::lround(o.releaseTrimSeconds / hopSec));
    const int len = b - a;
    if (head + tail > len / 2 && head + tail > 0) {
        const double scale = (len / 2.0) / (head + tail);
        head = static_cast<int>(head * scale);
        tail = static_cast<int>(tail * scale);
    }
    auto m = detail::measureFrames(analysis, a, b, head, tail, o.minVibratoRateHz, o.maxVibratoRateHz);
    m.durationSeconds = static_cast<double>(end - start) / analysis.sampleRate;
    return m;
}

const char* severityId(Severity s) {
    switch (s) {
        case Severity::InTune: return "in-tune";
        case Severity::Noticeable: return "noticeable";
        case Severity::ClearlyOut: return "clearly-out";
        case Severity::Uncertain: return "uncertain";
    }
    return "uncertain";
}

Judgement classifyIntonation(double measured, double target, double duration, double confidence,
                             const IntonationThresholds& t) {
    Judgement j;
    j.deviationCents = measured - target;
    if (!(duration >= t.minDurationSeconds) || !(confidence >= t.minConfidence) || !std::isfinite(measured)) {
        j.severity = Severity::Uncertain;
        return j;
    }
    const double durFactor =
        std::clamp((duration - t.minDurationSeconds) / std::max(1e-6, t.shortNoteSeconds - t.minDurationSeconds), 0.0, 1.0);
    const double confFactor = std::clamp((confidence - t.minConfidence) / std::max(1e-6, 1.0 - t.minConfidence), 0.0, 1.0);
    j.weight = (0.25 + 0.75 * durFactor) * (0.25 + 0.75 * confFactor);
    const double tolerance = 1.0 + (t.shortNoteToleranceFactor - 1.0) * (1.0 - durFactor);
    const double dev = std::abs(j.deviationCents);
    if (dev <= t.inTuneCents * tolerance) {
        j.severity = Severity::InTune;
        j.direction = 0;
    } else {
        j.severity = dev <= t.clearlyOutCents * tolerance ? Severity::Noticeable : Severity::ClearlyOut;
        j.direction = j.deviationCents > 0 ? 1 : -1;
    }
    return j;
}

std::vector<NoteAssessment> assessNotes(const Analysis& analysis, const Tuning& tuning, const IntonationOptions& o) {
    std::vector<NoteAssessment> out;
    for (size_t i = 0; i < analysis.notes.size(); ++i) {
        const Note& n = analysis.notes[i];
        NoteAssessment r;
        r.id = i;
        r.noteIndex = static_cast<int>(i);
        r.start = n.start;
        r.end = n.end;
        r.measured = measurePitch(analysis, n.start, n.end, o.measure);
        const double measured = r.measured.valid ? r.measured.perceivedCents : n.centerCents;
        r.targetCents = tuning.nearest(measured, &r.targetMidi);
        r.spelling = defaultSpelling(r.targetMidi, false);
        if (o.tonic.known()) r.targetCents = targetCents(tuning, r.targetMidi, r.spelling, o.tonic);
        const double conf = r.measured.valid ? r.measured.confidence * (n.correctable ? 1.0 : 0.5) : 0.0;
        r.judgement = classifyIntonation(measured, r.targetCents, r.measured.durationSeconds, conf, o.thresholds);
        r.suggestedShiftCents = r.targetCents - measured;
        out.push_back(r);
    }
    return out;
}

std::vector<NoteAssessment> assessExpected(const Analysis& analysis, const Tuning& tuning,
                                           const std::vector<ExpectedNote>& expected, const IntonationOptions& o) {
    std::vector<NoteAssessment> out;
    out.reserve(expected.size());
    for (const auto& e : expected) {
        NoteAssessment r;
        r.id = e.id;
        r.start = e.start;
        r.end = e.end;
        r.targetMidi = e.midiNote;
        r.spelling = e.spelling.known() ? e.spelling : defaultSpelling(e.midiNote, false);
        r.targetCents = targetCents(tuning, e.midiNote, e.spelling, o.tonic);
        r.measured = measurePitch(analysis, e.start, e.end, o.measure);
        const double measured = r.measured.perceivedCents;
        // A measurement more than a semitone away is a wrong or missing note, not an intonation issue.
        const bool plausible = r.measured.valid && std::abs(measured - r.targetCents) <= 100.0;
        r.judgement = classifyIntonation(plausible ? measured : NAN, r.targetCents, r.measured.durationSeconds,
                                         plausible ? r.measured.confidence : 0.0, o.thresholds);
        if (r.measured.valid) r.judgement.deviationCents = measured - r.targetCents;
        r.suggestedShiftCents = r.measured.valid ? r.targetCents - measured : 0.0;
        out.push_back(r);
    }
    return out;
}

IntonationSummary summarizeIntonation(const std::vector<NoteAssessment>& notes, double sampleRate,
                                      double windowSeconds, const IntonationThresholds& t) {
    struct Acc {
        double w = 0, w2 = 0, wx = 0, wxx = 0, wabs = 0;
        int count = 0, sharp = 0, flat = 0, inTune = 0;
        void add(const Judgement& j) {
            if (j.severity == Severity::Uncertain || j.weight <= 0.0) return;
            const double x = j.deviationCents;
            w += j.weight;
            w2 += j.weight * j.weight;
            wx += j.weight * x;
            wxx += j.weight * x * x;
            wabs += j.weight * std::abs(x);
            ++count;
            if (j.direction > 0) ++sharp;
            else if (j.direction < 0) ++flat;
            else ++inTune;
        }
        IntonationTrend trend(const std::string& label, const IntonationThresholds& th) const {
            IntonationTrend tr;
            tr.label = label;
            tr.count = count;
            tr.sharpCount = sharp;
            tr.flatCount = flat;
            tr.inTuneCount = inTune;
            if (w <= 0.0) return tr;
            tr.meanCents = wx / w;
            tr.spreadCents = std::sqrt(std::max(0.0, wxx / w - tr.meanCents * tr.meanCents));
            tr.meanAbsCents = wabs / w;
            const double nEff = w * w / std::max(1e-12, w2);
            const double se = tr.spreadCents / std::sqrt(std::max(1.0, nEff));
            tr.systematic = count >= 3 && std::abs(tr.meanCents) >= 0.6 * th.inTuneCents &&
                            std::abs(tr.meanCents) >= 2.0 * se;
            return tr;
        }
    };

    IntonationSummary s;
    Acc overall;
    std::map<int, std::pair<std::string, Acc>> byPc;  // key: chain-of-fifths position keeps F# and Gb apart
    std::map<int, Acc> byOct;
    std::map<int, Acc> byTime;
    for (const auto& n : notes) {
        overall.add(n.judgement);
        const Spelling sp = n.spelling.known() ? n.spelling : defaultSpelling(n.targetMidi, false);
        auto& pc = byPc[fifthsOf(sp)];
        pc.first = sp.name();
        pc.second.add(n.judgement);
        byOct[static_cast<int>(std::floor(n.targetMidi / 12.0)) - 1].add(n.judgement);
        if (windowSeconds > 0.0) byTime[static_cast<int>(std::floor(static_cast<double>(n.start) / sampleRate / windowSeconds))].add(n.judgement);
    }
    s.overall = overall.trend("overall", t);
    for (const auto& kv : byPc)
        if (kv.second.second.count > 0) s.byPitchClass.push_back(kv.second.second.trend(kv.second.first, t));
    std::sort(s.byPitchClass.begin(), s.byPitchClass.end(),
              [](const IntonationTrend& x, const IntonationTrend& y) { return std::abs(x.meanCents) > std::abs(y.meanCents); });
    for (const auto& kv : byOct)
        if (kv.second.count > 0) s.byRegister.push_back(kv.second.trend("octave " + std::to_string(kv.first), t));
    for (const auto& kv : byTime)
        if (kv.second.count > 0)
            s.overTime.push_back(kv.second.trend(timeLabel(kv.first * windowSeconds) + "-" + timeLabel((kv.first + 1) * windowSeconds), t));
    return s;
}

}  // namespace pitchcore
