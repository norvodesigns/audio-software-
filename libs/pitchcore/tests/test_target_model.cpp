#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cmath>
#include <random>

#include "pitchcore/TargetModel.h"

using namespace pitchcore;
using Catch::Approx;

namespace {

constexpr double kSr = 48000.0;
const double kRef441 = 1200.0 * std::log2(441.0 / 440.0);  // +3.93 c

ContextNote note(int midi, Spelling sp, double startSec, double durSec, int voice = 0, double weight = -1.0) {
    ContextNote n;
    n.midi = midi;
    n.spelling = sp;
    n.start = static_cast<SampleIndex>(startSec * kSr);
    n.end = static_cast<SampleIndex>((startSec + durSec) * kSr);
    n.voice = voice;
    n.weight = weight >= 0 ? weight : durSec;
    return n;
}

TargetContext context(const char tonicLetter, int acc, bool minor = false) {
    TargetContext c;
    c.sampleRate = kSr;
    c.referenceHz = 441.0;
    c.keys.push_back(KeyContext{{tonicLetter, acc}, minor});
    return c;
}

// D major scale up and down, one note per 0.4 s.
std::vector<ContextNote> dMajorScale() {
    const int midi[] = {62, 64, 66, 67, 69, 71, 73, 74, 73, 71, 69, 67, 66, 64, 62};
    const Spelling sp[] = {{'D', 0}, {'E', 0}, {'F', 1}, {'G', 0}, {'A', 0}, {'B', 0}, {'C', 1}, {'D', 0},
                           {'C', 1}, {'B', 0}, {'A', 0}, {'G', 0}, {'F', 1}, {'E', 0}, {'D', 0}};
    std::vector<ContextNote> v;
    for (int i = 0; i < 15; ++i) v.push_back(note(midi[i], sp[i], 0.4 * i, 0.38));
    return v;
}

}  // namespace

TEST_CASE("Fixed equal temperament honours the 441 reference", "[target]") {
    auto ctx = context('C', 0);
    ctx.style = TargetStyle::Fixed;
    ctx.fixedTuning = Tuning::equal(440.0);
    const auto t = contextTargetCents({note(69, {'A', 0}, 0, 1), note(60, {'C', 0}, 1, 1)}, ctx);
    REQUIRE(t[0] == Approx(6900.0 + kRef441).margin(1e-6));
    REQUIRE(t[1] == Approx(6000.0 + kRef441).margin(1e-6));
}

TEST_CASE("Open strings sit at pure fifths from A=441", "[target]") {
    auto ctx = context('D', 0);
    std::vector<ContextNote> v = {note(55, {'G', 0}, 0, 1), note(62, {'D', 0}, 1.1, 1), note(69, {'A', 0}, 2.2, 1),
                                  note(76, {'E', 0}, 3.3, 1)};
    for (auto& n : v) n.openString = 1.0f;
    const auto t = contextTargets(v, ctx);
    const double fifth = 1200.0 * std::log2(1.5);
    REQUIRE(t[2].cents == Approx(6900.0 + kRef441).margin(0.05));
    REQUIRE(t[1].cents == Approx(t[2].cents - fifth).margin(0.05));
    REQUIRE(t[0].cents == Approx(t[1].cents - fifth).margin(0.05));
    REQUIRE(t[3].cents == Approx(t[2].cents + fifth - 1200.0 + 1200.0).margin(0.05));
    REQUIRE((t[0].reasons & ReasonOpenString) != 0);
}

TEST_CASE("Melodic line: sharps high, leading tone leans to the tonic", "[target]") {
    const auto v = dMajorScale();
    const auto t = contextTargets(v, context('D', 0));
    // F# and C# sit above equal temperament (Pythagorean thirds/sevenths), G below.
    REQUIRE(t[2].cents - t[2].equalCents > 3.0);
    REQUIRE(t[6].cents - t[6].equalCents > 5.0);
    REQUIRE(t[3].cents - t[3].equalCents < 0.0);
    // Leading tone to tonic is a narrow semitone (< 90 c), and flagged.
    const double semitone = t[7].cents - t[6].cents;
    REQUIRE(semitone < 90.0);
    REQUIRE(semitone > 80.0);
    REQUIRE((t[6].reasons & ReasonLeadingTone) != 0);
    REQUIRE(t[6].scaleDegree == 7);
    REQUIRE(t[0].scaleDegree == 1);
    // Whole steps stay close to 204 c.
    REQUIRE(t[1].cents - t[0].cents == Approx(203.9).margin(3.0));
}

TEST_CASE("Double stop thirds are just, melodic thirds are wide", "[target]") {
    auto ctx = context('D', 0);
    // D4 (open) + F#4 sounding together.
    std::vector<ContextNote> ds = {note(62, {'D', 0}, 0, 1.0, 1), note(66, {'F', 1}, 0, 1.0, 0)};
    ds[0].openString = 1.0f;
    const auto t = contextTargets(ds, ctx);
    REQUIRE(t[1].cents - t[0].cents == Approx(386.3).margin(1.5));
    REQUIRE((t[1].reasons & ReasonHarmonic) != 0);
    // The same F# alone in a melody sits well above that (Pythagorean side).
    const auto mel = contextTargets(dMajorScale(), ctx);
    REQUIRE(mel[2].cents - t[1].cents > 12.0);
}

TEST_CASE("Enharmonic spelling changes the target", "[target]") {
    auto ctx = context('C', 0);
    const auto a = contextTargets({note(66, {'F', 1}, 0, 0.5), note(67, {'G', 0}, 0.5, 0.5)}, ctx);
    const auto b = contextTargets({note(66, {'G', -1}, 0, 0.5), note(65, {'F', 0}, 0.5, 0.5)}, ctx);
    REQUIRE(a[0].cents > b[0].cents + 15.0);
}

TEST_CASE("Piano mode pulls toward equal temperament", "[target]") {
    auto ctx = context('D', 0);
    const auto solo = contextTargets(dMajorScale(), ctx);
    ctx.withPiano = true;
    const auto piano = contextTargets(dMajorScale(), ctx);
    REQUIRE(std::abs(piano[6].cents - piano[6].equalCents) < std::abs(solo[6].cents - solo[6].equalCents));
}

TEST_CASE("Relative deviation: consistent player tuned to A=443 is in tune", "[target]") {
    auto v = dMajorScale();
    auto ctx = context('D', 0);
    const auto targets = contextTargetCents(v, ctx);
    const double offset443 = 1200.0 * std::log2(443.0 / 441.0);
    for (size_t i = 0; i < v.size(); ++i) v[i].measuredCents = targets[i] + offset443;
    v[9].measuredCents += 20.0;  // one sharp B
    const auto r = relativeDeviation(v, targets, kSr);
    for (size_t i = 0; i < v.size(); ++i) {
        REQUIRE(r[i].valid);
        if (i == 9) continue;
        REQUIRE(std::abs(r[i].deviationCents) < 3.0);
        REQUIRE(r[i].referenceCents == Approx(offset443).margin(2.5));
    }
    REQUIRE(r[9].deviationCents == Approx(20.0).margin(3.0));
    REQUIRE(r[9].absoluteDeviationCents == Approx(20.0 + offset443).margin(1e-9));
}

TEST_CASE("Relative deviation follows slow drift but not single errors", "[target]") {
    std::vector<ContextNote> v;
    std::vector<double> targets;
    std::mt19937 rng(7);
    std::normal_distribution<double> noise(0.0, 2.0);
    for (int i = 0; i < 240; ++i) {  // 60 s of quarter-second notes drifting 0 -> +15 c
        auto n = note(69 + (i % 5), {}, 0.25 * i, 0.24);
        n.measuredCents = 6900.0 + 100.0 * (i % 5) + 15.0 * i / 240.0 + noise(rng);
        v.push_back(n);
        targets.push_back(6900.0 + 100.0 * (i % 5));
    }
    v[120].measuredCents += 25.0;
    const auto r = relativeDeviation(v, targets, kSr);
    REQUIRE(r[230].referenceCents == Approx(15.0 * 230 / 240.0).margin(3.0));
    REQUIRE(r[120].deviationCents == Approx(25.0).margin(4.0));
    int big = 0;
    for (size_t i = 0; i < v.size(); ++i)
        if (i != 120 && std::abs(r[i].deviationCents) > 8.0) ++big;
    REQUIRE(big == 0);
}

TEST_CASE("Open strings anchor the player's reference", "[target]") {
    // Stopped notes all 10 c sharp, open A in tune: the stopped notes should read sharp.
    auto ctx = context('D', 0);
    std::vector<ContextNote> v;
    for (int i = 0; i < 12; ++i) {
        const bool open = i % 4 == 0;
        auto n = open ? note(69, {'A', 0}, 0.5 * i, 0.45) : note(71, {'B', 0}, 0.5 * i, 0.45);
        n.openString = open ? 1.0f : 0.0f;
        v.push_back(n);
    }
    const auto targets = contextTargetCents(v, ctx);
    for (size_t i = 0; i < v.size(); ++i) v[i].measuredCents = targets[i] + (v[i].openString > 0 ? 0.0 : 10.0);
    const auto r = relativeDeviation(v, targets, kSr);
    double stopped = 0;
    int ns = 0;
    for (size_t i = 0; i < v.size(); ++i)
        if (v[i].openString == 0) { stopped += r[i].deviationCents; ++ns; }
    REQUIRE(stopped / ns > 5.0);
}

TEST_CASE("Key estimation and spelling", "[target][key]") {
    const auto v = dMajorScale();
    std::vector<int> midi;
    std::vector<double> w;
    for (const auto& n : v) { midi.push_back(n.midi); w.push_back(1.0); }
    const auto k = estimateKey(midi, w);
    REQUIRE(k.key.tonic.letter == 'D');
    REQUIRE(k.key.tonic.accidental == 0);
    REQUIRE_FALSE(k.key.minor);

    // A harmonic minor: A B C D E F G# A
    const int am[] = {57, 59, 60, 62, 64, 65, 68, 69, 68, 69, 64, 60, 57, 64, 57};
    std::vector<int> am2(std::begin(am), std::end(am));
    const auto ka = estimateKey(am2, std::vector<double>(am2.size(), 1.0));
    REQUIRE(ka.key.tonic.letter == 'A');
    REQUIRE(ka.key.minor);

    // Spelling: pitch class 6 in D major is F#, pitch class 10 in F major is Bb,
    // a raised 4th resolving up in D major is G#, a lowered 7th falling in C major is Bb.
    std::vector<KeyContext> keys = {{{'D', 0}, false}, {{'F', 0}, false}, {{'C', 0}, false}};
    std::vector<ContextNote> s = {note(66, {}, 0, 0.5), note(70, {}, 1, 0.5, 1), note(68, {}, 2, 0.5, 2),
                                  note(69, {}, 2.5, 0.5, 2), note(70, {}, 3, 0.5, 3), note(69, {}, 3.5, 0.5, 3)};
    s[1].keyIndex = 1;
    s[4].keyIndex = 2;
    s[5].keyIndex = 2;
    spellNotes(s, keys);
    REQUIRE(s[0].spelling.name() == "F#");
    REQUIRE(s[1].spelling.name() == "Bb");
    REQUIRE(s[2].spelling.name() == "G#");
    REQUIRE(s[4].spelling.name() == "Bb");
}

TEST_CASE("Chromatic notes avoid double accidentals unless the key needs them", "[target][spelling]") {
    // Regressions from real recordings (BWV 1002 Double): in an F# major region, E, D and G naturals
    // that do not resolve by step were spelled D##, C## and F##.
    std::vector<KeyContext> keys = {{{'F', 1}, false}, {{'G', 1}, true}};
    std::vector<ContextNote> s = {
        note(66, {}, 0.0, 0.3), note(76, {}, 0.3, 0.3), note(73, {}, 0.6, 0.3),   // F#, E (up from F#), C#
        note(71, {}, 0.9, 0.3), note(74, {}, 1.2, 0.3), note(78, {}, 1.5, 0.3),   // B, D (next up 4), F#
        note(64, {}, 1.8, 0.3), note(67, {}, 2.1, 0.3), note(64, {}, 2.4, 0.3),   // E, G (next down 3), E
        note(67, {}, 3.0, 0.3, 1), note(68, {}, 3.3, 0.3, 1),                     // G# minor: F## leading tone
    };
    s[9].keyIndex = 1;
    s[10].keyIndex = 1;
    spellNotes(s, keys);
    REQUIRE(s[1].spelling.name() == "E");
    REQUIRE(s[4].spelling.name() == "D");
    REQUIRE(s[7].spelling.name() == "G");
    REQUIRE(s[9].spelling.name() == "F##");  // raised 7th of G# minor is part of the key
}

TEST_CASE("Key regions take the enharmonic name nearest the main key", "[target][key]") {
    // E major piece with a passage in C# major: the passage must not be called Db major.
    std::vector<ContextNote> v;
    const int eMaj[] = {64, 66, 68, 69, 71, 73, 75, 76, 71, 68, 64, 69, 73, 71, 75, 76};
    const int csMaj[] = {61, 63, 65, 66, 68, 70, 72, 73, 68, 65, 61, 66, 70, 68, 72, 73};
    double t = 0;
    for (int r = 0; r < 5; ++r)
        for (int m : eMaj) { v.push_back(note(m, {}, t, 0.3)); t += 0.35; }
    for (int r = 0; r < 3; ++r)
        for (int m : csMaj) { v.push_back(note(m, {}, t, 0.3)); t += 0.35; }
    for (int r = 0; r < 3; ++r)
        for (int m : eMaj) { v.push_back(note(m, {}, t, 0.3)); t += 0.35; }
    const auto seg = keyFromNotes(v, kSr, 6.0, 3.0);
    REQUIRE(seg.keys[static_cast<size_t>(seg.noteKey.front())].name() == "E major");
    bool sawCSharp = false;
    for (const auto& k : seg.keys) {
        REQUIRE(k.name() != "Db major");
        if (k.name() == "C# major") sawCSharp = true;
    }
    REQUIRE(sawCSharp);
    spellNotes(v, seg.keys);
    // B# (leading tone of C# major), not C.
    REQUIRE(v[5 * 16 + 6].spelling.name() == "B#");
}

TEST_CASE("Key segmentation finds a modulation", "[target][key]") {
    std::vector<ContextNote> v;
    const int cMaj[] = {60, 62, 64, 65, 67, 69, 71, 72, 67, 64, 60, 65, 69, 67, 71, 72};
    const int eMaj[] = {64, 66, 68, 69, 71, 73, 75, 76, 71, 68, 64, 69, 73, 71, 75, 76};
    double t = 0;
    for (int r = 0; r < 3; ++r)
        for (int m : cMaj) { v.push_back(note(m, {}, t, 0.3)); t += 0.35; }
    for (int r = 0; r < 3; ++r)
        for (int m : eMaj) { v.push_back(note(m, {}, t, 0.3)); t += 0.35; }
    const auto seg = keyFromNotes(v, kSr, 6.0, 3.0);
    REQUIRE(seg.keys.size() >= 2);
    REQUIRE(seg.keys[static_cast<size_t>(seg.noteKey.front())].name() == "C major");
    REQUIRE(seg.keys[static_cast<size_t>(seg.noteKey.back())].name() == "E major");
}

TEST_CASE("Target model is fast and deterministic on 2000 notes", "[target][perf]") {
    std::vector<ContextNote> v;
    std::mt19937 rng(3);
    std::uniform_int_distribution<int> step(-3, 3);
    int m = 69;
    for (int i = 0; i < 2000; ++i) {
        m = std::clamp(m + step(rng), 55, 93);
        v.push_back(note(m, {}, 0.15 * i, 0.14, 0));
        if (i % 10 == 0) v.push_back(note(m - 4, {}, 0.15 * i, 0.14, 1));  // some double stops
    }
    auto ctx = context('G', 0);
    const auto t0 = std::chrono::steady_clock::now();
    const auto a = contextTargetCents(v, ctx);
    const auto t1 = std::chrono::steady_clock::now();
    const auto b = contextTargetCents(v, ctx);
    const double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    INFO("2000-note solve took " << ms << " ms");
    REQUIRE(ms < 10.0);
    REQUIRE(a == b);
    for (size_t i = 0; i < v.size(); ++i) REQUIRE(std::abs(a[i] - 100.0 * v[i].midi) < 40.0);
}
