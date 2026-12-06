#include <catch2/catch_test_macros.hpp>

#include "TestSignals.h"

using namespace pitchcore;
using namespace pitchcore::test;

namespace {

struct Fixture {
    SynthResult s;
    Analysis a;
};

// Four notes, each out of tune, with vibrato; notes 0-1 and 2-3 legato, a rest in between.
Fixture outOfTune() {
    std::vector<SynthNote> notes;
    const double played[4] = {6928, 7085, 7418, 7262};
    const double starts[4] = {0.1, 0.6, 1.4, 1.9};
    for (int i = 0; i < 4; ++i) {
        SynthNote n;
        n.start = starts[i];
        n.duration = 0.5;
        n.cents = played[i];
        n.vibratoRate = 6.0;
        n.vibratoDepth = 25.0;
        n.glideIn = (i == 1 || i == 3) ? 0.03 : 0.0;
        n.attack = (i == 1 || i == 3) ? 0.002 : 0.02;
        n.release = (i == 0 || i == 2) ? 0.002 : 0.03;
        notes.push_back(n);
    }
    Fixture f;
    f.s = synthViolin(notes, 2.9);
    f.a = analyze(f.s.ptrs().data(), 1, f.s.numSamples(), f.s.sampleRate);
    return f;
}

std::vector<int> noteFrames(const Analysis& a, const Note& n, double trimSeconds) {
    std::vector<int> out;
    for (size_t t = 0; t < a.frames.size(); ++t) {
        const double time = a.frameTime(t);
        if (time >= n.start / a.sampleRate + trimSeconds && time < n.end / a.sampleRate - trimSeconds) out.push_back(static_cast<int>(t));
    }
    return out;
}

}  // namespace

TEST_CASE("Correction moves note centres to the tuning and keeps the vibrato", "[correction]") {
    const auto f = outOfTune();
    REQUIRE(f.a.notes.size() == 4);
    PitchEdit edit;
    edit.settings.tuning.referenceHz = 440.0;
    const auto curve = buildCorrectionCurve(f.a, edit);
    const int expected[4] = {69, 71, 74, 73};
    for (size_t i = 0; i < 4; ++i) {
        const auto& r = curve.notes[i];
        INFO("note " << i);
        REQUIRE(r.targetMidi == expected[i]);
        REQUIRE(std::abs(r.targetCents - 100.0 * expected[i]) < 1e-9);
        REQUIRE(std::abs(r.centerShiftCents - (r.targetCents - f.a.notes[i].centerCents)) < 1e-9);
        // With vibrato scale 1 and no drift correction the shift is constant inside the note, so the
        // vibrato is untouched.
        const auto frames = noteFrames(f.a, f.a.notes[i], 0.05);
        for (int t : frames) REQUIRE(std::abs(curve.shiftCents[static_cast<size_t>(t)] - r.centerShiftCents) < 1e-3);
    }
}

TEST_CASE("Amount, tolerance, bypass and explicit targets", "[correction]") {
    const auto f = outOfTune();
    PitchEdit edit;
    edit.settings.tuning.referenceHz = 440.0;  // deviations below are measured against A440
    edit.settings.amount = 0.5;
    auto curve = buildCorrectionCurve(f.a, edit);
    for (size_t i = 0; i < 4; ++i)
        REQUIRE(std::abs(curve.notes[i].centerShiftCents - 0.5 * (curve.notes[i].targetCents - f.a.notes[i].centerCents)) < 1e-9);

    edit.settings.amount = 1.0;
    edit.settings.toleranceCents = 20.0;  // note 1 is about 15 cents flat, note 0 about 28 sharp
    curve = buildCorrectionCurve(f.a, edit);
    REQUIRE(curve.notes[1].centerShiftCents == 0.0);
    REQUIRE(curve.notes[0].centerShiftCents != 0.0);

    edit.settings.toleranceCents = 0.0;
    NoteEdit bypass;
    bypass.start = f.a.notes[2].start;
    bypass.end = f.a.notes[2].end;
    bypass.bypass = true;
    NoteEdit explicitTarget;
    explicitTarget.start = f.a.notes[3].start + 100;  // keyed by range, tolerant to small differences
    explicitTarget.end = f.a.notes[3].end - 100;
    explicitTarget.targetCents = 7150.0;
    explicitTarget.vibratoScale = 0.0;
    edit.noteEdits = {bypass, explicitTarget};
    curve = buildCorrectionCurve(f.a, edit);
    REQUIRE_FALSE(curve.notes[2].corrected);
    REQUIRE(curve.notes[2].centerShiftCents == 0.0);
    REQUIRE(curve.notes[3].targetCents == 7150.0);
    const auto corrected = correctedPitchCurve(f.a, curve);
    // Vibrato removed on note 3: the corrected curve is flat around the explicit target.
    std::vector<double> body;
    for (int t : noteFrames(f.a, f.a.notes[3], 0.12)) body.push_back(corrected[static_cast<size_t>(t)]);
    REQUIRE(percentile(body, 0.95) - percentile(body, 0.05) < 8.0);
    REQUIRE(std::abs(median(body) - 7150.0) < 3.0);

    edit.enabled = false;
    REQUIRE(buildCorrectionCurve(f.a, edit).isIdentity());
}

TEST_CASE("Vibrato depth and drift can be scaled independently of the centre", "[correction]") {
    SynthNote n;
    n.start = 0.1;
    n.duration = 1.4;
    n.cents = 7020;
    n.vibratoRate = 5.5;
    n.vibratoDepth = 30.0;
    n.driftCents = -30.0;
    const auto s = synthViolin({n}, 1.6);
    const auto a = analyze(s.ptrs().data(), 1, s.numSamples(), s.sampleRate);
    REQUIRE(a.notes.size() == 1);

    PitchEdit edit;
    edit.settings.vibratoScale = 0.5;
    edit.settings.driftCorrection = 1.0;
    const auto corrected = correctedPitchCurve(a, edit);
    const auto frames = noteFrames(a, a.notes[0], 0.25);
    std::vector<double> orig, corr;
    for (int t : frames) {
        orig.push_back(a.frameCents(static_cast<size_t>(t)) - a.centerCents[static_cast<size_t>(t)]);
        corr.push_back(corrected[static_cast<size_t>(t)]);
    }
    // Drift flattened: first and last quarter of the corrected note have the same mean.
    const size_t q = corr.size() / 4;
    double head = 0, tail = 0;
    for (size_t i = 0; i < q; ++i) { head += corr[i]; tail += corr[corr.size() - 1 - i]; }
    REQUIRE(std::abs(head - tail) / q < 4.0);
    // Vibrato halved.
    const double origExtent = percentile(orig, 0.95) - percentile(orig, 0.05);
    std::vector<double> corrRes;
    for (size_t i = 0; i < corr.size(); ++i) corrRes.push_back(corr[i] - 7000.0);
    const double corrExtent = percentile(corrRes, 0.95) - percentile(corrRes, 0.05);
    INFO("original extent " << origExtent << " corrected " << corrExtent);
    REQUIRE(corrExtent > 0.4 * origExtent);
    REQUIRE(corrExtent < 0.62 * origExtent);
}

TEST_CASE("Legato transitions are smoothed, rests fade the correction out", "[correction]") {
    const auto f = outOfTune();
    PitchEdit edit;
    edit.settings.transitionMs = 40.0;
    const auto curve = buildCorrectionCurve(f.a, edit);
    // Steepest frame-to-frame change of the shift is bounded by a raised cosine over the transition.
    double maxStep = 0.0;
    for (size_t t = 1; t < curve.shiftCents.size(); ++t)
        maxStep = std::max(maxStep, static_cast<double>(std::abs(curve.shiftCents[t] - curve.shiftCents[t - 1])));
    double maxJump = 0.0;
    for (size_t i = 0; i + 1 < curve.notes.size(); ++i)
        maxJump = std::max(maxJump, std::abs(curve.notes[i + 1].centerShiftCents - curve.notes[i].centerShiftCents));
    const double frames = 0.040 * f.a.sampleRate / f.a.hopSize;
    REQUIRE(maxStep <= maxJump * 3.1416 / 2.0 / frames * 1.6 + 0.5);
    // Well after the end of the last note the correction is zero.
    const size_t lateFrame = static_cast<size_t>((f.a.notes.back().end / f.a.sampleRate + 0.25) * f.a.sampleRate / f.a.hopSize);
    REQUIRE(lateFrame < curve.shiftCents.size());
    REQUIRE(curve.shiftCents[lateFrame] == 0.0f);
}

TEST_CASE("Edits survive re-analysis because they are keyed by sample range", "[correction]") {
    const auto f = outOfTune();
    PitchEdit edit;
    NoteEdit e;
    e.start = f.a.notes[1].start;
    e.end = f.a.notes[1].end;
    e.targetCents = 7000.0;
    edit.noteEdits.push_back(e);
    // Re-analyse with slightly different settings: boundaries move a little, the edit still applies.
    auto settings = AnalysisSettings::violin();
    settings.hopSeconds = 0.004;
    const auto a2 = analyze(f.s.ptrs().data(), 1, f.s.numSamples(), f.s.sampleRate, settings);
    const auto curve = buildCorrectionCurve(a2, edit);
    REQUIRE(curve.notes[1].targetCents == 7000.0);
}
