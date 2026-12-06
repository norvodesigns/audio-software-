#include <catch2/catch_test_macros.hpp>
#include <clocale>

#include "TestSignals.h"

using namespace pitchcore;
using namespace pitchcore::test;

namespace {
Analysis sample() {
    const auto s = synthViolin(legatoLine({6930, 7080, 7215}, 0.4, 6.0, 20.0), 1.5);
    return analyze(s.ptrs().data(), 1, s.numSamples(), s.sampleRate);
}

void requireSame(const Analysis& a, const Analysis& b) {
    REQUIRE(a.sampleRate == b.sampleRate);
    REQUIRE(a.numSamples == b.numSamples);
    REQUIRE(a.hopSize == b.hopSize);
    REQUIRE(a.frames.size() == b.frames.size());
    for (size_t t = 0; t < a.frames.size(); ++t) {
        REQUIRE(a.frames[t].f0Hz == b.frames[t].f0Hz);
        REQUIRE(a.frames[t].voicedProb == b.frames[t].voicedProb);
        REQUIRE(a.frames[t].rmsDb == b.frames[t].rmsDb);
        REQUIRE(a.frames[t].aperiodicity == b.frames[t].aperiodicity);
        const float x = a.centerCents[t], y = b.centerCents[t];
        REQUIRE(((std::isnan(x) && std::isnan(y)) || x == y));
    }
    REQUIRE(a.notes.size() == b.notes.size());
    for (size_t i = 0; i < a.notes.size(); ++i) {
        REQUIRE(a.notes[i].start == b.notes[i].start);
        REQUIRE(a.notes[i].end == b.notes[i].end);
        REQUIRE(a.notes[i].centerCents == b.notes[i].centerCents);
        REQUIRE(a.notes[i].vibratoRateHz == b.notes[i].vibratoRateHz);
        REQUIRE(a.notes[i].correctable == b.notes[i].correctable);
    }
}
}  // namespace

TEST_CASE("Analysis round-trips through JSON and binary exactly", "[serialization]") {
    const auto a = sample();
    Analysis j, b;
    std::string err;
    REQUIRE(fromJson(toJson(a), j, &err));
    requireSame(a, j);
    const auto bin = toBinary(a);
    REQUIRE(bin.size() < 64 + a.frames.size() * 20 + a.notes.size() * 56);
    REQUIRE(fromBinary(bin.data(), bin.size(), b, &err));
    requireSame(a, b);
    // Truncated or foreign data is rejected without crashing.
    REQUIRE_FALSE(fromBinary(bin.data(), bin.size() / 2, b, &err));
    REQUIRE_FALSE(fromBinary(bin.data() + 1, bin.size() - 1, b, &err));
    REQUIRE_FALSE(fromJson("{\"format\":\"something else\"}", j, &err));
    REQUIRE_FALSE(fromJson("{not json", j, &err));
}

TEST_CASE("Pitch edits round-trip through JSON", "[serialization]") {
    PitchEdit e;
    e.enabled = false;
    e.settings.tuning.temperament = Temperament::Custom;
    e.settings.tuning.customOffsets = {0, -10, 4, -6, 8, -2, 12, 2, -8, 6, -4, 10};
    e.settings.tuning.root = 2;
    e.settings.tuning.referenceHz = 442.5;
    e.settings.tuning.scaleMask = 0xAB5;
    e.settings.amount = 0.8;
    e.settings.vibratoScale = 0.75;
    e.settings.driftCorrection = 0.3;
    e.settings.toleranceCents = 4;
    e.settings.transitionMs = 55;
    e.settings.preserveFormants = false;
    e.settings.formantShiftCents = -35;
    e.settings.targets.style = TargetStyle::Fixed;
    e.settings.targets.followPlayer = false;
    e.settings.targets.withPiano = true;
    KeyRegion k1;
    k1.key.tonic = Spelling{'E', -1};
    k1.key.minor = true;
    KeyRegion k2;
    k2.start = 96000;
    k2.key.tonic = Spelling{'F', 1};
    e.settings.targets.keys = {k1, k2};
    NoteEdit n;
    n.start = 12345;
    n.end = 67890;
    n.targetCents = 7012.25;
    n.vibratoScale = 0.0;
    NoteEdit m;
    m.start = 70000;
    m.end = 80000;
    m.bypass = true;
    e.noteEdits = {n, m};

    PitchEdit back;
    std::string err;
    REQUIRE(fromJson(toJson(e), back, &err));
    REQUIRE(toJson(back) == toJson(e));
    REQUIRE(back.noteEdits[0].targetCents == 7012.25);
    REQUIRE_FALSE(back.noteEdits[0].amount.has_value());
    REQUIRE(back.noteEdits[1].bypass);
    REQUIRE(back.settings.tuning.customOffsets[6] == 12.0);
    REQUIRE(back.settings.targets.style == TargetStyle::Fixed);
    REQUIRE_FALSE(back.settings.targets.followPlayer);
    REQUIRE(back.settings.targets.withPiano);
    REQUIRE(back.settings.targets.keys.size() == 2);
    REQUIRE(back.settings.targets.keys[0].key.tonic.name() == "Eb");
    REQUIRE(back.settings.targets.keys[0].key.minor);
    REQUIRE(back.settings.targets.keys[1].start == 96000);
    REQUIRE(back.settings.targets.keys[1].key.name() == "F# major");
    REQUIRE_FALSE(fromJson("{\"format\":\"pitchcore.edit\",\"settings\":{\"tuning\":{\"temperament\":\"nope\"}}}", back, &err));
    REQUIRE_FALSE(fromJson("{\"format\":\"pitchcore.edit\",\"settings\":{\"targets\":{\"style\":\"nope\"}}}", back, &err));

    // Documents without target settings get the defaults: adaptive targets on the player's reference, A=441.
    REQUIRE(fromJson("{\"format\":\"pitchcore.edit\",\"version\":1}", back, &err));
    REQUIRE(back.settings.targets.style == TargetStyle::Adaptive);
    REQUIRE(back.settings.targets.followPlayer);
    REQUIRE(back.settings.targets.keys.empty());
    REQUIRE(back.settings.tuning.referenceHz == 441.0);
}

TEST_CASE("JSON is independent of the process locale", "[serialization]") {
    PitchEdit e;
    e.settings.amount = 0.5;
    const std::string reference = toJson(e);
    const char* old = std::setlocale(LC_NUMERIC, nullptr);
    const std::string saved = old ? old : "C";
    if (std::setlocale(LC_NUMERIC, "de_DE.UTF-8") || std::setlocale(LC_NUMERIC, "de_DE") || std::setlocale(LC_NUMERIC, "German")) {
        REQUIRE(toJson(e) == reference);
        PitchEdit back;
        REQUIRE(fromJson(reference, back));
        REQUIRE(back.settings.amount == 0.5);
    }
    std::setlocale(LC_NUMERIC, saved.c_str());
}
