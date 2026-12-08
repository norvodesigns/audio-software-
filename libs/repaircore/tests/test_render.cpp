#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <cstring>

#include "Common.h"
#include "TestSignals.h"
#include "repaircore/repaircore.h"

using namespace repaircore;
using namespace repaircore::test;
using Catch::Approx;

namespace {

constexpr double sr = 48000.0;

struct Stereo {
    std::vector<float> l, r;
    std::vector<const float*> in() const { return {l.data(), r.data()}; }
    size_t size() const { return l.size(); }
};

Stereo stereoOf(const std::vector<float>& mono, double rightGain = 0.8) {
    Stereo s{mono, mono};
    for (auto& x : s.r) x = static_cast<float>(x * rightGain);
    return s;
}

std::vector<float> monoOf(const Stereo& s) {
    std::vector<float> m(s.size());
    for (size_t i = 0; i < s.size(); ++i) m[i] = 0.5f * (s.l[i] + s.r[i]);
    return m;
}

Stereo renderAll(const PreparedRender& pr, const Stereo& in) {
    Stereo out{std::vector<float>(in.size()), std::vector<float>(in.size())};
    auto src = in.in();
    float* dst[2] = {out.l.data(), out.r.data()};
    const auto n = static_cast<SampleIndex>(in.size());
    pr.render(src.data(), 0, n, 2, 0, n, dst);
    return out;
}

Stereo renderChunked(const PreparedRender& pr, const Stereo& in, SampleIndex chunk) {
    Stereo out{std::vector<float>(in.size()), std::vector<float>(in.size())};
    const auto n = static_cast<SampleIndex>(in.size());
    for (SampleIndex pos = 0; pos < n; pos += chunk) {
        const auto len = std::min(chunk, n - pos);
        const auto need = pr.requiredSourceRange(pos, len);
        REQUIRE(need.start <= pos);
        REQUIRE(need.end >= pos + len);
        // Only the required window is handed over.
        std::vector<float> wl(in.l.begin() + need.start, in.l.begin() + need.end);
        std::vector<float> wr(in.r.begin() + need.start, in.r.begin() + need.end);
        const float* src[2] = {wl.data(), wr.data()};
        float* dst[2] = {out.l.data() + pos, out.r.data() + pos};
        pr.render(src, need.start, need.length(), 2, pos, len, dst);
    }
    return out;
}

Analysis analysisOf(const Stereo& s) {
    const auto m = monoOf(s);
    AnalysisSettings settings;
    return analyse(m.data(), static_cast<SampleIndex>(m.size()), sr, settings);
}

Stereo noisyPhrase(unsigned seed, double seconds = 8.0, double noiseDb = -62.0) {
    auto music = violinPhrase(sr, seconds, seed);
    tools::Rng rng(seed + 100);
    const auto noise = tools::roomNoise(sr, music.size(), rng);
    const double g = std::pow(10.0, noiseDb / 20.0);
    for (size_t i = 0; i < music.size(); ++i) music[i] += static_cast<float>(g * noise[i]);
    return stereoOf(music);
}

}  // namespace

TEST_CASE("An empty edit renders the input unchanged", "[render]") {
    const auto in = noisyPhrase(1, 2.0);
    const auto a = analysisOf(in);
    PreparedRender pr(a, RepairEdit{});
    CHECK(pr.isIdentity());
    CHECK(pr.affectedRange().empty());
    const auto out = renderAll(pr, in);
    CHECK(std::memcmp(out.l.data(), in.l.data(), in.size() * sizeof(float)) == 0);
    CHECK(std::memcmp(out.r.data(), in.r.data(), in.size() * sizeof(float)) == 0);

    RepairEdit zero;
    zero.noise.enabled = true;
    zero.noise.reduceDb = 0.0f;
    HealRegion h;
    h.range = {1000, 20000};
    h.strength = 0.0f;
    zero.heals.push_back(h);
    CHECK(zero.isIdentity());
    CHECK(PreparedRender(a, zero).isIdentity());
}

TEST_CASE("Chunked renders are bit-identical to a full render, and untouched samples are exact", "[render]") {
    const auto in = noisyPhrase(2, 6.0);
    const auto a = analysisOf(in);

    RepairEdit edit;
    HealRegion click;
    click.id = "c";
    click.range = {static_cast<SampleIndex>(1.0 * sr), static_cast<SampleIndex>(1.0 * sr) + 150};
    edit.heals.push_back(click);
    HealRegion box;
    box.id = "h";
    box.range = {static_cast<SampleIndex>(2.0 * sr), static_cast<SampleIndex>(2.6 * sr)};
    box.lowHz = 1500;
    box.highHz = 9000;
    edit.heals.push_back(box);
    HealRegion reduce = box;
    reduce.id = "r";
    reduce.mode = HealMode::reduce;
    reduce.range = {static_cast<SampleIndex>(3.5 * sr), static_cast<SampleIndex>(3.7 * sr)};
    reduce.lowHz = 100;
    reduce.highHz = 0;
    edit.heals.push_back(reduce);

    SECTION("heals only") {
        PreparedRender pr(a, edit);
        const auto full = renderAll(pr, in);
        for (SampleIndex chunk : {4096, 65536, 777}) {
            const auto parts = renderChunked(pr, in, chunk);
            CHECK(std::memcmp(parts.l.data(), full.l.data(), in.size() * sizeof(float)) == 0);
            CHECK(std::memcmp(parts.r.data(), full.r.data(), in.size() * sizeof(float)) == 0);
        }
        const auto aff = pr.affectedRange();
        CHECK(aff.start <= click.range.start);
        CHECK(aff.end >= reduce.range.end);
        for (size_t i = 0; i < in.size(); ++i) {
            const auto s = static_cast<SampleIndex>(i);
            const bool inside = (s >= click.range.start && s < click.range.end)
                                || (s >= box.range.start - 2048 && s < reduce.range.end + 2048);
            if (!inside && (full.l[i] != in.l[i] || full.r[i] != in.r[i])) {
                FAIL("sample " << i << " changed outside the repaired regions");
            }
        }
    }
    SECTION("with noise reduction") {
        edit.noise.enabled = true;
        edit.noise.reduceDb = 12.0f;
        PreparedRender pr(a, edit);
        const auto full = renderAll(pr, in);
        for (SampleIndex chunk : {65536, 3000}) {
            const auto parts = renderChunked(pr, in, chunk);
            CHECK(std::memcmp(parts.l.data(), full.l.data(), in.size() * sizeof(float)) == 0);
            CHECK(std::memcmp(parts.r.data(), full.r.data(), in.size() * sizeof(float)) == 0);
        }
    }
}

TEST_CASE("Click interpolation restores the music under a click", "[render][declick]") {
    std::vector<float> tone(static_cast<size_t>(sr));
    for (size_t i = 0; i < tone.size(); ++i)
        tone[i] = static_cast<float>(0.3 * std::sin(2 * kPi * 440.0 * i / sr) + 0.1 * std::sin(2 * kPi * 1320.0 * i / sr + 0.3));
    tools::Rng rng(5);
    for (auto& x : tone) x += static_cast<float>(0.0003 * rng.gauss());  // a little room noise
    auto clicked = tone;
    const auto click = tools::bowClick(sr, rng);
    const SampleIndex at = 24000;
    tools::addScaled(clicked, at, click, 0.5);
    const auto in = stereoOf(clicked, 1.0);
    const auto a = analysisOf(in);

    RepairEdit edit;
    HealRegion h;
    h.range = {at - 24, at + static_cast<SampleIndex>(click.size()) + 48};  // 13.5 ms
    edit.heals.push_back(h);
    const auto out = renderAll(PreparedRender(a, edit), in);

    const auto from = static_cast<size_t>(h.range.start), to = static_cast<size_t>(h.range.end);
    const double before = diffRmsDb(clicked, tone, from, to);
    const double after = diffRmsDb(out.l, tone, from, to);
    INFO("click " << before << " dB, residual " << after << " dB");
    CHECK(after < before - 30.0);
    CHECK(after < rmsDb(tone, from, to) - 30.0);
}

namespace {
/// Error against a reference, split into bins where the reference music is strong and the rest.
struct SplitError { double musicDb, restDb; };
SplitError splitError(const std::vector<float>& x, const std::vector<float>& ref, SampleIndex from, SampleIndex to) {
    detail::StftGrid g(sr);
    detail::RealFft fft(g.fftSize);
    std::vector<double> sc;
    std::vector<std::complex<double>> X(static_cast<size_t>(g.numBins())), R(static_cast<size_t>(g.numBins()));
    double music = 0, rest = 0;
    const auto n = static_cast<SampleIndex>(x.size());
    for (SampleIndex t = g.firstFrameTouching(from) + 2; t <= g.lastFrameTouching(to) - 2; ++t) {
        detail::analyseFrame(g, fft, x.data(), 0, n, n, t, sc, X.data());
        detail::analyseFrame(g, fft, ref.data(), 0, n, n, t, sc, R.data());
        double peak = 0;
        for (const auto& c : R) peak = std::max(peak, std::norm(c));
        for (size_t k = 1; k < R.size(); ++k) (std::norm(R[k]) > peak * 1e-4 ? music : rest) += std::norm(X[k] - R[k]);
    }
    return {10 * std::log10(music + 1e-30), 10 * std::log10(rest + 1e-30)};
}
}  // namespace

TEST_CASE("Healing a page turn removes it and keeps the notes underneath", "[render][heal]") {
    auto music = noisyPhrase(3, 6.0);
    const auto clean = music;
    tools::Rng rng(9);
    const auto page = tools::pageTurn(sr, 0.6, rng);
    const SampleIndex at = static_cast<SampleIndex>(2.0 * sr);
    tools::addScaled(music.l, at, page, 0.02);
    tools::addScaled(music.r, at, page, 0.016);
    const auto a = analysisOf(music);

    RepairEdit edit;
    HealRegion h;
    h.range = {at - 1000, at + static_cast<SampleIndex>(page.size()) + 1000};
    h.lowHz = 300;
    edit.heals.push_back(h);
    const auto out = renderAll(PreparedRender(a, edit), music);

    // A loud page turn (10 dB under the playing). Above the notes it goes almost entirely; near
    // them the heal is deliberately cautious, as what changes there may be the music (a louder
    // note, another string ringing). Under the partials the notes win and mask what is left.
    const auto before = splitError(music.l, clean.l, at, at + static_cast<SampleIndex>(page.size()));
    const auto after = splitError(out.l, clean.l, at, at + static_cast<SampleIndex>(page.size()));
    INFO("between partials " << before.restDb << " -> " << after.restDb << " dB; on partials " << before.musicDb << " -> " << after.musicDb << " dB");
    CHECK(after.restDb < before.restDb - 7.0);
    CHECK(after.musicDb < before.musicDb + 0.5);
}

TEST_CASE("Keep room tone fills the box with the room; off removes it", "[render][heal]") {
    // A rest with only room noise, and a creak in it.
    auto music = noisyPhrase(4, 6.0, -55.0);
    std::fill(music.l.begin() + static_cast<long>(2.0 * sr), music.l.begin() + static_cast<long>(3.6 * sr), 0.0f);
    tools::Rng nrng(44);
    const auto room = tools::roomNoise(sr, music.size(), nrng);
    for (size_t i = 0; i < music.size(); ++i) music.l[i] += static_cast<float>(std::pow(10.0, -55.0 / 20.0) * room[i]);
    music.r = music.l;
    tools::Rng rng(10);
    const auto creak = tools::chairCreak(sr, 0.5, rng);
    const SampleIndex at = static_cast<SampleIndex>(2.5 * sr);
    tools::addScaled(music.l, at, creak, 0.01);
    music.r = music.l;
    const auto a = analysisOf(music);

    HealRegion h;
    h.range = {at - 500, at + static_cast<SampleIndex>(creak.size()) + 500};
    RepairEdit keep, remove;
    keep.heals.push_back(h);
    h.keepRoomTone = false;
    remove.heals.push_back(h);
    const auto outKeep = renderAll(PreparedRender(a, keep), music);
    const auto outRemove = renderAll(PreparedRender(a, remove), music);

    const auto from = static_cast<size_t>(at) + 4000, to = static_cast<size_t>(at) + creak.size() - 4000;
    const auto roomFrom = static_cast<size_t>(2.05 * sr), roomTo = static_cast<size_t>(2.45 * sr);
    const double roomLevel = rmsDb(music.l, roomFrom, roomTo);
    const double kept = rmsDb(outKeep.l, from, to), removed = rmsDb(outRemove.l, from, to);
    INFO("room " << roomLevel << " dB, with creak " << rmsDb(music.l, from, to) << " dB, kept " << kept << " dB, removed " << removed << " dB");
    CHECK(kept == Approx(roomLevel).margin(3.0));
    CHECK(removed < kept - 4.0);
}

TEST_CASE("Reduce mode turns the box down by the requested amount", "[render][heal]") {
    const auto in = noisyPhrase(5, 4.0, -40.0);
    const auto a = analysisOf(in);
    HealRegion h;
    h.mode = HealMode::reduce;
    h.reduceDb = 18.0f;
    h.range = {static_cast<SampleIndex>(1.0 * sr), static_cast<SampleIndex>(2.0 * sr)};
    RepairEdit edit;
    edit.heals.push_back(h);
    const auto out = renderAll(PreparedRender(a, edit), in);
    const auto from = static_cast<size_t>(1.1 * sr), to = static_cast<size_t>(1.9 * sr);
    CHECK(rmsDb(out.l, from, to) == Approx(rmsDb(in.l, from, to) - 18.0).margin(1.0));
}

TEST_CASE("Noise reduction lowers the noise floor and keeps the music", "[render][noise]") {
    const double noiseDb = -50.0;
    auto music = violinPhrase(sr, 8.0, 6, 3, 1.0);
    const auto clean = music;
    tools::Rng rng(66);
    const auto noise = tools::roomNoise(sr, music.size(), rng);
    for (size_t i = 0; i < music.size(); ++i) music[i] += static_cast<float>(std::pow(10.0, noiseDb / 20.0) * noise[i]);
    const auto in = stereoOf(music, 1.0);
    const auto a = analysisOf(in);

    RepairEdit edit;
    edit.noise.enabled = true;
    edit.noise.reduceDb = 12.0f;
    const auto out = renderAll(PreparedRender(a, edit), in);

    // Find a rest: the quietest 0.4 s of the clean phrase.
    size_t rest = 0;
    double quietest = 1e9;
    for (size_t s = 0; s + static_cast<size_t>(0.4 * sr) < clean.size(); s += 2400) {
        const double l = rmsDb(clean, s, s + static_cast<size_t>(0.4 * sr));
        if (l < quietest) { quietest = l; rest = s; }
    }
    const auto restEnd = rest + static_cast<size_t>(0.4 * sr);
    const double before = rmsDb(in.l, rest, restEnd), after = rmsDb(out.l, rest, restEnd);
    INFO("rest: " << before << " dB -> " << after << " dB");
    CHECK(after == Approx(before - 12.0).margin(2.0));

    // In the notes, the music stays: the change is far below the music (and below the noise removed).
    const double musicLevel = rmsDb(clean, 0, clean.size());
    const double errorBefore = diffRmsDb(in.l, clean, 0, clean.size());
    const double errorAfter = diffRmsDb(out.l, clean, 0, clean.size());
    INFO("music " << musicLevel << " dB, noise " << errorBefore << " dB, error after " << errorAfter << " dB");
    CHECK(errorAfter < errorBefore - 3.0);
}

TEST_CASE("changedRange covers only what an edit changes", "[render]") {
    const auto in = noisyPhrase(7, 4.0);
    const auto a = analysisOf(in);
    RepairEdit e1;
    HealRegion h;
    h.id = "a";
    h.range = {48000, 60000};
    e1.heals.push_back(h);
    auto e2 = e1;
    HealRegion h2 = h;
    h2.id = "b";
    h2.range = {120000, 130000};
    e2.heals.push_back(h2);
    const auto r = changedRange(a, e1, e2);
    CHECK(r.start <= 120000);
    CHECK(r.start > 60000);
    CHECK(r.end >= 130000);
    CHECK(changedRange(a, e1, e1).empty());
    auto e3 = e1;
    e3.noise.enabled = true;
    CHECK(changedRange(a, e1, e3).length() == a.numSamples);
}
