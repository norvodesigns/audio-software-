#include <catch2/catch_test_macros.hpp>

#include "HarmonicRefiner.h"
#include "TestSignals.h"

using namespace pitchcore;
using namespace pitchcore::test;

namespace {

struct TrackStats {
    double medianAbsErr = 0, p95AbsErr = 0, grossRate = 0, voicedRate = 0;
};

// Compare the decoded track with the ground truth on frames where the truth is defined
// (skipping onsets/offsets by `marginFrames`).
TrackStats compare(const SynthResult& s, const Analysis& a, int marginFrames = 6) {
    std::vector<double> errs;
    int gross = 0, voiced = 0, total = 0;
    const int T = static_cast<int>(a.frames.size());
    for (int t = marginFrames; t < T - marginFrames; ++t) {
        bool stable = true;
        for (int k = -marginFrames; k <= marginFrames && stable; ++k)
            if (std::isnan(truthAtFrame(s, a, static_cast<size_t>(t + k)))) stable = false;
        if (!stable) continue;
        ++total;
        const double truth = truthAtFrame(s, a, static_cast<size_t>(t));
        const double est = a.frameCents(static_cast<size_t>(t));
        if (std::isnan(est)) continue;
        ++voiced;
        const double e = std::abs(est - truth);
        if (e > 50.0) ++gross;
        errs.push_back(e);
    }
    TrackStats st;
    st.medianAbsErr = median(errs);
    st.p95AbsErr = percentile(errs, 0.95);
    st.grossRate = voiced ? static_cast<double>(gross) / voiced : 1.0;
    st.voicedRate = total ? static_cast<double>(voiced) / total : 0.0;
    return st;
}

}  // namespace

TEST_CASE("Pure tones across the violin range are tracked to a fraction of a cent", "[analysis]") {
    for (double sr : {44100.0, 48000.0, 96000.0}) {
        for (double hz : {196.0, 293.66, 440.0, 659.26, 1318.5, 2637.0, 3520.0}) {
            const auto x = sine(hz, 0.6, sr);
            const auto a = analyzeMono(x.data(), static_cast<SampleIndex>(x.size()), sr);
            std::vector<double> errs;
            int voiced = 0;
            for (size_t t = 10; t + 10 < a.frames.size(); ++t) {
                if (!a.frames[t].voiced()) continue;
                ++voiced;
                errs.push_back(std::abs(a.frameCents(t) - hzToCents(hz)));
            }
            INFO("sr " << sr << " hz " << hz);
            REQUIRE(voiced >= static_cast<int>(a.frames.size()) - 22);
            REQUIRE(median(errs) < 0.3);
            REQUIRE(percentile(errs, 0.99) < 1.0);
        }
    }
}

TEST_CASE("Violin-like tones are tracked without octave errors", "[analysis]") {
    // G3 open string up to E7 on the E string.
    for (double cents : {5500.0, 6200.0, 6900.0, 7600.0, 8800.0, 10000.0}) {
        SynthNote n;
        n.start = 0.05;
        n.duration = 0.7;
        n.cents = cents;
        const auto s = synthViolin({n}, 0.8);
        const auto a = analyze(s.ptrs().data(), 1, s.numSamples(), s.sampleRate);
        const auto st = compare(s, a);
        INFO("note " << midiNoteName(static_cast<int>(cents / 100)) << " median " << st.medianAbsErr << " gross "
                     << st.grossRate << " voiced " << st.voicedRate);
        REQUIRE(st.voicedRate > 0.97);
        REQUIRE(st.grossRate == 0.0);
        REQUIRE(st.medianAbsErr < 1.0);
    }
}

TEST_CASE("Vibrato is followed closely", "[analysis]") {
    SynthNote n;
    n.start = 0.05;
    n.duration = 2.0;
    n.cents = 7400.0;  // D5
    n.vibratoRate = 6.0;
    n.vibratoDepth = 30.0;
    const auto s = synthViolin({n}, 2.1);
    const auto a = analyze(s.ptrs().data(), 1, s.numSamples(), s.sampleRate);
    const auto st = compare(s, a);
    INFO("median " << st.medianAbsErr << " p95 " << st.p95AbsErr);
    REQUIRE(st.grossRate == 0.0);
    REQUIRE(st.medianAbsErr < 2.0);
    REQUIRE(st.p95AbsErr < 6.0);
}

TEST_CASE("Reverberant stereo recording with noise floor", "[analysis]") {
    // Spaced pair in a hall (RT60 1.6 s, reverb 10 dB below the direct sound), preamp hiss at -70 dBFS.
    ViolinSynthOptions opt;
    opt.channels = 2;
    opt.stereoDelaySamples = 23;
    opt.reverbMix = 0.3;
    opt.noiseFloorDb = -70.0;
    const auto notes = legatoLine({6700, 6900, 7100, 7200, 7400, 7600, 7800, 7900}, 0.35, 5.8, 25.0);
    const auto s = synthViolin(notes, 3.2, opt);
    const auto a = analyze(s.ptrs().data(), 2, s.numSamples(), s.sampleRate);

    // Frame accuracy away from note changes (the reverb of the previous note dominates for a few
    // milliseconds after each change; that is judged by the note-level checks below).
    std::vector<double> errs;
    int gross = 0, unvoiced = 0;
    for (size_t t = 0; t < a.frames.size(); ++t) {
        const double time = a.frameTime(t);
        bool nearChange = time < notes.front().start + 0.05 || time > notes.back().start + notes.back().duration - 0.05;
        for (const auto& n : notes)
            if (std::abs(time - n.start) < 0.045) nearChange = true;
        if (nearChange) continue;
        const double est = a.frameCents(t);
        if (std::isnan(est)) { ++unvoiced; continue; }
        const double e = std::abs(est - truthAtFrame(s, a, t));
        errs.push_back(e);
        if (e > 50.0) ++gross;
    }
    INFO("median " << median(errs) << " p95 " << percentile(errs, 0.95) << " gross " << gross << " unvoiced " << unvoiced);
    REQUIRE(gross <= static_cast<int>(errs.size()) / 100);
    REQUIRE(unvoiced <= static_cast<int>(errs.size()) / 50);
    // Reverb blends the vibrato with its own (centred) tail, so frame values are compressed toward the
    // centre by a few cents; this is what the recording actually contains.
    REQUIRE(median(errs) < 4.0);

    // Note-level pitch: within 5 cents of the played pitch despite the previous note's reverb.
    REQUIRE(a.notes.size() == notes.size());
    for (size_t i = 0; i < notes.size(); ++i) {
        INFO("note " << i << " measured " << a.notes[i].centerCents << " played " << notes[i].cents << " start " << a.notes[i].start / s.sampleRate);
        REQUIRE(std::abs(a.notes[i].centerCents - notes[i].cents) < 5.0);
        // The previous note's reverb delays the audible change slightly in a hall.
        REQUIRE(std::abs(a.notes[i].start / s.sampleRate - notes[i].start) < 0.05);
    }
}

TEST_CASE("Silence and noise are not reported as pitch", "[analysis]") {
    const double sr = 48000.0;
    std::vector<float> x(static_cast<size_t>(sr * 1.0), 0.0f);
    auto a = analyzeMono(x.data(), static_cast<SampleIndex>(x.size()), sr);
    for (const auto& f : a.frames) REQUIRE_FALSE(f.voiced());
    REQUIRE(a.notes.empty());

    // A held note followed by room noise only: the noise must stay unvoiced.
    SynthNote n;
    n.start = 0.05;
    n.duration = 0.5;
    n.cents = 6900;
    ViolinSynthOptions opt;
    opt.noiseFloorDb = -66.0;
    const auto s = synthViolin({n}, 1.5, opt);
    a = analyze(s.ptrs().data(), 1, s.numSamples(), s.sampleRate);
    int voicedInNoise = 0, noiseFrames = 0;
    for (size_t t = 0; t < a.frames.size(); ++t) {
        if (a.frameTime(t) < 0.75) continue;
        ++noiseFrames;
        if (a.frames[t].voiced()) ++voicedInNoise;
    }
    REQUIRE(voicedInNoise <= noiseFrames / 50);
}

TEST_CASE("Analysis reports progress and can be cancelled", "[analysis]") {
    const auto x = sine(440.0, 2.0, 48000.0);
    double last = -1.0;
    bool monotonic = true;
    analyzeMono(x.data(), static_cast<SampleIndex>(x.size()), 48000.0, AnalysisSettings::violin(), [&](double p) {
        if (p < last) monotonic = false;
        last = p;
        return true;
    });
    REQUIRE(monotonic);
    REQUIRE(last == 1.0);
    REQUIRE_THROWS_AS(analyzeMono(x.data(), static_cast<SampleIndex>(x.size()), 48000.0, AnalysisSettings::violin(),
                                  [](double p) { return p < 0.3; }),
                      Cancelled);
}

TEST_CASE("Stretches tracked one or two octaves too low are moved up to the played note", "[analysis]") {
    // A doubled period (from a higher note ringing in the room) puts the time-domain track an
    // octave or two below the note; the missing 1st and 3rd harmonics give it away.
    const double sr = 48000.0;
    const int hop = 240;
    auto check = [&](double playedCents, double trackedHz, double expectedHz) {
        SynthNote n;
        n.start = 0.1;
        n.duration = 0.6;
        n.cents = playedCents;
        n.vibratoRate = 5.5;
        n.vibratoDepth = 15.0;
        ViolinSynthOptions opt;
        opt.reverbMix = 0.2;
        const auto s = synthViolin({n}, 0.9, opt);
        const auto& x = s.channels[0];
        std::vector<float> f0(x.size() / hop, 0.0f);
        for (size_t t = 0; t < f0.size(); ++t) {
            const double time = static_cast<double>(t * hop) / sr;
            if (time > 0.15 && time < 0.65) f0[t] = static_cast<float>(trackedHz);
        }
        detail::fixSubOctaves(x.data(), static_cast<std::int64_t>(x.size()), sr, hop, 3800.0, f0);
        for (size_t t = 0; t < f0.size(); ++t) {
            const double time = static_cast<double>(t * hop) / sr;
            if (time > 0.15 && time < 0.65) {
                INFO("played " << playedCents << " tracked " << trackedHz << " frame " << t);
                REQUIRE(f0[t] == static_cast<float>(expectedHz));
            }
        }
    };
    check(6700.0, 196.0, 392.0);  // G4 tracked as G3 -> G4
    check(7900.0, 196.0, 784.0);  // G5 tracked as G3 -> G5
    check(5500.0, 196.0, 196.0);  // a real open G stays where it is
    check(6600.0, 370.0, 370.0);  // a correctly tracked F#4 is untouched
}
