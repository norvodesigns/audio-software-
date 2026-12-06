#include "pitchcore/NoteTargets.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace pitchcore {
namespace {

double refOffset(double referenceHz) { return 1200.0 * std::log2((referenceHz > 0.0 ? referenceHz : 440.0) / 440.0); }

bool isOpenStringNote(int midi) { return midi == 55 || midi == 62 || midi == 69 || midi == 76; }  // G3 D4 A4 E5

/// Open strings cannot carry vibrato; a steady, sustained G3/D4/A4/E5 is very likely open.
float openStringLikelihood(const Note& n, int midi, double sampleRate) {
    if (!isOpenStringNote(midi)) return 0.0f;
    const double seconds = static_cast<double>(n.end - n.start) / sampleRate;
    if (n.vibratoDepthCents < 4.0 && seconds >= 0.12) return 0.6f;
    return 0.05f;
}

std::vector<int> keyIndexForRegions(const std::vector<ContextNote>& notes, const std::vector<KeyRegion>& regions) {
    std::vector<size_t> order(regions.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return regions[a].start < regions[b].start; });
    std::vector<int> out(notes.size(), static_cast<int>(order.empty() ? 0 : order.front()));
    for (size_t i = 0; i < notes.size(); ++i) {
        const SampleIndex mid = notes[i].start + (notes[i].end - notes[i].start) / 2;
        for (size_t k : order)
            if (regions[k].start <= mid) out[i] = static_cast<int>(k);
    }
    return out;
}

}  // namespace

DetectedTargets detectedNoteTargets(const Analysis& A, const Tuning& tuning, const TargetSettings& S) {
    DetectedTargets out;
    const size_t n = A.notes.size();
    out.notes.resize(n);
    if (n == 0) return out;
    const double sr = A.sampleRate > 0.0 ? A.sampleRate : 48000.0;
    const double ref = refOffset(tuning.referenceHz);

    std::vector<ContextNote> notes(n);
    for (size_t i = 0; i < n; ++i) {
        const Note& src = A.notes[i];
        ContextNote& c = notes[i];
        c.id = i;
        c.start = src.start;
        c.end = src.end;
        const double seconds = std::max(0.0, static_cast<double>(src.end - src.start) / sr);
        c.weight = seconds * std::clamp(static_cast<double>(src.confidence), 0.0, 1.0);
        c.measuredCents = std::isfinite(src.centerCents) ? src.centerCents : std::numeric_limits<double>::quiet_NaN();
    }

    // Written note of each detected note: nearest semitone (or nearest note of a fixed tuning). When
    // following the player, first estimate their reference against equal temperament so a player
    // tuned well away from the reference A still gets the notes they meant.
    std::vector<double> playerRef(n, 0.0);
    auto assignMidi = [&] {
        for (size_t i = 0; i < n; ++i) {
            const double c = notes[i].hasMeasurement() ? notes[i].measuredCents - playerRef[i] : 6900.0 + ref;
            if (S.style == TargetStyle::Fixed)
                tuning.nearest(c, &notes[i].midi);
            else
                notes[i].midi = static_cast<int>(std::lround((c - ref) / 100.0));
            notes[i].midi = std::clamp(notes[i].midi, 0, 127);
        }
    };
    assignMidi();
    if (S.followPlayer) {
        std::vector<double> et(n);
        for (size_t i = 0; i < n; ++i) et[i] = notes[i].midi * 100.0 + ref;
        const auto rel = relativeDeviation(notes, et, sr, S.relative);
        for (size_t i = 0; i < n; ++i) playerRef[i] = rel[i].referenceCents;
        assignMidi();
    }
    for (size_t i = 0; i < n; ++i) notes[i].openString = openStringLikelihood(A.notes[i], notes[i].midi, sr);

    // Keys and spelling.
    if (S.keys.empty()) {
        const auto seg = keyFromNotes(notes, sr);
        out.keys = seg.keys;
        out.keysEstimated = true;
        for (size_t i = 0; i < n && i < seg.noteKey.size(); ++i) notes[i].keyIndex = seg.noteKey[i];
    } else {
        for (const auto& r : S.keys) out.keys.push_back(r.key);
        const auto idx = keyIndexForRegions(notes, S.keys);
        for (size_t i = 0; i < n; ++i) notes[i].keyIndex = idx[i];
    }
    if (out.keys.empty()) out.keys.push_back(KeyContext{});
    for (auto& c : notes) c.keyIndex = std::clamp(c.keyIndex, 0, static_cast<int>(out.keys.size()) - 1);
    spellNotes(notes, out.keys);

    // Targets at the nominal reference A.
    TargetContext ctx;
    ctx.sampleRate = sr;
    ctx.referenceHz = tuning.referenceHz;
    ctx.keys = out.keys;
    ctx.style = S.style;
    ctx.fixedTuning = tuning;
    ctx.withPiano = S.withPiano;
    ctx.weights = S.weights;
    const auto model = contextTargets(notes, ctx);
    std::vector<double> modelCents(n);
    for (size_t i = 0; i < n; ++i) {
        modelCents[i] = model[i].cents;
        if (S.style == TargetStyle::Fixed) {
            // Exactly the tuning table's nearest note (keeps scale masks and custom tables).
            int midi = 0;
            const double c = notes[i].hasMeasurement() ? notes[i].measuredCents - playerRef[i] : 6900.0 + ref;
            modelCents[i] = tuning.nearest(c, &midi);
        }
    }

    // The player's own reference against those targets (leave-one-out, robust; pulled toward A).
    std::vector<RelativeResult> rel;
    if (S.followPlayer) rel = relativeDeviation(notes, modelCents, sr, S.relative);

    for (size_t i = 0; i < n; ++i) {
        DetectedTarget& t = out.notes[i];
        t.midi = notes[i].midi;
        t.spelling = notes[i].spelling;
        t.keyIndex = notes[i].keyIndex;
        t.modelCents = modelCents[i];
        t.equalCents = notes[i].midi * 100.0 + ref;
        t.reasons = model[i].reasons;
        t.scaleDegree = model[i].scaleDegree;
        t.alteration = model[i].alteration;
        t.openString = notes[i].openString;
        t.referenceCents = S.followPlayer ? rel[i].referenceCents : 0.0;
        t.cents = t.modelCents + t.referenceCents;
    }
    return out;
}

std::vector<NoteAssessment> assessNotes(const Analysis& analysis, const Tuning& tuning, const TargetSettings& settings,
                                        const IntonationOptions& o) {
    const auto targets = detectedNoteTargets(analysis, tuning, settings);
    std::vector<NoteAssessment> out;
    out.reserve(analysis.notes.size());
    for (size_t i = 0; i < analysis.notes.size(); ++i) {
        const Note& n = analysis.notes[i];
        const DetectedTarget& t = targets.notes[i];
        NoteAssessment r;
        r.id = i;
        r.noteIndex = static_cast<int>(i);
        r.start = n.start;
        r.end = n.end;
        r.targetMidi = t.midi;
        r.spelling = t.spelling;
        r.targetCents = t.cents;
        r.referenceCents = t.referenceCents;
        r.targetReasons = t.reasons;
        r.scaleDegree = t.scaleDegree;
        r.measured = measurePitch(analysis, n.start, n.end, o.measure);
        const double measured = r.measured.valid ? r.measured.perceivedCents : n.centerCents;
        const double conf = r.measured.valid ? r.measured.confidence * (n.correctable ? 1.0 : 0.5) : 0.0;
        r.judgement = classifyIntonation(measured, t.cents, r.measured.durationSeconds, conf, o.thresholds);
        r.absoluteDeviationCents = measured - t.modelCents;
        r.suggestedShiftCents = t.cents - measured;
        out.push_back(r);
    }
    return out;
}

}  // namespace pitchcore
