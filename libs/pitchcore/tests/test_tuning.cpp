#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include "pitchcore/pitchcore.h"

using namespace pitchcore;
using Catch::Approx;

namespace {
double ratioCents(double r) { return 1200.0 * std::log2(r); }
}

TEST_CASE("Equal temperament and concert pitch", "[tuning]") {
    const auto et = Tuning::equal(440.0);
    REQUIRE(et.noteHz(69) == Approx(440.0).epsilon(1e-12));
    REQUIRE(et.noteHz(60) == Approx(261.6255653).epsilon(1e-9));
    REQUIRE(Tuning::equal(441.0).noteHz(69) == Approx(441.0).epsilon(1e-12));
    REQUIRE(Tuning::equal(415.0).noteHz(81) == Approx(830.0).epsilon(1e-12));
    int midi = 0;
    REQUIRE(et.nearest(6948.0, &midi) == Approx(6900.0));
    REQUIRE(midi == 69);
    REQUIRE(et.nearest(6951.0, &midi) == Approx(7000.0));
    REQUIRE(CorrectionSettings{}.tuning.referenceHz == 441.0);
}

TEST_CASE("Pythagorean tuning: pure fifths and open strings", "[tuning]") {
    Tuning t;
    t.temperament = Temperament::Pythagorean;
    t.root = 2;  // D major
    t.referenceHz = 441.0;
    REQUIRE(t.noteHz(69) == Approx(441.0).epsilon(1e-12));  // A stays at the reference
    // Open strings G3 D4 A4 E5 in pure 3:2 fifths.
    REQUIRE(t.noteHz(62) / t.noteHz(55) == Approx(1.5).epsilon(1e-12));
    REQUIRE(t.noteHz(69) / t.noteHz(62) == Approx(1.5).epsilon(1e-12));
    REQUIRE(t.noteHz(76) / t.noteHz(69) == Approx(1.5).epsilon(1e-12));
    // Major third above the tonic is the Pythagorean ditone 81/64, leading tone 243/128.
    REQUIRE(t.noteCents(66) - t.noteCents(62) == Approx(ratioCents(81.0 / 64.0)).margin(1e-9));
    REQUIRE(t.noteCents(73) - t.noteCents(62) == Approx(ratioCents(243.0 / 128.0)).margin(1e-9));
}

TEST_CASE("Just intonation relative to the tonic", "[tuning]") {
    Tuning t;
    t.temperament = Temperament::JustMajor;
    t.root = 7;  // G major
    REQUIRE(t.noteCents(71) - t.noteCents(67) == Approx(ratioCents(5.0 / 4.0)).margin(1e-9));
    REQUIRE(t.noteCents(74) - t.noteCents(67) == Approx(ratioCents(3.0 / 2.0)).margin(1e-9));
    REQUIRE(t.noteCents(76) - t.noteCents(67) == Approx(ratioCents(5.0 / 3.0)).margin(1e-9));
    t.temperament = Temperament::JustMinor;
    REQUIRE(t.noteCents(70) - t.noteCents(67) == Approx(ratioCents(6.0 / 5.0)).margin(1e-9));
}

TEST_CASE("Historical temperaments match published tables", "[tuning]") {
    auto centsAboveC = [](Temperament tmp, int pc) {
        Tuning t;
        t.temperament = tmp;
        t.anchorPitchClass = 0;  // C at its ET position, as the tables are written
        return t.noteCents(60 + pc) - t.noteCents(60);
    };
    REQUIRE(centsAboveC(Temperament::WerckmeisterIII, 4) == Approx(390.225).margin(1e-3));
    REQUIRE(centsAboveC(Temperament::KirnbergerIII, 4) == Approx(386.314).margin(1e-3));
    REQUIRE(centsAboveC(Temperament::Vallotti, 7) == Approx(698.045).margin(1e-3));
    REQUIRE(centsAboveC(Temperament::Young, 11) == Approx(1091.8).margin(1e-3));
    // Quarter-comma meantone: pure major thirds C-E.
    REQUIRE(centsAboveC(Temperament::QuarterCommaMeantone, 4) == Approx(ratioCents(5.0 / 4.0)).margin(1e-6));
    for (auto tmp : allTemperaments()) {
        Temperament back;
        REQUIRE(temperamentFromId(temperamentId(tmp), back));
        REQUIRE(back == tmp);
    }
}

TEST_CASE("Scale mask restricts snapping", "[tuning]") {
    auto t = Tuning::equal(440.0);
    t.scaleMask = 0b101010110101;  // C major
    int midi = 0;
    t.nearest(6100.0, &midi);  // C#4 exactly: not in C major
    REQUIRE((midi == 60 || midi == 62));
}

TEST_CASE("Scala files", "[tuning]") {
    const std::string scl =
        "! werck3.scl\n!\nWerckmeister III\n 12\n!\n 90.225\n 192.180\n 294.135\n 390.225\n 498.045\n 588.270\n 696.090\n"
        " 792.180\n 888.270\n 996.090\n 1092.180\n 2/1\n";
    std::array<double, 12> offsets{};
    std::string err;
    REQUIRE(parseScala(scl, offsets, &err));
    const auto ref = temperamentOffsets(Temperament::WerckmeisterIII);
    for (size_t i = 0; i < 12; ++i) REQUIRE(offsets[i] == Approx(ref[i]).margin(1e-9));
    REQUIRE_FALSE(parseScala("x\n 7\n 100.0\n", offsets, &err));
    REQUIRE_FALSE(parseScala("x\n 12\n 1/0\n", offsets, &err));
}

TEST_CASE("Spelled targets tell F sharp from G flat in Pythagorean tuning", "[tuning]") {
    Tuning t;
    t.temperament = Temperament::Pythagorean;
    t.referenceHz = 440.0;
    const Spelling fSharp{'F', 1}, gFlat{'G', -1}, d{'D', 0};
    const double fs = targetCents(t, 66, fSharp, d), gb = targetCents(t, 66, gFlat, d);
    REQUIRE(fs - gb == Approx(ratioCents(531441.0 / 524288.0)).margin(1e-6));  // Pythagorean comma
    REQUIRE(fs > gb);
    // Unknown spelling falls back to the pitch-class table.
    REQUIRE(targetCents(t, 69) == Approx(6900.0).margin(1e-9));
    REQUIRE(midiNoteName(69) == "A4");
    REQUIRE(pitchClassFromName("Bb") == 10);
    REQUIRE(fSharp.name() == "F#");
}
