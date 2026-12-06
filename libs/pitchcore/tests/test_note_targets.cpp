// Context targets for detected notes (no score): key, scale degree and intervals from A=441, judged
// and corrected relative to the player's own reference.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

#include "TestSignals.h"
#include "pitchcore/pitchcore.h"

using namespace pitchcore;
using namespace pitchcore::test;
using Catch::Approx;

namespace {

const double kRef441 = 1200.0 * std::log2(441.0 / 440.0);  // +3.93 c

double et441(int midi) { return midi * 100.0 + kRef441; }

struct Take {
    SynthResult s;
    Analysis a;
};

/// A legato line with natural vibrato; `offsets` are cents from equal temperament at A=441.
Take play(const std::vector<int>& midi, const std::vector<double>& offsets, double noteSeconds = 0.45) {
    std::vector<double> cents;
    for (size_t i = 0; i < midi.size(); ++i) cents.push_back(et441(midi[i]) + (i < offsets.size() ? offsets[i] : 0.0));
    const auto line = legatoLine(cents, noteSeconds, 5.8, 20.0);
    Take t;
    t.s = synthViolin(line, 0.1 + noteSeconds * static_cast<double>(midi.size()) + 0.4);
    t.a = analyze(t.s.ptrs().data(), 1, t.s.numSamples(), t.s.sampleRate);
    return t;
}

PitchEdit lockedEdit() {
    PitchEdit e;
    e.settings.targets.followPlayer = false;
    return e;
}

const std::vector<int> kDMajorUpDown = {62, 64, 66, 67, 69, 71, 73, 74, 73, 71, 69, 67, 66, 64, 62};

}  // namespace

TEST_CASE("Targets follow key and scale degree, not equal temperament", "[targets]") {
    const std::vector<int> scale = {62, 64, 66, 67, 69, 71, 73, 74};
    const auto t = play(scale, {});
    REQUIRE(t.a.notes.size() == scale.size());
    const auto curve = buildCorrectionCurve(t.a, PitchEdit{});
    REQUIRE(curve.keysEstimated);
    const char* names[] = {"D", "E", "F#", "G", "A", "B", "C#", "D"};
    for (size_t i = 0; i < scale.size(); ++i) {
        const auto& r = curve.notes[i];
        INFO("note " << i << " target " << r.targetCents << " centre " << t.a.notes[i].centerCents);
        REQUIRE(curve.keys[static_cast<size_t>(r.keyIndex)].name() == "D major");
        REQUIRE(r.targetMidi == scale[i]);
        REQUIRE(r.spelling.name() == names[i]);
        REQUIRE(r.scaleDegree == static_cast<int>(i % 7) + 1);
        REQUIRE(r.targetReasons != 0u);
        REQUIRE(r.centerShiftCents == Approx(r.targetCents - t.a.notes[i].centerCents).margin(1e-9));
    }
    auto T = [&](size_t i) { return curve.notes[i].targetCents; };
    // Pure fifth D-A, (near) pure octave, wide (Pythagorean-leaning) major third, high leading tone.
    REQUIRE(T(4) - T(0) == Approx(702.0).margin(1.5));
    REQUIRE(T(7) - T(0) == Approx(1200.0).margin(1.0));
    REQUIRE(T(2) - T(0) > 404.0);
    REQUIRE(T(6) - T(0) > 1106.0);
    // Cached targets give the same curve (the UI re-solves only when tuning/target settings change).
    const auto cached = buildCorrectionCurve(t.a, PitchEdit{}, detectedNoteTargets(t.a, CorrectionSettings{}.tuning, TargetSettings{}));
    REQUIRE(cached.shiftCents == curve.shiftCents);
    // Equal temperament would be wrong by several cents on the third and the leading tone, so a
    // take played in exact equal temperament gets corrected there.
    REQUIRE(curve.notes[2].centerShiftCents > 2.0);
    REQUIRE(curve.notes[6].centerShiftCents > 4.0);
}

TEST_CASE("Notes are judged against each other, starting from A=441", "[targets]") {
    // Learn where the model wants each note, then play exactly that, but the whole take 12 cents
    // sharp (the player tuned to about A=444), with one G a further 12 cents sharp.
    const auto probe = play(kDMajorUpDown, {});
    REQUIRE(probe.a.notes.size() == kDMajorUpDown.size());
    const auto model = buildCorrectionCurve(probe.a, lockedEdit());
    const size_t bad = 11;
    std::vector<double> offsets;
    for (size_t i = 0; i < kDMajorUpDown.size(); ++i)
        offsets.push_back(model.notes[i].targetCents - et441(kDMajorUpDown[i]) + 12.0 + (i == bad ? 12.0 : 0.0));
    const auto t = play(kDMajorUpDown, offsets);
    REQUIRE(t.a.notes.size() == kDMajorUpDown.size());

    const Tuning tuning = CorrectionSettings{}.tuning;
    const auto relative = assessNotes(t.a, tuning, TargetSettings{});
    TargetSettings lockedTargets;
    lockedTargets.followPlayer = false;
    const auto absolute = assessNotes(t.a, tuning, lockedTargets);
    const auto follow = buildCorrectionCurve(t.a, PitchEdit{});
    const auto locked = buildCorrectionCurve(t.a, lockedEdit());

    int lockedOut = 0;
    for (size_t i = 0; i < kDMajorUpDown.size(); ++i) {
        const auto& r = relative[i];
        INFO("note " << i << " relative " << r.judgement.deviationCents << " absolute " << r.absoluteDeviationCents
                     << " reference " << r.referenceCents);
        REQUIRE(r.targetMidi == kDMajorUpDown[i]);
        REQUIRE(r.referenceCents > 8.0);
        REQUIRE(r.referenceCents < 13.5);
        REQUIRE(r.absoluteDeviationCents - r.judgement.deviationCents == Approx(r.referenceCents).margin(1e-9));
        // The arrows point where the correction goes.
        REQUIRE(r.suggestedShiftCents == Approx(follow.notes[i].centerShiftCents).margin(1.5));
        if (i == bad) {
            REQUIRE(r.judgement.deviationCents > 9.0);
            REQUIRE(r.judgement.direction == 1);
            REQUIRE(r.judgement.severity != Severity::InTune);
            REQUIRE(follow.notes[i].centerShiftCents < -9.0);
        } else {
            // In tune with each other: no arrow, (almost) no correction ...
            REQUIRE(r.judgement.severity == Severity::InTune);
            REQUIRE(std::abs(follow.notes[i].centerShiftCents) < 4.0);
            // ... although every note is about 12 cents sharp of A=441.
            REQUIRE(r.absoluteDeviationCents == Approx(12.0).margin(3.5));
            REQUIRE(locked.notes[i].centerShiftCents == Approx(-12.0).margin(3.5));
            if (absolute[i].judgement.severity != Severity::InTune) ++lockedOut;
        }
    }
    // Locked to A=441, most of the take would be flagged sharp.
    REQUIRE(lockedOut >= 10);
}

TEST_CASE("The key decides the spelling and so the target", "[targets]") {
    // F G A Bb C Bb A G F: Bb in F major is a low fourth degree; the same pitch as A# in B major is
    // a leading tone and sits much higher.
    const std::vector<int> line = {65, 67, 69, 70, 72, 70, 69, 67, 65};
    const auto t = play(line, {}, 0.4);
    REQUIRE(t.a.notes.size() == line.size());
    const auto estimated = buildCorrectionCurve(t.a, PitchEdit{});
    REQUIRE(estimated.keysEstimated);
    REQUIRE(estimated.keys[static_cast<size_t>(estimated.notes[3].keyIndex)].name() == "F major");
    REQUIRE(estimated.notes[3].spelling.name() == "Bb");
    REQUIRE(estimated.notes[3].scaleDegree == 4);

    PitchEdit inB;
    KeyRegion region;
    region.key.tonic = Spelling{'B', 0};
    inB.settings.targets.keys = {region};
    const auto given = buildCorrectionCurve(t.a, inB);
    REQUIRE_FALSE(given.keysEstimated);
    REQUIRE(given.keys.size() == 1);
    REQUIRE(given.notes[3].spelling.name() == "A#");
    REQUIRE(given.notes[3].scaleDegree == 7);
    REQUIRE(given.notes[3].targetCents - estimated.notes[3].targetCents > 10.0);
}

TEST_CASE("Fixed tunings can also follow the player", "[targets]") {
    // Played in exact equal temperament at A=441 + 20 cents (about A=446).
    const auto t = play(kDMajorUpDown, std::vector<double>(kDMajorUpDown.size(), 20.0));
    REQUIRE(t.a.notes.size() == kDMajorUpDown.size());
    PitchEdit e;
    e.settings.targets.style = TargetStyle::Fixed;
    const auto follow = buildCorrectionCurve(t.a, e);
    e.settings.targets.followPlayer = false;
    const auto locked = buildCorrectionCurve(t.a, e);
    for (size_t i = 0; i < kDMajorUpDown.size(); ++i) {
        INFO("note " << i);
        REQUIRE(follow.notes[i].targetMidi == kDMajorUpDown[i]);
        REQUIRE(locked.notes[i].targetCents == Approx(et441(kDMajorUpDown[i])).margin(1e-9));
        REQUIRE(locked.notes[i].centerShiftCents == Approx(-20.0).margin(3.0));
        // The prior toward A=441 keeps a little of the offset; intervals stay exactly equal tempered.
        REQUIRE(std::abs(follow.notes[i].centerShiftCents) < 5.0);
    }
}
