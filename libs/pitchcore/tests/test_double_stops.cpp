// Independent correction of the two notes of a double stop: either note moves on its own, the
// other stays where it was played, vibrato included, and nothing outside the double stop changes.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

#include "TestEdits.h"
#include "TestSignals.h"

using namespace pitchcore;
using namespace pitchcore::test;

namespace {

SynthNote note(double start, double duration, double cents, double vibrato) {
    SynthNote n;
    n.start = start;
    n.duration = duration;
    n.cents = cents;
    n.vibratoRate = 5.5;
    n.vibratoDepth = vibrato;
    return n;
}

/// Single note, double stop (two strings, each with its own vibrato), single note.
SynthResult doubleStopSignal(double lower, double upper, double vibrato = 15.0, int channels = 1) {
    ViolinSynthOptions o;
    o.reverbMix = 0.15;
    o.channels = channels;
    o.stereoDelaySamples = channels > 1 ? 9 : 0;
    auto s = synthViolin({note(0.1, 0.5, 7120, vibrato), note(0.62, 0.8, lower, vibrato), note(1.44, 0.5, 7180, vibrato)}, 2.2, o);
    o.seed += 11;
    const auto second = synthViolin({note(0.62, 0.8, upper, vibrato)}, 2.2, o);
    for (size_t ch = 0; ch < s.channels.size(); ++ch)
        for (size_t i = 0; i < s.channels[ch].size(); ++i) s.channels[ch][i] += second.channels[ch][i];
    return s;
}

std::vector<const float*> inputs(const SynthResult& s) {
    std::vector<const float*> p;
    for (const auto& c : s.channels) p.push_back(c.data());
    return p;
}

std::vector<std::vector<float>> renderFull(const SynthResult& s, const Analysis& a, const CorrectionCurve& curve) {
    std::vector<std::vector<float>> out(s.channels.size(), std::vector<float>(s.channels[0].size()));
    std::vector<float*> dst;
    for (auto& c : out) dst.push_back(c.data());
    render(inputs(s).data(), static_cast<int>(s.channels.size()), a, curve, 0, a.numSamples, dst.data());
    return out;
}

/// Edit that leaves the single notes alone and gives the double stop (note 1) the given targets.
PitchEdit doubleStopEdit(const Analysis& a, double mainShift, double secondShift) {
    PitchEdit edit = equalTemperedEdit();
    for (int i : {0, 2}) {
        NoteEdit b;
        b.start = a.notes[static_cast<size_t>(i)].start;
        b.end = a.notes[static_cast<size_t>(i)].end;
        b.bypass = true;
        edit.noteEdits.push_back(b);
    }
    NoteEdit e;
    e.start = a.notes[1].start;
    e.end = a.notes[1].end;
    if (mainShift != 0.0) e.targetCents = a.notes[1].centerCents + mainShift;
    if (secondShift != 0.0) e.secondTargetCents = a.notes[1].secondCents + secondShift;
    edit.noteEdits.push_back(e);
    return edit;
}

/// Mean pitch difference, frame by frame, between the double stop in `out` and in `ideal` (the
/// same performance synthesised at the corrected pitches), for the strings below and above
/// `split`, over the middle half of [start, end). Pairing frames cancels most of the measurement
/// error of a second pitch under vibrato. Also the spread (standard deviation) of each string's
/// pitch in both, to see that vibrato is kept.
struct PairedPitch {
    double lower = NAN, upper = NAN;  ///< mean out - ideal, cents
    int lowerFrames = 0, upperFrames = 0;
    double spreadOut[2] = {0, 0}, spreadIdeal[2] = {0, 0};  ///< lower, upper
    /// Note level: the re-analysed double stop's two pitches minus the requested ones (NaN when
    /// the re-analysis does not report a double stop there).
    double noteLower = NAN, noteUpper = NAN;

    /// Error of the lower / upper string by whichever measure is reliable here. Both measure
    /// through the analyser, which can misjudge a double stop (a pitch pulled by the other
    /// string's partials, or no double stop found), in the render or in the reference; a wrong
    /// render fails both.
    double lowerError() const { return bestOf(lower, noteLower); }
    double upperError() const { return bestOf(upper, noteUpper); }
    static double bestOf(double a, double b) {
        if (std::isnan(a)) return b;
        if (std::isnan(b)) return a;
        return std::abs(a) < std::abs(b) ? a : b;
    }
};

PairedPitch comparePitches(const Analysis& out, const Analysis& ideal, SampleIndex start, SampleIndex end, double split) {
    std::vector<double> diff[2], valOut[2], valIdeal[2];
    const SampleIndex q = (end - start) / 4;
    auto pitches = [](const Analysis& x, size_t t) {
        return std::pair<double, double>{x.frameCents(t), t < x.secondCents.size() ? static_cast<double>(x.secondCents[t]) : NAN};
    };
    for (size_t t = static_cast<size_t>((start + q) / out.hopSize); t < static_cast<size_t>((end - q) / out.hopSize) &&
                                                                     t < out.frames.size() && t < ideal.frames.size();
         ++t) {
        const auto po = pitches(out, t), pi = pitches(ideal, t);
        for (double x : {po.first, po.second}) {
            if (std::isnan(x)) continue;
            const int k = x < split ? 0 : 1;
            valOut[k].push_back(x);
            for (double y : {pi.first, pi.second})
                if (!std::isnan(y) && (y < split ? 0 : 1) == k && std::abs(x - y) < 40.0) diff[k].push_back(x - y);
        }
        for (double y : {pi.first, pi.second})
            if (!std::isnan(y)) valIdeal[y < split ? 0 : 1].push_back(y);
    }
    auto mean = [](const std::vector<double>& v) {
        double m = 0.0;
        for (double x : v) m += x;
        return v.empty() ? NAN : m / static_cast<double>(v.size());
    };
    auto spread = [&](const std::vector<double>& v) {
        const double m = mean(v);
        double r = 0.0;
        for (double x : v) r += (x - m) * (x - m);
        return v.empty() ? NAN : std::sqrt(r / static_cast<double>(v.size()));
    };
    PairedPitch p;
    p.lower = mean(diff[0]);
    p.upper = mean(diff[1]);
    p.lowerFrames = static_cast<int>(diff[0].size());
    p.upperFrames = static_cast<int>(diff[1].size());
    for (int k = 0; k < 2; ++k) {
        p.spreadOut[k] = spread(valOut[k]);
        p.spreadIdeal[k] = spread(valIdeal[k]);
    }
    return p;
}

/// Note-level check: the double stop the re-analysis `b` reports where `d` was, against d's
/// pitches moved by the requested shifts.
void noteLevel(const Analysis& b, const Note& d, double mainShift, double secondShift, PairedPitch& c) {
    const SampleIndex mid = (d.start + d.end) / 2;
    const bool mainIsLower = d.centerCents < d.secondCents;
    const double wantLo = mainIsLower ? d.centerCents + mainShift : d.secondCents + secondShift;
    const double wantHi = mainIsLower ? d.secondCents + secondShift : d.centerCents + mainShift;
    for (const auto& n : b.notes) {
        if (n.start > mid || n.end <= mid || !n.isDoubleStop()) continue;
        c.noteLower = std::min(n.centerCents, n.secondCents) - wantLo;
        c.noteUpper = std::max(n.centerCents, n.secondCents) - wantHi;
    }
}

/// Moves the double stop (note 1) of doubleStopSignal(lower, upper) by (mainShift, secondShift),
/// renders it, and compares the result with the same performance synthesised at those pitches.
PairedPitch moveAndCompare(double lower, double upper, double mainShift, double secondShift, double vibrato,
                           CorrectionCurve* curveOut = nullptr) {
    const auto s = doubleStopSignal(lower, upper, vibrato);
    const auto a = analyzeMono(s.channels[0].data(), s.numSamples(), s.sampleRate);
    REQUIRE(a.notes.size() == 3);
    const Note& d = a.notes[1];
    REQUIRE(d.isDoubleStop());
    const auto curve = buildCorrectionCurve(a, doubleStopEdit(a, mainShift, secondShift));
    REQUIRE(curve.notes[1].doubleStop);
    REQUIRE(curve.notes[1].corrected);
    REQUIRE(std::abs(curve.notes[1].centerShiftCents - mainShift) < 1e-6);
    REQUIRE(std::abs(curve.notes[1].secondShiftCents - secondShift) < 1e-6);
    // Never through the pitch-synchronous path, which would move both strings.
    for (float v : curve.shiftCents) REQUIRE(v == 0.0f);

    const auto out = renderFull(s, a, curve);
    // Outside the double stop the render is the source, sample for sample.
    for (SampleIndex i = 0; i < a.numSamples; ++i)
        if (i < d.start || i >= d.end) REQUIRE(out[0][static_cast<size_t>(i)] == s.channels[0][static_cast<size_t>(i)]);

    const bool mainIsLower = d.centerCents < d.secondCents;
    const double lowerShift = mainIsLower ? mainShift : secondShift, upperShift = mainIsLower ? secondShift : mainShift;
    const auto ideal = doubleStopSignal(lower + lowerShift, upper + upperShift, vibrato);
    const auto b = analyzeMono(out[0].data(), a.numSamples, s.sampleRate);
    const auto r = analyzeMono(ideal.channels[0].data(), a.numSamples, s.sampleRate);
    if (curveOut) *curveOut = curve;
    auto c = comparePitches(b, r, d.start, d.end, 0.5 * (lower + upper + lowerShift + upperShift));
    noteLevel(b, d, mainShift, secondShift, c);
    return c;
}

}  // namespace

TEST_CASE("Each note of a double stop can be moved on its own", "[doublestop]") {
    // A fifth, a sixth and a major third, each string with its own vibrato.
    const double pairs[][2] = {{6700, 7402}, {6600, 7486}, {7600, 7986}};
    // (shift of the main note, shift of the second note); the main note is the upper one here.
    const double shifts[][2] = {{-20, 0}, {0, 15}, {12, -12}};
    for (const auto& p : pairs) {
        for (const auto& sh : shifts) {
            INFO("double stop " << p[0] << " + " << p[1] << ", main " << sh[0] << " c, second " << sh[1] << " c");
            const auto c = moveAndCompare(p[0], p[1], sh[0], sh[1], 15.0);
            INFO("vs ideal: lower " << c.lower << " c (" << c.lowerFrames << " frames), upper " << c.upper << " c ("
                                   << c.upperFrames << " frames); note vs requested: lower " << c.noteLower
                                   << " c, upper " << c.noteUpper << " c");
            REQUIRE(std::abs(c.lowerError()) < 3.0);
            REQUIRE(std::abs(c.upperError()) < 3.0);
        }
    }
}

TEST_CASE("Heavy vibrato on both strings survives moving one note of a double stop", "[doublestop]") {
    for (const auto& sh : {std::pair<double, double>{0, -25}, std::pair<double, double>{25, 0}}) {
        INFO("main " << sh.first << " c, second " << sh.second << " c");
        CorrectionCurve curve;
        const auto c = moveAndCompare(6700, 7402, sh.first, sh.second, 30.0, &curve);
        INFO("vs ideal: lower " << c.lower << " c, upper " << c.upper << " c; note vs requested: lower " << c.noteLower
                                << " c, upper " << c.noteUpper << " c; vibrato spread lower " << c.spreadOut[0] << " / "
                                << c.spreadIdeal[0] << " c, upper " << c.spreadOut[1] << " / " << c.spreadIdeal[1] << " c");
        REQUIRE(std::abs(c.lowerError()) < 3.0);
        REQUIRE(std::abs(c.upperError()) < 3.0);
        // Both strings keep their own vibrato (moved, not flattened or doubled).
        for (int k = 0; k < 2; ++k) {
            REQUIRE(c.spreadOut[k] > 0.8 * c.spreadIdeal[k]);
            REQUIRE(c.spreadOut[k] < 1.25 * c.spreadIdeal[k]);
        }
    }
}

TEST_CASE("The drawn pitch curves of a moved double stop follow each string", "[doublestop]") {
    const auto s = doubleStopSignal(6700, 7402);
    const auto a = analyzeMono(s.channels[0].data(), s.numSamples(), s.sampleRate);
    REQUIRE(a.notes.size() == 3);
    const Note& d = a.notes[1];
    REQUIRE(d.isDoubleStop());
    const auto curve = buildCorrectionCurve(a, doubleStopEdit(a, -20, 10));
    const auto mainCurve = correctedPitchCurve(a, curve);
    const auto secondCurve = correctedSecondPitchCurve(a, curve);
    const SampleIndex q = (d.end - d.start) / 4;
    int checked = 0;
    for (size_t t = static_cast<size_t>((d.start + q) / a.hopSize); t < static_cast<size_t>((d.end - q) / a.hopSize); ++t) {
        for (const auto& [measured, drawn] : {std::pair<float, float>{a.frameCents(t), mainCurve[t]},
                                              std::pair<float, float>{a.secondCents[t], secondCurve[t]}}) {
            if (std::isnan(measured)) continue;
            const double want = std::abs(measured - d.centerCents) < std::abs(measured - d.secondCents) ? -20.0 : 10.0;
            REQUIRE(std::abs(drawn - measured - want) < 0.01);
            ++checked;
        }
    }
    REQUIRE(checked > 60);
}

TEST_CASE("Moved double stops render identically in pieces and on every channel", "[doublestop]") {
    const auto s = doubleStopSignal(6600, 7486, 15.0, 2);
    std::vector<float> mono(s.channels[0].size());
    for (size_t i = 0; i < mono.size(); ++i) mono[i] = 0.5f * (s.channels[0][i] + s.channels[1][i]);
    const auto a = analyzeMono(mono.data(), s.numSamples(), s.sampleRate);
    REQUIRE(a.notes.size() == 3);
    REQUIRE(a.notes[1].isDoubleStop());
    // Also correct the single notes, so both passes run.
    PitchEdit edit = equalTemperedEdit();
    NoteEdit e;
    e.start = a.notes[1].start;
    e.end = a.notes[1].end;
    e.targetCents = a.notes[1].centerCents + 18.0;
    e.secondTargetCents = a.notes[1].secondCents - 9.0;
    edit.noteEdits.push_back(e);
    const auto curve = buildCorrectionCurve(a, edit);
    REQUIRE(curve.notes[0].corrected);
    REQUIRE(curve.notes[1].corrected);
    const auto full = renderFull(s, a, curve);

    // Both channels carry the edit.
    for (int ch = 0; ch < 2; ++ch) {
        double diff = 0.0;
        for (SampleIndex i = a.notes[1].start; i < a.notes[1].end; ++i)
            diff = std::max(diff, static_cast<double>(std::abs(full[static_cast<size_t>(ch)][static_cast<size_t>(i)] -
                                                              s.channels[static_cast<size_t>(ch)][static_cast<size_t>(i)])));
        REQUIRE(diff > 0.01);
    }

    // Blocks rendered from just the source window the renderer asks for match the full render.
    const PreparedRender prepared(a, curve);
    const SampleIndex block = 3001;
    for (SampleIndex start = 0; start < a.numSamples; start += block) {
        const SampleIndex len = std::min(block, a.numSamples - start);
        const SampleRange need = prepared.requiredSourceRange(start, len);
        REQUIRE(need.start <= start);
        std::vector<std::vector<float>> window(2), out(2, std::vector<float>(static_cast<size_t>(len)));
        std::vector<const float*> src;
        std::vector<float*> dst;
        for (int ch = 0; ch < 2; ++ch) {
            const auto& c = s.channels[static_cast<size_t>(ch)];
            window[static_cast<size_t>(ch)].assign(c.begin() + need.start, c.begin() + need.end);
            src.push_back(window[static_cast<size_t>(ch)].data());
            dst.push_back(out[static_cast<size_t>(ch)].data());
        }
        prepared.render(src.data(), need.start, need.end - need.start, 2, start, len, dst.data());
        for (int ch = 0; ch < 2; ++ch)
            for (SampleIndex i = 0; i < len; ++i)
                REQUIRE(out[static_cast<size_t>(ch)][static_cast<size_t>(i)] ==
                        full[static_cast<size_t>(ch)][static_cast<size_t>(start + i)]);
    }

    // Changing only the second note's target re-renders a range that covers every changed sample.
    PitchEdit other = edit;
    other.noteEdits.back().secondTargetCents = a.notes[1].secondCents + 6.0;
    const auto curve2 = buildCorrectionCurve(a, other);
    const auto full2 = renderFull(s, a, curve2);
    const SampleRange changed = changedRange(a, curve, curve2);
    REQUIRE(changed.start <= a.notes[1].start);
    REQUIRE(changed.end >= a.notes[1].end);
    for (int ch = 0; ch < 2; ++ch)
        for (SampleIndex i = 0; i < a.numSamples; ++i)
            if (i < changed.start || i >= changed.end)
                REQUIRE(full2[static_cast<size_t>(ch)][static_cast<size_t>(i)] == full[static_cast<size_t>(ch)][static_cast<size_t>(i)]);
}

TEST_CASE("Correcting double stops tunes their intervals pure", "[doublestop]") {
    // A fifth played 12 c narrow; the upper note (tracked as the main note) is in tune.
    const auto s = doubleStopSignal(6710, 7400);
    const auto a = analyzeMono(s.channels[0].data(), s.numSamples(), s.sampleRate);
    REQUIRE(a.notes.size() == 3);
    const Note& d = a.notes[1];
    REQUIRE(d.isDoubleStop());
    PitchEdit edit = equalTemperedEdit();
    REQUIRE_FALSE(buildCorrectionCurve(a, edit).notes[1].corrected);  // off by default
    edit.settings.correctDoubleStops = true;
    const auto curve = buildCorrectionCurve(a, edit);
    const ResolvedNote& r = curve.notes[1];
    REQUIRE(r.doubleStop);
    REQUIRE(r.corrected);
    const double sign = d.secondCents > d.centerCents ? 1.0 : -1.0;
    REQUIRE(std::abs(r.secondTargetCents - (r.targetCents + sign * 701.96)) < 1e-6);  // 3:2
    // Here: the upper note is the main one, near 7400; the lower one goes to 7400 - 702.
    REQUIRE(sign < 0.0);
    REQUIRE(std::abs(r.targetCents - 7400.0) < 1e-6);

    const auto out = renderFull(s, a, curve);
    const auto ideal = doubleStopSignal(6710 + r.secondShiftCents, 7400 + r.centerShiftCents);
    const auto b = analyzeMono(out[0].data(), a.numSamples, s.sampleRate);
    const auto ri = analyzeMono(ideal.channels[0].data(), a.numSamples, s.sampleRate);
    auto c = comparePitches(b, ri, d.start, d.end, 7050.0);
    noteLevel(b, d, r.centerShiftCents, r.secondShiftCents, c);
    INFO("second note moved " << r.secondShiftCents << " c; vs ideal: lower " << c.lower << " c, upper " << c.upper
                              << " c; note vs requested: lower " << c.noteLower << " c, upper " << c.noteUpper << " c");
    REQUIRE(r.secondShiftCents < -5.0);
    REQUIRE(std::abs(c.lowerError()) < 3.0);
    REQUIRE(std::abs(c.upperError()) < 3.0);
}
