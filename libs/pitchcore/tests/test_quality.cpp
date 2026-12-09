// Listening-quality guarantees for the hard cases of string playing: heavy vibrato corrected by a
// lot, neighbouring notes edited one at a time (fast passages, slurs, trills, grace notes, repeated
// notes on a bow change). Measured objectively by re-analysing the render (tools/Quality.h); the
// same scenarios run with full reports in tools/pitchcore_bench.cpp.
#include <catch2/catch_test_macros.hpp>

#include <cmath>

#include "Quality.h"
#include "TestSignals.h"

using namespace pitchcore;
using namespace pitchcore::test;

namespace {

struct Run {
    Analysis before, after;
    CorrectionCurve curve;
    std::vector<float> source, render;
};

Run correct(const SynthResult& s, const Analysis& a, const PitchEdit& edit) {
    Run r;
    r.before = a;
    r.curve = buildCorrectionCurve(a, edit);
    r.source = s.channels[0];
    r.render.assign(r.source.size(), 0.0f);
    const float* in[1] = {r.source.data()};
    float* out[1] = {r.render.data()};
    render(in, 1, a, r.curve, 0, a.numSamples, out);
    r.after = analyzeMono(r.render.data(), static_cast<SampleIndex>(r.render.size()), s.sampleRate);
    return r;
}

/// Only the explicit per-note edit moves anything.
PitchEdit moveOne(const Note& n, double cents) {
    PitchEdit e;
    e.settings.amount = 0.0;
    NoteEdit ne;
    ne.start = n.start;
    ne.end = n.end;
    ne.targetCents = n.centerCents + cents;
    ne.amount = 1.0;
    e.noteEdits.push_back(ne);
    return e;
}

/// Median pitch of the middle half of a note's span.
double centreIn(const Analysis& a, const Note& n) {
    std::vector<double> v;
    const SampleIndex trim = (n.end - n.start) / 4;
    for (size_t t = 0; t < a.frames.size(); ++t) {
        const SampleIndex c = a.frameCenter(t);
        if (c < n.start + trim || c >= n.end - trim) continue;
        const double p = a.frameCents(t);
        if (!std::isnan(p)) v.push_back(p);
    }
    return v.empty() ? NAN : median(v);
}

ViolinSynthOptions room() {
    ViolinSynthOptions o;
    o.reverbMix = 0.15;
    return o;
}

/// Edit one note of a line and check that only that note moves, by the requested amount.
void requireIsolatedEdit(const SynthResult& s, size_t expectedNotes, size_t edited, double cents) {
    const auto a = analyzeMono(s.channels[0].data(), s.numSamples(), s.sampleRate);
    REQUIRE(a.notes.size() == expectedNotes);
    const auto r = correct(s, a, moveOne(a.notes[edited], cents));
    const auto iso = quality::editIsolation(a, r.curve, static_cast<int>(edited), cents);
    INFO("neighbour max shift " << iso.neighbourMaxShift << " c, edited min fraction " << iso.editedMinFraction);
    for (size_t k = edited - 1; k <= edited + 1; ++k) {
        const double moved = centreIn(r.after, a.notes[k]) - centreIn(a, a.notes[k]);
        INFO("note " << k << " moved " << moved);
        REQUIRE(std::abs(moved - (k == edited ? cents : 0.0)) < 2.0);
    }
    REQUIRE(quality::worstHighBandBurstDb(r.source, r.render, s.sampleRate) < 6.0);
}

}  // namespace

TEST_CASE("Strong correction of heavy vibrato keeps its rate, depth and shape", "[quality]") {
    SynthNote n;
    n.start = 0.1;
    n.duration = 1.1;
    n.cents = 7100;
    n.vibratoRate = 6.0;
    n.vibratoDepth = 45.0;
    const auto s = synthViolin({n}, 1.4, room());
    const auto a = analyzeMono(s.channels[0].data(), s.numSamples(), s.sampleRate);
    REQUIRE(a.notes.size() == 1);
    for (double shift : {-60.0, 100.0}) {
        const auto r = correct(s, a, moveOne(a.notes[0], shift));
        const auto f = quality::noteFidelity(a, r.after, a.notes[0].start, a.notes[0].end, shift, r.source, r.render);
        INFO("shift " << shift << ": error " << f.shiftError << " warble " << f.warbleCents << " depth x" << f.depthRatio
                      << " shape r " << f.shapeCorrelation << " timbre " << f.timbreChangeDb << " dB");
        REQUIRE(f.valid);
        REQUIRE(std::abs(f.shiftError) < 1.5);
        REQUIRE(f.warbleCents < 4.5);
        REQUIRE(std::abs(f.depthRatio - 1.0) < 0.06);
        REQUIRE(f.shapeCorrelation > 0.98);
        REQUIRE(std::abs(f.aperiodicityChange) < 0.03);
    }
}

TEST_CASE("One note of a fast legato passage can be moved without touching its neighbours", "[quality]") {
    const std::vector<double> line = {6900, 7100, 7300, 7200, 7400, 7600, 7400, 7300, 7100, 7200};
    const auto s = synthViolin(legatoLine(line, 0.11, 6.0, 6.0, 0.012), 1.5, room());
    const auto a = analyzeMono(s.channels[0].data(), s.numSamples(), s.sampleRate);
    REQUIRE(a.notes.size() >= line.size());
    requireIsolatedEdit(s, a.notes.size(), 5, 40.0);
}

TEST_CASE("Slurred notes with continuous heavy vibrato are edited one at a time", "[quality]") {
    const auto s = synthViolin(legatoLine({7100, 7300, 7400, 7300, 7100}, 0.35, 5.8, 28.0, 0.04), 2.1, room());
    requireIsolatedEdit(s, 5, 2, 50.0);
}

TEST_CASE("Trill notes are separate notes that can be edited one by one", "[quality]") {
    std::vector<double> trill;
    for (int i = 0; i < 14; ++i) trill.push_back(i % 2 ? 7300 : 7200);
    const auto s = synthViolin(legatoLine(trill, 0.065, 0.0, 0.0, 0.008), 1.3, room());
    requireIsolatedEdit(s, 14, 7, 40.0);
}

TEST_CASE("A grace note stays put when the note it leads into is corrected", "[quality]") {
    std::vector<SynthNote> v = legatoLine({7400, 7200, 7100}, 0.6, 5.5, 20.0, 0.015);
    v[0].duration = 0.045;
    v[0].vibratoDepth = 0.0;
    for (size_t i = 1; i < v.size(); ++i) v[i].start = v[i - 1].start + v[i - 1].duration;
    requireIsolatedEdit(synthViolin(v, 1.6, room()), 3, 1, 40.0);
}

TEST_CASE("Repeated notes on bow changes are separate notes", "[quality]") {
    std::vector<SynthNote> v;
    for (int i = 0; i < 4; ++i) {
        SynthNote n;
        n.start = 0.1 + i * 0.27;
        n.duration = 0.26;
        n.cents = 7100;
        n.vibratoRate = 5.5;
        n.vibratoDepth = 15.0;
        n.attack = 0.02;
        n.release = 0.02;
        v.push_back(n);
    }
    requireIsolatedEdit(synthViolin(v, 1.4, room()), 4, 1, 40.0);
}
