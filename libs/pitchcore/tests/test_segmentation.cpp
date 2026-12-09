#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

#include "TestSignals.h"

using namespace pitchcore;
using namespace pitchcore::test;

namespace {

// Mean of the true pitch over the part of [start, end) that a listener would judge (skipping the
// first and last 40 ms).
double truthMean(const SynthResult& s, SampleIndex start, SampleIndex end) {
    const SampleIndex trim = static_cast<SampleIndex>(0.04 * s.sampleRate);
    double sum = 0;
    int n = 0;
    for (SampleIndex i = start + trim; i < end - trim; ++i) {
        const double c = s.truthCents[static_cast<size_t>(i)];
        if (!std::isnan(c)) { sum += c; ++n; }
    }
    return n ? sum / n : NAN;
}

Analysis run(const SynthResult& s, const AnalysisSettings& settings = AnalysisSettings::violin()) {
    return analyze(s.ptrs().data(), static_cast<int>(s.channels.size()), s.numSamples(), s.sampleRate, settings);
}

}  // namespace

TEST_CASE("Legato scale with vibrato: one note per pitch, accurate centres and vibrato", "[segmentation]") {
    const std::vector<double> scale = {6700, 6900, 7100, 7200, 7400, 7600, 7800, 7900};
    const auto notes = legatoLine(scale, 0.4, 6.0, 30.0);
    const auto s = synthViolin(notes, 3.5);
    const auto a = run(s);
    REQUIRE(a.notes.size() == scale.size());
    for (size_t i = 0; i < scale.size(); ++i) {
        const auto& n = a.notes[i];
        INFO("note " << i << " centre " << n.centerCents << " start " << n.start / s.sampleRate);
        REQUIRE(std::abs(n.start / s.sampleRate - notes[i].start) < 0.02);
        // The vibrato centre is what is heard; the played (nominal) pitch is that centre.
        REQUIRE(std::abs(n.centerCents - scale[i]) < 2.0);
        REQUIRE(std::abs(n.driftCents) < 8.0);
        REQUIRE(n.vibratoRateHz > 5.0);
        REQUIRE(n.vibratoRateHz < 7.2);
        REQUIRE(n.correctable);
    }
}

TEST_CASE("Out-of-tune notes are measured, not snapped", "[segmentation]") {
    const std::vector<double> played = {6923, 7088, 7215, 6984};  // +23, -12, +15, -16 cents
    std::vector<SynthNote> notes;
    for (size_t i = 0; i < played.size(); ++i) {
        SynthNote n;
        n.start = 0.1 + i * 0.7;
        n.duration = 0.6;
        n.cents = played[i];
        n.vibratoRate = 5.5;
        n.vibratoDepth = 22.0;
        notes.push_back(n);
    }
    const auto s = synthViolin(notes, 3.0);
    const auto a = run(s);
    REQUIRE(a.notes.size() == played.size());
    for (size_t i = 0; i < played.size(); ++i) {
        INFO("note " << i << " measured " << a.notes[i].centerCents << " played " << played[i]);
        REQUIRE(std::abs(a.notes[i].centerCents - played[i]) < 2.0);
    }
}

TEST_CASE("Wide slow vibrato does not split a note; drift stays one note", "[segmentation]") {
    SynthNote wide;
    wide.start = 0.1;
    wide.duration = 1.5;
    wide.cents = 7300;
    wide.vibratoRate = 5.0;
    wide.vibratoDepth = 50.0;  // 100 cents peak to peak
    SynthNote drift;
    drift.start = 1.8;
    drift.duration = 1.2;
    drift.cents = 7000;
    drift.driftCents = 35.0;  // sags upward 35 cents over the note
    const auto s = synthViolin({wide, drift}, 3.2);
    const auto a = run(s);
    REQUIRE(a.notes.size() == 2);
    REQUIRE(a.notes[0].vibratoDepthCents > 35.0);
    REQUIRE(std::abs(a.notes[1].driftCents - 35.0) < 8.0);
}

TEST_CASE("Vibrato that swings the level steeply does not split a note", "[segmentation]") {
    // Body resonances can turn vibrato into a deep, quick level dip once per cycle, which looks
    // like a bow change frame by frame (it used to split this note into ten). Built by hand so it
    // is the same on every platform: harmonic tone, 6 Hz vibrato of +-25 c, a 10 dB dip at the top
    // of each vibrato cycle.
    const double sr = 48000.0, f0 = 440.0 * std::exp2((7260.0 - 6900.0) / 1200.0), twoPi = 6.283185307179586;
    const SampleIndex n = static_cast<SampleIndex>(1.6 * sr);
    std::vector<float> x(static_cast<size_t>(n), 0.0f);
    double phase = 0.0;
    for (SampleIndex i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / sr;
        phase += twoPi * f0 * std::exp2(25.0 * std::sin(twoPi * 6.0 * t) / 1200.0) / sr;
        const double cycle = std::fmod(t * 6.0 + 0.75, 1.0) - 0.5;  // 0 at the top of the vibrato
        const double db = -10.0 * std::exp(-0.5 * std::pow(cycle / 6.0 / 0.018, 2.0));
        const double env = std::min({1.0, t / 0.05, (1.6 - t) / 0.05});
        double y = 0.0;
        for (int h = 1; h <= 12; ++h) y += std::sin(h * phase) / h;
        x[static_cast<size_t>(i)] = static_cast<float>(0.2 * env * std::pow(10.0, db / 20.0) * y);
    }
    const auto a = analyzeMono(x.data(), n, sr);
    REQUIRE(a.notes.size() == 1);
    REQUIRE(a.notes[0].vibratoDepthCents > 15.0);
}

TEST_CASE("Repeated notes: rests and bow changes separate them", "[segmentation]") {
    std::vector<SynthNote> notes;
    // Detached strokes with short rests.
    for (int i = 0; i < 4; ++i) {
        SynthNote n;
        n.start = 0.1 + i * 0.25;
        n.duration = 0.2;
        n.cents = 7600;
        notes.push_back(n);
    }
    // Bow changes on a sustained pitch: deep level dips with bow noise, no silence.
    for (int i = 0; i < 3; ++i) {
        SynthNote n;
        n.start = 1.3 + i * 0.4;
        n.duration = 0.42;
        n.cents = 7400;
        n.attack = 0.06;
        n.release = 0.06;
        notes.push_back(n);
    }
    ViolinSynthOptions opt;
    opt.bowNoise = 0.05;
    const auto s = synthViolin(notes, 2.6, opt);
    const auto a = run(s);
    REQUIRE(a.notes.size() == notes.size());
}

TEST_CASE("Fast passage without vibrato", "[segmentation]") {
    // Sixteenth notes at 120 bpm (125 ms), diatonic run up and down.
    const std::vector<double> run16 = {7400, 7600, 7800, 7900, 8100, 7900, 7800, 7600, 7400, 7300, 7100, 7300};
    const auto notes = legatoLine(run16, 0.125, 0.0, 0.0, 0.012);
    const auto s = synthViolin(notes, 1.8);
    const auto a = run(s);
    REQUIRE(a.notes.size() == run16.size());
    for (size_t i = 0; i < run16.size(); ++i) {
        INFO("note " << i);
        REQUIRE(std::abs(a.notes[i].centerCents - run16[i]) < 4.0);
    }
}

TEST_CASE("Baroque pitch (A = 415) segments on the player's own grid", "[segmentation]") {
    const double offset = 1200.0 * std::log2(415.0 / 440.0);  // about -101.0 cents
    const double off430 = 1200.0 * std::log2(430.0 / 440.0);  // about -39.8 cents: between ET semitones
    for (double o : {offset, off430}) {
        std::vector<double> line;
        for (double c : {6700.0, 6900.0, 7100.0, 7200.0, 7400.0}) line.push_back(c + o);
        const auto s = synthViolin(legatoLine(line, 0.45, 5.5, 35.0), 2.6);
        const auto a = run(s);
        INFO("offset " << o);
        REQUIRE(a.notes.size() == line.size());
    }
}

TEST_CASE("Splitting and merging notes recomputes their statistics", "[segmentation]") {
    const auto s = synthViolin(legatoLine({6900, 7100}, 0.5, 6.0, 20.0), 1.3);
    auto a = run(s);
    REQUIRE(a.notes.size() == 2);
    const auto first = a.notes[0];
    REQUIRE(mergeWithNext(a, 0));
    REQUIRE(a.notes.size() == 1);
    REQUIRE(a.notes[0].start == first.start);
    REQUIRE(splitNote(a, 0, first.end));
    REQUIRE(a.notes.size() == 2);
    REQUIRE(std::abs(a.notes[0].centerCents - first.centerCents) < 0.01);
    REQUIRE_FALSE(splitNote(a, 0, a.notes[0].start));
}
