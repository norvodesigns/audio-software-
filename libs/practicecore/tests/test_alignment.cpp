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
    const auto r = analyse(etude(), [](Run& run) {
        // Open-string tuning and a G major arpeggio not in the piece, then the piece.
        const double tune[] = {6900, 7600, 6200, 5500, 5900, 6300, 6600, 7100, 7500, 7800};
        double t = 0.3;
        for (double c : tune) {
            SynthNote x;
            x.startSec = t;
            x.durationSec = 0.9;
            x.cents = c + 3.9;
            run.perf.synth.push_back(x);
            t += 1.0;
        }
        perform(run.perf, run.score, 0, range(0, 11), t + 1.5, 0, PerformOptions{});
    });
    REQUIRE(onsetAccuracy(r, 0.05) > 0.93);
    REQUIRE_FALSE(r.report.alignment.freePlaying.empty());
}
