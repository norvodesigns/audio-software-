#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

#include "Fixtures.h"

using namespace practicecore;
using namespace testutil;

namespace {

// Share of truth notes whose aligned start is within `tolSec`.
double onsetAccuracy(const Run& r, double tolSec, int pass = -1) {
    int ok = 0, total = 0;
    for (const auto& t : r.perf.truth) {
        if (pass >= 0 && t.pass != pass) continue;
        ++total;
        double best = 1e9;
        for (const auto& pn : r.report.notes) {
            if (pn.scoreNote != t.scoreNote || pn.missed) continue;
            best = std::min(best, std::abs(pn.start / 48000.0 - t.startSec));
        }
        if (best <= tolSec) ++ok;
    }
    return total ? static_cast<double>(ok) / total : 0.0;
}

}  // namespace

TEST_CASE("Follows a straight performance note by note", "[align]") {
    const auto r = analyse(etude(), [](Run& run) {
        perform(run.perf, run.score, 0, range(0, 11), 0.5, 0, PerformOptions{});
    });
    INFO("passes " << r.report.alignment.passes.size());
    REQUIRE(r.report.alignment.passes.size() == 1);
    REQUIRE(r.report.summary.scoreCoverage > 0.97);
    REQUIRE(onsetAccuracy(r, 0.05) > 0.95);
}

TEST_CASE("Follows a practice restart after a pause", "[align][restart]") {
    // Bars 1-6, stop, 2 s of silence, start again from bar 4 and play to the end.
    const auto r = analyse(etude(), [](Run& run) {
        perform(run.perf, run.score, 0, range(0, 5), 0.5, 0, PerformOptions{});
        perform(run.perf, run.score, 0, range(3, 11), run.perf.endSec + 2.0, 1, PerformOptions{});
    });
    const auto& passes = r.report.alignment.passes;
    REQUIRE(passes.size() == 2);
    REQUIRE(passes[1].firstMeasure == 3);
    REQUIRE(passes[1].entry == AlignmentPass::Entry::Restart);
    REQUIRE(onsetAccuracy(r, 0.05) > 0.93);
    REQUIRE(r.report.summary.passes == 2);
}

TEST_CASE("Follows a taken repeat and a skipped one", "[align][repeat]") {
    XScore xs = etude();
    xs.measures[2].repeatStart = true;
    xs.measures[4].repeatEnd = true;
    // Repeat taken: 1 2 3 4 5 3 4 5 6 ...
    const auto taken = analyse(xs, [](Run& run) {
        std::vector<int> order = {0, 1, 2, 3, 4, 2, 3, 4};
        for (int m = 5; m < 12; ++m) order.push_back(m);
        perform(run.perf, run.score, 0, order, 0.5, 0, PerformOptions{});
    });
    REQUIRE(onsetAccuracy(taken, 0.05) > 0.93);
    int visitsOfBar3 = 0;
    for (const auto& pn : taken.report.notes)
        if (pn.scoreNote == 16 && !pn.missed) ++visitsOfBar3;
    REQUIRE(visitsOfBar3 == 2);

    // Repeat skipped (common in practice): 1 2 3 4 5 6 ...
    const auto skipped = analyse(xs, [](Run& run) {
        perform(run.perf, run.score, 0, range(0, 11), 0.5, 0, PerformOptions{});
    });
    REQUIRE(onsetAccuracy(skipped, 0.05) > 0.93);
}

TEST_CASE("Warm-up playing outside the score is not matched to it", "[align][free]") {
    double pieceStart = 0.0;
    const auto r = analyse(etude(), [&](Run& run) {
        // Tuning fifths on the open strings, then a B flat major scale, then the piece.
        double t = 0.3;
        const double fifths[][2] = {{5500, 6200}, {6200, 6900}, {6900, 7600}};
        for (const auto& f : fifths) {
            for (double c : f) {
                SynthNote x;
                x.startSec = t;
                x.durationSec = 1.8;
                x.cents = c + 3.9 - (c == 5500 ? 3.9 : c == 6200 ? 2.0 : c == 7600 ? -2.0 : 0.0);
                x.vibratoDepthCents = 0.0;
                run.perf.synth.push_back(x);
            }
            t += 2.2;
        }
        const double scale[] = {5800, 6000, 6200, 6300, 6500, 6700, 6900, 7000, 6900, 6700, 6500, 6300, 6200, 6000, 5800};
        for (double c : scale) {
            SynthNote x;
            x.startSec = t;
            x.durationSec = 0.45;
            x.cents = c + 3.9;
            run.perf.synth.push_back(x);
            t += 0.5;
        }
        pieceStart = t + 1.5;
        perform(run.perf, run.score, 0, range(0, 11), pieceStart, 0, PerformOptions{});
    });
    REQUIRE(onsetAccuracy(r, 0.05) > 0.93);
    int beforePiece = 0;
    std::string which;
    for (const auto& pn : r.report.notes)
        if (!pn.missed && pn.start / 48000.0 < pieceStart - 0.2) {
            ++beforePiece;
            which += " " + pn.written.name() + "@" + std::to_string(pn.start / 48000.0).substr(0, 5);
        }
    INFO(beforePiece << " notes of the warm-up were placed in the score:" << which);
    REQUIRE(beforePiece <= 5);  // of 21 warm-up notes; the very first tuning note may take the first bar
    REQUIRE_FALSE(r.report.alignment.freePlaying.empty());
}
