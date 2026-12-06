// Shared fixtures for the practice tests: a 12-bar D major etude and an analyse helper.
#pragma once

#include <catch2/catch_test_macros.hpp>

#include <functional>

#include "Synth.h"
#include "practicecore/MusicXml.h"
#include "practicecore/Practice.h"

namespace testutil {

using namespace practicecore;

// 12 bars in D major, quarter and eighth notes, page break before bar 7.
inline XScore etude() {
    XScore s;
    s.fifths = 2;
    s.tempo = 100;
    const char* bars[12][8] = {
        {"D4", "E4", "F#4", "G4", "A4", "B4", "C#5", "D5"},
        {"E5", "F#5", "G5", "A5", "B5", "A5", "G5", "F#5"},
        {"E5", "D5", "C#5", "B4", "A4", "G4", "F#4", "E4"},
        {"D4", "F#4", "A4", "D5", "F#5", "A5", "F#5", "D5"},
        {"A4", "C#5", "E5", "A5", "G5", "E5", "C#5", "A4"},
        {"B4", "D5", "F#5", "B5", "A5", "F#5", "D5", "B4"},
        {"G4", "B4", "D5", "G5", "F#5", "D5", "B4", "G4"},
        {"A4", "B4", "C#5", "D5", "E5", "F#5", "G#5", "A5"},
        {"B5", "G#5", "E5", "D5", "C#5", "B4", "A4", "G4"},
        {"F#4", "A4", "D5", "F#5", "E5", "C#5", "A4", "E4"},
        {"D4", "A4", "F#5", "A5", "D6", "A5", "F#5", "D5"},
        {"E5", "C#5", "A4", "E4", "D4", nullptr, nullptr, nullptr},
    };
    for (int b = 0; b < 12; ++b) {
        XMeasure m;
        m.newPage = b == 6;
        for (int k = 0; k < 8 && bars[b][k]; ++k) m.notes.push_back(n(bars[b][k], 1));
        if (b == 11) m.notes.back().duration = 4;
        s.measures.push_back(m);
    }
    return s;
}

inline std::vector<int> range(int a, int b) {
    std::vector<int> v;
    for (int i = a; i <= b; ++i) v.push_back(i);
    return v;
}

struct Run {
    Score score;
    Performance perf;
    PracticeReport report;
};

inline Run analyse(const XScore& xs, const std::function<void(Run&)>& play, PracticeOptions opt = {},
                   SynthOptions synth = {}) {
    Run r;
    auto imp = importMusicXml(toMusicXml(xs));
    REQUIRE(imp.ok);
    r.score = std::move(imp.score);
    play(r);
    const auto audio = renderViolin(r.perf.synth, r.perf.endSec + 1.0, synth);
    const float* ch = audio.data();
    r.report = analysePractice(&ch, 1, static_cast<pitchcore::SampleIndex>(audio.size()), 48000.0, r.score, opt);
    return r;
}

}  // namespace testutil
