#include <catch2/catch_test_macros.hpp>

#include "TestSignals.h"

using namespace pitchcore;
using namespace pitchcore::test;

TEST_CASE("Intonation rule: thresholds, short notes, confidence", "[intonation]") {
    IntonationThresholds t;
    auto j = classifyIntonation(7005.0, 7000.0, 0.5, 0.9, t);
    REQUIRE(j.severity == Severity::InTune);
    REQUIRE(j.direction == 0);
    j = classifyIntonation(7012.0, 7000.0, 0.5, 0.9, t);
    REQUIRE(j.severity == Severity::Noticeable);
    REQUIRE(j.direction == 1);
    j = classifyIntonation(6975.0, 7000.0, 0.5, 0.9, t);
    REQUIRE(j.severity == Severity::ClearlyOut);
    REQUIRE(j.direction == -1);
    REQUIRE(j.deviationCents == -25.0);
    // A 12-cent error on a very short note is within the widened tolerance.
    REQUIRE(classifyIntonation(7012.0, 7000.0, 0.07, 0.9, t).severity == Severity::InTune);
    REQUIRE(classifyIntonation(7030.0, 7000.0, 0.03, 0.9, t).severity == Severity::Uncertain);
    REQUIRE(classifyIntonation(7030.0, 7000.0, 0.5, 0.1, t).severity == Severity::Uncertain);
    REQUIRE(std::string(severityId(Severity::ClearlyOut)) == "clearly-out");
}

TEST_CASE("Measuring caller-defined ranges", "[intonation]") {
    SynthNote n;
    n.start = 0.1;
    n.duration = 1.0;
    n.cents = 7113;
    n.vibratoRate = 6.0;
    n.vibratoDepth = 25.0;
    const auto s = synthViolin({n}, 1.3);
    const auto a = analyze(s.ptrs().data(), 1, s.numSamples(), s.sampleRate);
    const auto m = measurePitch(a, static_cast<SampleIndex>(0.1 * s.sampleRate), static_cast<SampleIndex>(1.1 * s.sampleRate));
    REQUIRE(m.valid);
    REQUIRE(std::abs(m.perceivedCents - 7113.0) < 2.0);
    REQUIRE(m.vibratoRateHz > 5.3);
    REQUIRE(m.vibratoRateHz < 6.7);
    REQUIRE(m.confidence > 0.8);
    // A range of silence is not a measurement.
    REQUIRE_FALSE(measurePitch(a, static_cast<SampleIndex>(1.2 * s.sampleRate), s.numSamples()).valid);
}

TEST_CASE("Assessing a performance: per-note judgements and trends", "[intonation]") {
    // A scale where every F# (MIDI 66 / 78) is played 18 cents sharp and the rest is in tune.
    const std::vector<int> midi = {62, 64, 66, 67, 69, 71, 73, 74, 73, 71, 69, 67, 66, 64, 62, 66};
    std::vector<double> played;
    for (int m : midi) played.push_back(100.0 * m + (m % 12 == 6 ? 18.0 : 0.0));
    const auto notes = legatoLine(played, 0.35, 5.5, 18.0, 0.03, 0.1);
    const auto s = synthViolin(notes, 6.0);
    const auto a = analyze(s.ptrs().data(), 1, s.numSamples(), s.sampleRate);
    REQUIRE(a.notes.size() == midi.size());

    const auto tuning = Tuning::equal(440.0);
    const auto detected = assessNotes(a, tuning);
    REQUIRE(detected.size() == midi.size());
    for (size_t i = 0; i < midi.size(); ++i) {
        INFO("note " << i << " deviation " << detected[i].judgement.deviationCents);
        REQUIRE(detected[i].targetMidi == midi[i]);
        if (midi[i] % 12 == 6) {
            REQUIRE(detected[i].judgement.direction == 1);
            REQUIRE(detected[i].suggestedShiftCents < -12.0);
        } else {
            REQUIRE(detected[i].judgement.severity == Severity::InTune);
        }
    }

    // Score-informed: the same notes given as expected notes with spelling and caller ids.
    std::vector<ExpectedNote> expected;
    for (size_t i = 0; i < midi.size(); ++i) {
        ExpectedNote e;
        e.id = 1000 + i;
        e.start = static_cast<SampleIndex>(notes[i].start * s.sampleRate);
        e.end = static_cast<SampleIndex>((notes[i].start + notes[i].duration) * s.sampleRate);
        e.midiNote = midi[i];
        const int pc = midi[i] % 12;
        e.spelling = pc == 1 ? Spelling{'C', 1} : pc == 6 ? Spelling{'F', 1} : Spelling{"C?D?EF?G?A?B"[pc], 0};
        expected.push_back(e);
    }
    const auto scored = assessExpected(a, tuning, expected);
    REQUIRE(scored.size() == expected.size());
    REQUIRE(scored[3].id == 1003);
    const auto summary = summarizeIntonation(scored, s.sampleRate, 2.0);
    REQUIRE(!summary.byPitchClass.empty());
    const auto& worst = summary.byPitchClass.front();
    INFO("worst pitch class " << worst.label << " mean " << worst.meanCents);
    REQUIRE(worst.label == "F#");
    REQUIRE(worst.systematic);
    REQUIRE(worst.meanCents > 12.0);
    for (const auto& tr : summary.byPitchClass)
        if (tr.label != "F#") REQUIRE_FALSE(tr.systematic);
    REQUIRE(summary.overTime.size() >= 2);

    // A wrong note (a semitone away) is not an intonation verdict.
    auto wrong = expected;
    wrong[0].midiNote = 63;
    REQUIRE(assessExpected(a, tuning, wrong)[0].judgement.severity == Severity::Uncertain);
}
