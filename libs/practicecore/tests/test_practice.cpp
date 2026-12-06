#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <random>

#include "Fixtures.h"
#include "practicecore/Report.h"

using namespace practicecore;
using namespace testutil;
using Catch::Approx;

namespace {

PracticeOptions fixedEqual() {
    PracticeOptions o;
    o.style = pitchcore::TargetStyle::Fixed;
    return o;
}

const PerformedNote* findPlayed(const PracticeReport& r, const PlayedNote& t) {
    const PerformedNote* best = nullptr;
    double bestD = 0.08;
    for (const auto& pn : r.notes) {
        if (pn.scoreNote != t.scoreNote || pn.missed) continue;
        const double d = std::abs(pn.start / r.sampleRate - t.startSec);
        if (d < bestD) { bestD = d; best = &pn; }
    }
    return best;
}

double percentile(std::vector<double> v, double p) {
    if (v.empty()) return 1e9;
    std::sort(v.begin(), v.end());
    return v[static_cast<size_t>(std::min<double>(v.size() - 1, std::floor(p * (v.size() - 1) + 0.5)))];
}

}  // namespace

TEST_CASE("Measures planted intonation errors to within a few cents", "[practice][accuracy]") {
    std::mt19937 rng(11);
    std::normal_distribution<double> g(0.0, 9.0);
    std::vector<double> plant(200);
    for (auto& p : plant) p = std::clamp(g(rng), -30.0, 30.0);
    const auto r = analyse(etude(), [&](Run& run) {
        perform(run.perf, run.score, 0, range(0, 11), 0.5, 0, PerformOptions{},
                [&](const ScoreNote& sn, int) { return plant[static_cast<size_t>(sn.index)]; });
    }, fixedEqual());
    std::vector<double> err;
    int found = 0;
    for (const auto& t : r.perf.truth) {
        const auto* pn = findPlayed(r.report, t);
        if (!pn || !pn->measured) continue;
        ++found;
        err.push_back(std::abs(pn->absoluteDeviationCents - t.planted));
    }
    INFO("median " << percentile(err, 0.5) << " c, 90th " << percentile(err, 0.9) << " c, n " << err.size());
    REQUIRE(found >= static_cast<int>(r.perf.truth.size()) - 2);
    REQUIRE(percentile(err, 0.5) < 2.0);
    REQUIRE(percentile(err, 0.9) < 4.0);
}

TEST_CASE("Finds F sharps that are sharp on page 2 only", "[practice][findings]") {
    std::mt19937 rng(5);
    std::normal_distribution<double> g(0.0, 2.5);
    const auto r = analyse(etude(), [&](Run& run) {
        perform(run.perf, run.score, 0, range(0, 11), 0.5, 0, PerformOptions{}, [&](const ScoreNote& sn, int) {
            double c = g(rng);
            if (sn.written.pitchClassName() == "F#" && sn.measure >= 6) c += 16.0;
            return c;
        });
    }, fixedEqual());
    const Finding* f = nullptr;
    for (const auto& x : r.report.findings)
        if (x.kind.rfind("pitch-class", 0) == 0 && x.scope.find("F#") != std::string::npos) { f = &x; break; }
    std::string all;
    for (const auto& x : r.report.findings) all += "[" + x.kind + "] " + x.title + " | " + x.evidence + "\n";
    INFO(all);
    REQUIRE(f != nullptr);
    REQUIRE(f->kind == "pitch-class-local");
    REQUIRE(f->title.find("F sharps") != std::string::npos);
    REQUIRE(f->title.find("sharp") != std::string::npos);
    REQUIRE(f->title.find("page 2") != std::string::npos);
    REQUIRE(f->meanCents == Approx(16.0).margin(4.0));
    REQUIRE(f->loopFromMeasure >= 6);
    // The page-1 F sharps are in tune.
    for (const auto& pn : r.report.notes)
        if (pn.written.pitchClassName() == "F#" && pn.measure < 6 && pn.judged())
            REQUIRE(pn.severity != pitchcore::Severity::ClearlyOut);
}

TEST_CASE("A different tuning A is reported once, not as errors", "[practice][reference]") {
    PerformOptions po;
    po.referenceHz = 444.0;
    const auto r = analyse(etude(), [&](Run& run) {
        perform(run.perf, run.score, 0, range(0, 11), 0.5, 0, po);
    }, fixedEqual());
    REQUIRE(r.report.summary.estimatedReferenceHz == Approx(444.0).margin(0.8));
    REQUIRE(r.report.summary.shareWithin10 > 0.95);
    for (const auto& f : r.report.findings) REQUIRE(f.kind.rfind("pitch-class", 0) != 0);
    bool offset = false;
    for (const auto& f : r.report.findings) offset |= f.kind == "global-offset";
    REQUIRE(offset);
}

TEST_CASE("Context targets follow key and scale degree, not equal temperament", "[practice][targets]") {
    // Played in equal temperament at A=441: in D major the context model wants F# and C# higher
    // (Pythagorean / leading tone) and G lower, so those come out flat / sharp respectively.
    const auto r = analyse(etude(), [&](Run& run) {
        perform(run.perf, run.score, 0, range(0, 11), 0.5, 0, PerformOptions{});
    });
    auto meanOffset = [&](const char* pc) {
        double s = 0;
        int k = 0;
        for (const auto& pn : r.report.notes)
            if (pn.written.pitchClassName() == pc && !pn.missed) { s += pn.targetCents - pn.equalCents; ++k; }
        return k ? s / k : 0.0;
    };
    // equalCents already includes the A=441 reference.
    INFO("F# " << meanOffset("F#") << ", C# " << meanOffset("C#") << ", G " << meanOffset("G") << ", A " << meanOffset("A"));
    REQUIRE(meanOffset("F#") > 3.0);
    REQUIRE(meanOffset("C#") > 5.0);
    REQUIRE(meanOffset("G") < -2.0);
    REQUIRE(std::abs(meanOffset("A")) < 1.5);
}

TEST_CASE("Double stops are measured per voice", "[practice][doublestops]") {
    XScore xs;
    xs.fifths = 2;
    xs.tempo = 72;
    const char* lower[] = {"D4", "A4", "G4", "F#4", "E4", "D4", "A4", "D4"};
    const char* upper[] = {"F#4", "C#5", "B4", "D5", "C#5", "B4", "F#5", "A4"};
    for (int b = 0; b < 4; ++b) {
        XMeasure m;
        for (int k = 0; k < 2; ++k) {
            const int i = b * 2 + k;
            m.notes.push_back(n(lower[i], 4));
            XNote u = n(upper[i], 4);
            u.chord = true;
            m.notes.push_back(u);
        }
        xs.measures.push_back(m);
    }
    const auto r = analyse(xs, [&](Run& run) {
        perform(run.perf, run.score, 0, range(0, 3), 0.5, 0, PerformOptions{},
                [&](const ScoreNote& sn, int) { return sn.sounding.midi() == 61 || sn.sounding.midi() == 73 ? 14.0 : 0.0; });
    }, fixedEqual());
    int checked = 0;
    for (const auto& t : r.perf.truth) {
        const auto* pn = findPlayed(r.report, t);
        if (!pn) {
            for (const auto& x : r.report.notes)
                if (x.scoreNote == t.scoreNote)
                    UNSCOPED_INFO("note " << t.scoreNote << " truth " << t.startSec << " got " << x.start / 48000.0 << " missed " << x.missed);
        }
        REQUIRE(pn != nullptr);
        REQUIRE(pn->doubleStop);
        if (!pn->measured) continue;
        INFO(pn->written.name() << " planted " << t.planted << " measured " << pn->absoluteDeviationCents);
        REQUIRE(pn->absoluteDeviationCents == Approx(t.planted).margin(4.0));
        ++checked;
    }
    REQUIRE(checked >= 14);
}

TEST_CASE("A wrong note is reported as a wrong note, not as out of tune", "[practice][wrong]") {
    const auto r = analyse(etude(), [&](Run& run) {
        perform(run.perf, run.score, 0, range(0, 11), 0.5, 0, PerformOptions{},
                [&](const ScoreNote& sn, int) { return sn.index == 34 ? 100.0 : 0.0; });  // bar 5, 3rd note E5 -> F5
    }, fixedEqual());
    const PerformedNote* wrong = nullptr;
    for (const auto& pn : r.report.notes)
        if (pn.scoreNote == 34) wrong = &pn;
    REQUIRE(wrong != nullptr);
    INFO("measured " << wrong->measured << " cents " << wrong->measuredCents << " expected " << wrong->equalCents
         << " conf " << wrong->confidence << " align " << wrong->alignConfidence << " dur " << wrong->durationSeconds
         << " severity " << pitchcore::severityId(wrong->severity));
    REQUIRE(wrong->wrongNote);
    REQUIRE(wrong->playedMidi == 77);
    REQUIRE_FALSE(wrong->judged());
    REQUIRE(r.report.summary.wrongNotes == 1);
}

TEST_CASE("Pitch suggestions carry direction and shift for the arrows", "[practice][suggestions]") {
    const auto r = analyse(etude(), [&](Run& run) {
        perform(run.perf, run.score, 0, range(0, 11), 0.5, 0, PerformOptions{},
                [&](const ScoreNote& sn, int) { return sn.index % 5 == 0 ? 25.0 : (sn.index % 7 == 0 ? -25.0 : 0.0); });
    }, fixedEqual());
    const auto s = pitchSuggestions(r.report);
    REQUIRE(s.size() > 80);
    for (size_t i = 1; i < s.size(); ++i) REQUIRE(s[i].start >= s[i - 1].start);
    int sharp = 0, flat = 0;
    for (const auto& x : s) {
        if (x.severity == pitchcore::Severity::ClearlyOut) {
            REQUIRE(x.direction == (x.deviationCents > 0 ? 1 : -1));
            REQUIRE(x.suggestedShiftCents == Approx(-x.deviationCents).margin(0.01));
            (x.direction > 0 ? sharp : flat)++;
        }
    }
    REQUIRE(sharp >= 15);
    REQUIRE(flat >= 8);
}
