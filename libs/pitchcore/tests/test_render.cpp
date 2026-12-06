#include <catch2/catch_test_macros.hpp>
#include <complex>

#include "Fft.h"
#include "TestEdits.h"
#include "TestSignals.h"

using namespace pitchcore;
using namespace pitchcore::test;

namespace {

struct Rendered {
    std::vector<std::vector<float>> channels;
    std::vector<float*> ptrs() {
        std::vector<float*> p;
        for (auto& c : channels) p.push_back(c.data());
        return p;
    }
    std::vector<const float*> cptrs() const {
        std::vector<const float*> p;
        for (const auto& c : channels) p.push_back(c.data());
        return p;
    }
};

Rendered renderFull(const SynthResult& s, const Analysis& a, const PitchEdit& edit) {
    Rendered r;
    r.channels.assign(s.channels.size(), std::vector<float>(static_cast<size_t>(s.numSamples())));
    auto out = r.ptrs();
    renderAll(s.ptrs().data(), static_cast<int>(s.channels.size()), a, edit, out.data());
    return r;
}

Analysis reanalyze(const Rendered& r, double sr) {
    return analyze(r.cptrs().data(), static_cast<int>(r.channels.size()), static_cast<SampleIndex>(r.channels[0].size()), sr);
}

SynthNote note(double start, double dur, double cents, double vibRate = 6.0, double vibDepth = 25.0) {
    SynthNote n;
    n.start = start;
    n.duration = dur;
    n.cents = cents;
    n.vibratoRate = vibRate;
    n.vibratoDepth = vibDepth;
    return n;
}

// Magnitude spectrogram distance (dB) between two signals over frames where `a` is loud.
double logSpectralDistance(const std::vector<float>& a, const std::vector<float>& b, double maxHz, double sr) {
    const int N = 2048;
    detail::Fft fft(N);
    std::vector<std::complex<double>> fa(N), fb(N);
    double total = 0.0;
    int frames = 0;
    const int kMax = static_cast<int>(maxHz / sr * N);
    for (size_t s = 0; s + N <= std::min(a.size(), b.size()); s += N / 2) {
        double e = 0;
        for (int i = 0; i < N; ++i) e += static_cast<double>(a[s + i]) * a[s + i];
        if (e / N < 1e-4) continue;
        for (int i = 0; i < N; ++i) {
            const double w = 0.5 - 0.5 * std::cos(2 * 3.14159265358979323846 * i / N);
            fa[i] = a[s + i] * w;
            fb[i] = b[s + i] * w;
        }
        fft.forward(fa.data());
        fft.forward(fb.data());
        double peak = 1e-12;
        for (int k = 1; k < kMax; ++k) peak = std::max(peak, std::norm(fa[k]));
        double sum = 0;
        for (int k = 1; k < kMax; ++k) {
            // Floor at -60 dB re the frame peak so the comparison focuses on audible partials.
            const double pa = std::max(std::norm(fa[k]), peak * 1e-6), pb = std::max(std::norm(fb[k]), peak * 1e-6);
            const double d = 10.0 * std::log10(pa / pb);
            sum += d * d;
        }
        total += std::sqrt(sum / (kMax - 1));
        ++frames;
    }
    return frames ? total / frames : 0.0;
}

}  // namespace

TEST_CASE("Zero correction leaves audio untouched", "[render]") {
    const auto s = synthViolin({note(0.1, 0.8, 6930)}, 1.0);
    const auto a = analyze(s.ptrs().data(), 1, s.numSamples(), s.sampleRate);
    PitchEdit edit = equalTemperedEdit();
    edit.enabled = false;
    const auto r = renderFull(s, a, edit);
    REQUIRE(r.channels[0] == s.channels[0]);
}

TEST_CASE("Corrected notes land on target and keep their vibrato", "[render]") {
    const std::vector<double> played = {6930, 7065, 7228, 7380};  // +30, -35, +28, -20 cents
    std::vector<SynthNote> notes;
    for (size_t i = 0; i < played.size(); ++i) notes.push_back(note(0.1 + i * 0.7, 0.6, played[i]));
    const auto s = synthViolin(notes, 3.0);
    const auto a = analyze(s.ptrs().data(), 1, s.numSamples(), s.sampleRate);
    REQUIRE(a.notes.size() == played.size());
    PitchEdit edit = equalTemperedEdit();
    const auto r = renderFull(s, a, edit);
    REQUIRE(r.channels[0].size() == s.channels[0].size());
    const auto b = reanalyze(r, s.sampleRate);
    REQUIRE(b.notes.size() == played.size());
    for (size_t i = 0; i < played.size(); ++i) {
        const double target = 100.0 * std::round(played[i] / 100.0);
        INFO("note " << i << " before " << a.notes[i].centerCents << " after " << b.notes[i].centerCents);
        REQUIRE(std::abs(b.notes[i].centerCents - target) < 2.5);
        // Natural vibrato preserved.
        REQUIRE(std::abs(b.notes[i].vibratoDepthCents - a.notes[i].vibratoDepthCents) < 0.15 * a.notes[i].vibratoDepthCents + 1.5);
        INFO("vibrato rate before " << a.notes[i].vibratoRateHz << " after " << b.notes[i].vibratoRateHz);
        REQUIRE(std::abs(b.notes[i].vibratoRateHz - a.notes[i].vibratoRateHz) < 0.4);
        // Timing preserved.
        REQUIRE(std::abs(static_cast<double>(b.notes[i].start - a.notes[i].start)) / s.sampleRate < 0.012);
    }
    // Level preserved.
    REQUIRE(std::abs(20 * std::log10(rms(r.channels[0].data(), r.channels[0].size()) /
                                       rms(s.channels[0].data(), s.channels[0].size()))) < 0.3);
}

TEST_CASE("Large shifts are accurate at all common sample rates", "[render]") {
    for (double sr : {44100.0, 48000.0, 96000.0}) {
        ViolinSynthOptions opt;
        opt.sampleRate = sr;
        const auto s = synthViolin({note(0.1, 0.8, 6600), note(1.0, 0.8, 7600)}, 2.0, opt);
        const auto a = analyze(s.ptrs().data(), 1, s.numSamples(), s.sampleRate);
        REQUIRE(a.notes.size() == 2);
        PitchEdit edit = equalTemperedEdit();
        NoteEdit up, down;
        up.start = a.notes[0].start;
        up.end = a.notes[0].end;
        up.targetCents = 6600 + 300;  // up a minor third
        down.start = a.notes[1].start;
        down.end = a.notes[1].end;
        down.targetCents = 7600 - 500;  // down a fourth
        edit.noteEdits = {up, down};
        const auto r = renderFull(s, a, edit);
        const auto b = reanalyze(r, sr);
        REQUIRE(b.notes.size() == 2);
        INFO("sr " << sr << " got " << b.notes[0].centerCents << ", " << b.notes[1].centerCents);
        REQUIRE(std::abs(b.notes[0].centerCents - 6900) < 3.0);
        REQUIRE(std::abs(b.notes[1].centerCents - 7100) < 3.0);
    }
}

TEST_CASE("Formants (violin body resonances) stay put when pitch moves", "[render]") {
    const auto s = synthViolin({note(0.05, 1.9, 6700, 0.0, 0.0)}, 2.0);
    const auto a = analyze(s.ptrs().data(), 1, s.numSamples(), s.sampleRate);
    REQUIRE(a.notes.size() == 1);
    PitchEdit edit = equalTemperedEdit();
    NoteEdit e;
    e.start = a.notes[0].start;
    e.end = a.notes[0].end;
    e.targetCents = 7100;  // +4 semitones
    edit.noteEdits = {e};
    const auto preserved = renderFull(s, a, edit);
    edit.settings.preserveFormants = false;
    const auto moved = renderFull(s, a, edit);

    // The reference is the same instrument actually playing the new pitch: its body resonances are
    // where the original's were.
    SynthNote target = note(0.05, 1.9, 7100, 0.0, 0.0);
    const auto ideal = synthViolin({target}, 2.0);
    const auto envIdeal = spectralEnvelopeDb(ideal.channels[0], s.sampleRate, 6000, 48, 30);
    const auto envKeep = spectralEnvelopeDb(preserved.channels[0], s.sampleRate, 6000, 48, 30);
    const auto envMove = spectralEnvelopeDb(moved.channels[0], s.sampleRate, 6000, 48, 30);
    auto dist = [](const std::vector<double>& x, const std::vector<double>& y) {
        // 1-6 kHz: above the fundamental, where the bridge hill and upper body modes sit.
        const size_t from = 8;
        double mx = 0, my = 0;
        for (size_t i = from; i < x.size(); ++i) { mx += x[i]; my += y[i]; }
        mx /= (x.size() - from);
        my /= (y.size() - from);
        double d = 0;
        for (size_t i = from; i < x.size(); ++i) d += std::pow((x[i] - mx) - (y[i] - my), 2);
        return std::sqrt(d / (x.size() - from));
    };
    const double keep = dist(envIdeal, envKeep), move = dist(envIdeal, envMove);
    INFO("envelope distance to the real instrument at the new pitch: preserved " << keep << " dB, formants moved " << move << " dB");
    REQUIRE(keep < 2.0);
    REQUIRE(move > 1.8 * keep);
}

TEST_CASE("Vibrato depth can be reduced in the audio", "[render]") {
    const auto s = synthViolin({note(0.1, 1.6, 7100, 5.5, 32.0)}, 1.8);
    const auto a = analyze(s.ptrs().data(), 1, s.numSamples(), s.sampleRate);
    PitchEdit edit = equalTemperedEdit();
    edit.settings.vibratoScale = 0.5;
    const auto r = renderFull(s, a, edit);
    const auto b = reanalyze(r, s.sampleRate);
    REQUIRE(b.notes.size() == 1);
    INFO("depth before " << a.notes[0].vibratoDepthCents << " after " << b.notes[0].vibratoDepthCents);
    REQUIRE(b.notes[0].vibratoDepthCents > 0.38 * a.notes[0].vibratoDepthCents);
    REQUIRE(b.notes[0].vibratoDepthCents < 0.62 * a.notes[0].vibratoDepthCents);
    REQUIRE(std::abs(b.notes[0].centerCents - 7100) < 2.5);
}

TEST_CASE("Stereo: every channel gets the same edit and the image is kept", "[render]") {
    ViolinSynthOptions opt;
    opt.channels = 2;
    opt.stereoDelaySamples = 31;
    opt.reverbMix = 0.25;
    const auto s = synthViolin({note(0.1, 0.9, 6935), note(1.1, 0.9, 7262)}, 2.4, opt);
    const auto a = analyze(s.ptrs().data(), 2, s.numSamples(), s.sampleRate);
    PitchEdit edit = equalTemperedEdit();
    const auto r = renderFull(s, a, edit);
    // Inter-channel delay of the corrected output (cross-correlation peak) is unchanged.
    auto lagOf = [](const std::vector<float>& l, const std::vector<float>& rr) {
        int best = 0;
        double bestV = -1e300;
        for (int lag = -60; lag <= 60; ++lag) {
            double acc = 0;
            for (size_t i = 100; i + 100 < l.size(); i += 3) acc += static_cast<double>(l[i]) * rr[static_cast<size_t>(static_cast<long>(i) + lag)];
            if (acc > bestV) { bestV = acc; best = lag; }
        }
        return best;
    };
    INFO("input lag " << lagOf(s.channels[0], s.channels[1]) << " output lag " << lagOf(r.channels[0], r.channels[1]));
    REQUIRE(std::abs(lagOf(s.channels[0], s.channels[1]) - 31) <= 1);
    REQUIRE(std::abs(lagOf(r.channels[0], r.channels[1]) - lagOf(s.channels[0], s.channels[1])) <= 1);
    // Stronger: each channel's output is exactly what that channel alone would get, i.e. the edit is
    // identical on every channel (sample-for-sample the same grains and timing).
    const auto curve = buildCorrectionCurve(a, edit);
    for (int ch = 0; ch < 2; ++ch) {
        std::vector<float> solo(static_cast<size_t>(s.numSamples()));
        const float* in[1] = {s.channels[static_cast<size_t>(ch)].data()};
        float* out[1] = {solo.data()};
        render(in, 1, a, curve, 0, s.numSamples(), out);
        REQUIRE(solo == r.channels[static_cast<size_t>(ch)]);
    }
    // Both channels end up on target.
    for (int ch = 0; ch < 2; ++ch) {
        const float* p = r.channels[static_cast<size_t>(ch)].data();
        const auto b = analyzeMono(p, s.numSamples(), s.sampleRate);
        REQUIRE(b.notes.size() == 2);
        REQUIRE(std::abs(b.notes[0].centerCents - 6900) < 4.0);
        REQUIRE(std::abs(b.notes[1].centerCents - 7300) < 4.0);
    }
}

TEST_CASE("Any sub-range renders identically to the full render", "[render]") {
    ViolinSynthOptions opt;
    opt.channels = 2;
    opt.stereoDelaySamples = 12;
    std::vector<SynthNote> notes = legatoLine({6930, 7080, 7215}, 0.5, 6.0, 20.0, 0.03, 0.1);
    notes.push_back(note(2.0, 0.6, 6970));
    const auto s = synthViolin(notes, 2.9, opt);
    const auto a = analyze(s.ptrs().data(), 2, s.numSamples(), s.sampleRate);
    PitchEdit edit = equalTemperedEdit();
    const auto curve = buildCorrectionCurve(a, edit);
    const auto full = renderFull(s, a, edit);
    const SampleIndex ranges[][2] = {{0, 1000}, {24000, 4800}, {50000, 30000}, {93000, 20000}, {101234, 5}, {130000, 9000}};
    for (const auto& rg : ranges) {
        std::vector<float> l(static_cast<size_t>(rg[1])), rr(static_cast<size_t>(rg[1]));
        float* out[2] = {l.data(), rr.data()};
        render(s.ptrs().data(), 2, a, curve, rg[0], rg[1], out);
        for (SampleIndex i = 0; i < rg[1]; ++i) {
            INFO("range start " << rg[0] << " offset " << i);
            REQUIRE(l[static_cast<size_t>(i)] == full.channels[0][static_cast<size_t>(rg[0] + i)]);
            REQUIRE(rr[static_cast<size_t>(i)] == full.channels[1][static_cast<size_t>(rg[0] + i)]);
        }
    }

    // Chunked rendering for long takes: only the required window of the source is needed, and the
    // result is still bit-identical (also with a formant shift, where grains are read at another rate).
    for (double formant : {0.0, 350.0}) {
        PitchEdit e = edit;
        e.settings.formantShiftCents = formant;
        const auto c = buildCorrectionCurve(a, e);
        const auto ref = renderFull(s, a, e);
        for (const auto& rg : ranges) {
            const SampleRange need = requiredSourceRange(a, c, rg[0], rg[1]);
            REQUIRE(need.start <= rg[0]);
            REQUIRE(need.end >= std::min<SampleIndex>(s.numSamples(), rg[0] + rg[1]));
            REQUIRE(need.end - need.start <= rg[1] + static_cast<SampleIndex>(0.03 * s.sampleRate));
            std::vector<std::vector<float>> window(2);
            std::vector<const float*> in;
            for (int ch = 0; ch < 2; ++ch) {
                const auto& src = s.channels[static_cast<size_t>(ch)];
                window[static_cast<size_t>(ch)].assign(src.begin() + need.start, src.begin() + need.end);
                in.push_back(window[static_cast<size_t>(ch)].data());
            }
            std::vector<float> l(static_cast<size_t>(rg[1])), rr(static_cast<size_t>(rg[1]));
            float* out[2] = {l.data(), rr.data()};
            renderFromWindow(in.data(), need.start, need.end - need.start, 2, a, c, rg[0], rg[1], out);
            for (SampleIndex i = 0; i < rg[1]; ++i) {
                INFO("formant " << formant << " range start " << rg[0] << " offset " << i);
                REQUIRE(l[static_cast<size_t>(i)] == ref.channels[0][static_cast<size_t>(rg[0] + i)]);
                REQUIRE(rr[static_cast<size_t>(i)] == ref.channels[1][static_cast<size_t>(rg[0] + i)]);
            }
            // Same through a prepared render (marks computed once for all chunks).
            const PreparedRender prepared(a, c);
            const SampleRange need2 = prepared.requiredSourceRange(rg[0], rg[1]);
            REQUIRE(need2.start == need.start);
            REQUIRE(need2.end == need.end);
            std::vector<float> l2(static_cast<size_t>(rg[1])), r2(static_cast<size_t>(rg[1]));
            float* out2[2] = {l2.data(), r2.data()};
            prepared.render(in.data(), need.start, need.end - need.start, 2, rg[0], rg[1], out2);
            REQUIRE(l2 == l);
            REQUIRE(r2 == rr);
        }
    }
}

TEST_CASE("Editing one note only changes a bounded region", "[render]") {
    const auto s = synthViolin({note(0.1, 0.6, 6930), note(1.0, 0.6, 7080), note(1.9, 0.6, 7215)}, 2.8);
    const auto a = analyze(s.ptrs().data(), 1, s.numSamples(), s.sampleRate);
    REQUIRE(a.notes.size() == 3);
    PitchEdit edit = equalTemperedEdit();
    const auto before = buildCorrectionCurve(a, edit);
    NoteEdit e;
    e.start = a.notes[1].start;
    e.end = a.notes[1].end;
    e.targetCents = 7050;
    edit.noteEdits = {e};
    const auto after = buildCorrectionCurve(a, edit);
    const auto range = changedRange(a, before, after);
    REQUIRE_FALSE(range.empty());
    REQUIRE(range.start > a.notes[0].end - static_cast<SampleIndex>(0.25 * s.sampleRate));
    REQUIRE(range.end < a.notes[2].start + static_cast<SampleIndex>(0.05 * s.sampleRate));
    // Outside the range, old and new renders agree.
    std::vector<float> x(static_cast<size_t>(s.numSamples())), y(x.size());
    float* px[1] = {x.data()};
    float* py[1] = {y.data()};
    render(s.ptrs().data(), 1, a, before, 0, s.numSamples(), px);
    render(s.ptrs().data(), 1, a, after, 0, s.numSamples(), py);
    for (SampleIndex i = 0; i < s.numSamples(); ++i)
        if (i < range.start || i >= range.end) REQUIRE(x[static_cast<size_t>(i)] == y[static_cast<size_t>(i)]);
}

TEST_CASE("Correction sounds like the in-tune performance", "[render]") {
    // Same performance (same vibrato jitter) played out of tune and in tune.
    auto make = [](const std::vector<double>& pitches) {
        std::vector<SynthNote> v = legatoLine(pitches, 0.45, 5.8, 22.0, 0.03, 0.1);
        return synthViolin(v, 2.2);
    };
    const auto played = make({6928, 7085, 7238, 7180});
    const auto ideal = make({6900, 7100, 7200, 7200});
    const auto a = analyze(played.ptrs().data(), 1, played.numSamples(), played.sampleRate);
    PitchEdit edit = equalTemperedEdit();
    const auto r = renderFull(played, a, edit);
    const double before = logSpectralDistance(ideal.channels[0], played.channels[0], 5000, played.sampleRate);
    const double after = logSpectralDistance(ideal.channels[0], r.channels[0], 5000, played.sampleRate);
    INFO("spectral distance to the in-tune take: before " << before << " dB, after " << after << " dB");
    REQUIRE(after < 0.6 * before);
}

TEST_CASE("No clicks at note joins", "[render]") {
    const auto s = synthViolin(legatoLine({6930, 7065, 7228}, 0.5, 6.0, 20.0, 0.02, 0.1), 1.8);
    const auto a = analyze(s.ptrs().data(), 1, s.numSamples(), s.sampleRate);
    PitchEdit edit = equalTemperedEdit();
    const auto r = renderFull(s, a, edit);
    // High-frequency energy (second difference) of the output never spikes above the input's.
    auto hf = [](const std::vector<float>& x, size_t at, size_t len) {
        double e = 0;
        for (size_t i = at + 1; i + 1 < at + len; ++i) {
            const double d = x[i + 1] - 2.0 * x[i] + x[i - 1];
            e += d * d;
        }
        return e;
    };
    const size_t block = 256;
    double worst = 0;
    for (size_t at = 4800; at + block < s.channels[0].size() - 4800; at += block) {
        const double ein = hf(s.channels[0], at, block), eout = hf(r.channels[0], at, block);
        if (ein > 1e-7) worst = std::max(worst, eout / ein);
    }
    INFO("worst block high-frequency ratio " << worst);
    REQUIRE(worst < 2.0);
}

TEST_CASE("Render reports progress and can be cancelled", "[render]") {
    const auto s = synthViolin({note(0.1, 2.5, 6930)}, 2.7);
    const auto a = analyze(s.ptrs().data(), 1, s.numSamples(), s.sampleRate);
    PitchEdit edit = equalTemperedEdit();
    std::vector<float> out(static_cast<size_t>(s.numSamples()));
    float* po[1] = {out.data()};
    double last = -1;
    renderAll(s.ptrs().data(), 1, a, edit, po, [&](double p) { last = p; return true; });
    REQUIRE(last == 1.0);
    REQUIRE_THROWS_AS(renderAll(s.ptrs().data(), 1, a, edit, po, [](double p) { return p < 0.2; }), Cancelled);
}
