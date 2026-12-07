// Double stops, strings left ringing and reverb: the analysis must report two-note sounds as
// double stops (left alone by default correction; test_double_stops.cpp moves them) and must not
// mistake a single note in a live room for one.
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <vector>

#include "Quality.h"
#include "TestEdits.h"
#include "TestSignals.h"

using namespace pitchcore;
using namespace pitchcore::test;

namespace {

SynthNote note(double start, double duration, double cents) {
    SynthNote n;
    n.start = start;
    n.duration = duration;
    n.cents = cents;
    n.vibratoRate = 5.5;
    n.vibratoDepth = 15.0;
    return n;
}

/// Single note, double stop (lower + upper), single note. The synth is monophonic per line, so the
/// double stop is the sum of two lines (two strings).
SynthResult withDoubleStop(double lower, double upper) {
    ViolinSynthOptions o;
    o.reverbMix = 0.15;
    auto s = synthViolin({note(0.1, 0.5, 7120), note(0.62, 0.8, lower), note(1.44, 0.5, 7180)}, 2.2, o);
    o.seed += 11;
    const auto second = synthViolin({note(0.62, 0.8, upper)}, 2.2, o);
    for (size_t i = 0; i < s.channels[0].size(); ++i) s.channels[0][i] += second.channels[0][i];
    return s;
}

}  // namespace

TEST_CASE("Double stops are detected with both pitches", "[polyphony]") {
    // Fifths (incl. the open D and A strings, whose common period is below the violin range),
    // a fourth, a sixth and a third.
    const double pairs[][2] = {{6700, 7402}, {6200, 6902}, {6900, 7400}, {6600, 7486}, {7600, 7986}};
    for (const auto& p : pairs) {
        INFO("double stop " << p[0] << " + " << p[1]);
        const auto s = withDoubleStop(p[0], p[1]);
        const auto a = analyzeMono(s.channels[0].data(), s.numSamples(), s.sampleRate);
        REQUIRE(a.notes.size() == 3);
        REQUIRE_FALSE(a.notes[0].isDoubleStop());
        REQUIRE_FALSE(a.notes[2].isDoubleStop());
        REQUIRE(a.notes[0].correctable);
        const Note& d = a.notes[1];
        REQUIRE(d.isDoubleStop());
        REQUIRE_FALSE(d.correctable);
        // The whole double stop, not just its start (the tracker can lose an open-string fifth).
        REQUIRE(d.length() > 0.7 * s.sampleRate);
        const double lo = std::min(d.centerCents, d.secondCents), hi = std::max(d.centerCents, d.secondCents);
        REQUIRE(std::abs(lo - p[0]) < 12.0);
        REQUIRE(std::abs(hi - p[1]) < 12.0);
    }
}

TEST_CASE("Default correction leaves a double stop alone; an explicit target still applies", "[polyphony]") {
    const auto s = withDoubleStop(6700, 7402);
    const auto a = analyzeMono(s.channels[0].data(), s.numSamples(), s.sampleRate);
    REQUIRE(a.notes.size() == 3);
    REQUIRE(a.notes[1].isDoubleStop());
    PitchEdit edit = equalTemperedEdit();
    const auto curve = buildCorrectionCurve(a, edit);
    REQUIRE_FALSE(curve.notes[1].corrected);
    // The outer notes are corrected (they are 20 c off); the double stop's middle is untouched.
    REQUIRE(curve.notes[0].corrected);
    const size_t mid = static_cast<size_t>((a.notes[1].start + a.notes[1].end) / 2 / a.hopSize);
    for (size_t t = mid - 20; t < mid + 20; ++t) REQUIRE(curve.shiftCents[t] == 0.0f);
    // In the audio the double stop is the source itself, at most delayed by a fraction of a period.
    std::vector<float> out(s.channels[0].size());
    const float* in[1] = {s.channels[0].data()};
    float* dst[1] = {out.data()};
    render(in, 1, a, curve, 0, a.numSamples, dst);
    const SampleIndex q = (a.notes[1].end - a.notes[1].start) / 4;
    const auto same = quality::unchangedAfterDelay(s.channels[0], out, a.notes[1].start + q, a.notes[1].end - q);
    INFO("delay " << same.delaySamples << " samples, residual " << same.residualDb << " dB");
    REQUIRE(same.residualDb < -45.0);
    REQUIRE(std::abs(same.delaySamples) < 0.002 * s.sampleRate);

    NoteEdit e;
    e.start = a.notes[1].start;
    e.end = a.notes[1].end;
    e.targetCents = a.notes[1].centerCents - 10.0;
    edit.noteEdits.push_back(e);
    const auto withTarget = buildCorrectionCurve(a, edit);
    REQUIRE(withTarget.notes[1].corrected);
    // The target moves only the note it names (the other string keeps its pitch), and not through
    // the pitch-synchronous path, which would move both.
    REQUIRE(withTarget.notes[1].doubleStop);
    REQUIRE(withTarget.shiftCents[mid] == 0.0f);
    REQUIRE(std::abs(withTarget.doubleStopMainCents[mid] + 10.0f) < 0.5f);
    REQUIRE(withTarget.doubleStopSecondCents[mid] == 0.0f);
}

TEST_CASE("Single notes in a reverberant hall are not double stops, and keep their octave", "[polyphony]") {
    ViolinSynthOptions hall;
    hall.reverbMix = 0.35;
    hall.reverbSeconds = 2.2;
    const std::vector<double> line = {7100, 7300, 7500, 7600, 7800, 7600, 7500, 7300, 7100, 7000};
    const auto s = synthViolin(legatoLine(line, 0.11, 6.0, 8.0, 0.012), 1.8, hall);
    const auto a = analyzeMono(s.channels[0].data(), s.numSamples(), s.sampleRate);
    REQUIRE(a.notes.size() >= line.size());
    for (size_t i = 0; i < line.size(); ++i) {
        INFO("note " << i);
        REQUIRE_FALSE(a.notes[i].isDoubleStop());
        // The top note used to be tracked a twelfth low (common period with the ringing B4).
        REQUIRE(std::abs(a.notes[i].centerCents - line[i]) < 20.0);
    }
}

TEST_CASE("Double-stop marks survive splitting and merging notes", "[polyphony]") {
    const auto s = withDoubleStop(6900, 7400);
    auto a = analyzeMono(s.channels[0].data(), s.numSamples(), s.sampleRate);
    REQUIRE(a.notes.size() == 3);
    REQUIRE(a.notes[1].isDoubleStop());
    const SampleIndex mid = (a.notes[1].start + a.notes[1].end) / 2;
    REQUIRE(splitNote(a, 1, mid));
    REQUIRE(a.notes[1].isDoubleStop());
    REQUIRE(a.notes[2].isDoubleStop());
    REQUIRE(mergeWithNext(a, 1));
    REQUIRE(a.notes[1].isDoubleStop());
    REQUIRE_FALSE(a.notes[0].isDoubleStop());
}
