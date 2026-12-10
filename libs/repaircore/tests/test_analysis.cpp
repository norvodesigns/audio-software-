#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <map>

#include "TestSignals.h"
#include "repaircore/repaircore.h"

using namespace repaircore;
using namespace repaircore::test;
using Catch::Approx;

namespace {
constexpr double sr = 48000.0;

std::vector<float> whiteNoise(size_t n, double rms, unsigned seed) {
    tools::Rng rng(seed);
    std::vector<float> v(n);
    for (auto& x : v) x = static_cast<float>(rms * rng.gauss());
    return v;
}
}  // namespace

TEST_CASE("Room tone of steady noise is its level", "[analysis]") {
    const double rms = 0.001;  // -60 dBFS
    const auto noise = whiteNoise(static_cast<size_t>(10 * sr), rms, 1);
    const auto a = analyse(noise.data(), static_cast<SampleIndex>(noise.size()), sr);
    const double expected = 20.0 * std::log10(rms);
    for (double hz : {100.0, 1000.0, 5000.0, 15000.0}) CHECK(a.roomTone.levelAt(hz) == Approx(expected).margin(1.0));
    CHECK(a.events.empty());

    const float* ch[1] = {noise.data()};
    const auto learned = estimateNoiseProfile(ch, 1, static_cast<SampleIndex>(sr), sr);
    for (double hz : {100.0, 1000.0, 5000.0, 15000.0}) CHECK(learned.levelAt(hz) == Approx(expected).margin(1.0));
    // Shorter than a frame still works.
    const auto tiny = estimateNoiseProfile(ch, 1, 1000, sr);
    CHECK(tiny.levelAt(1000.0) == Approx(expected).margin(3.0));
}

TEST_CASE("Room tone under music is the noise, not the music", "[analysis]") {
    auto music = violinPhrase(sr, 12.0, 21);
    tools::Rng rng(22);
    const auto noise = tools::roomNoise(sr, music.size(), rng);
    const double g = std::pow(10.0, -60.0 / 20.0);
    for (size_t i = 0; i < music.size(); ++i) music[i] += static_cast<float>(g * noise[i]);
    const auto a = analyse(music.data(), static_cast<SampleIndex>(music.size()), sr);

    std::vector<float> scaled(noise.size());
    for (size_t i = 0; i < noise.size(); ++i) scaled[i] = static_cast<float>(g * noise[i]);
    const float* ch[1] = {scaled.data()};
    const auto truth = estimateNoiseProfile(ch, 1, static_cast<SampleIndex>(scaled.size()), sr);
    for (double hz : {300.0, 1000.0, 3000.0, 8000.0}) {
        INFO(hz << " Hz: found " << a.roomTone.levelAt(hz) << " dB, truth " << truth.levelAt(hz) << " dB");
        CHECK(a.roomTone.levelAt(hz) == Approx(truth.levelAt(hz)).margin(3.0));
    }
}

TEST_CASE("Clean playing has no noises to repair", "[analysis][detect]") {
    for (unsigned seed : {31u, 32u, 33u}) {
        auto music = violinPhrase(sr, 15.0, seed);
        tools::Rng rng(seed + 7);
        const auto noise = tools::roomNoise(sr, music.size(), rng);
        for (size_t i = 0; i < music.size(); ++i) music[i] += static_cast<float>(0.0005 * noise[i]);
        const auto a = analyse(music.data(), static_cast<SampleIndex>(music.size()), sr);
        for (const auto& e : a.events) UNSCOPED_INFO(toString(e.kind) << " at " << e.range.start / sr << " s, " << e.levelDb << " dB");
        CHECK(a.events.size() <= 1);
    }
}

TEST_CASE("Noises are found and named", "[analysis][detect]") {
    auto music = violinPhrase(sr, 26.0, 41, 3, 1.2);
    tools::Rng nrng(42);
    const auto room = tools::roomNoise(sr, music.size(), nrng);
    for (size_t i = 0; i < music.size(); ++i) music[i] += static_cast<float>(0.0005 * room[i]);

    struct Planted { EventKind kind; double at; std::vector<float> sound; double gain; };
    tools::Rng rng(43);
    std::vector<Planted> planted = {
        {EventKind::pageTurn, 2.0, tools::pageTurn(sr, 0.7, rng), 0.012},
        {EventKind::click, 5.03, tools::bowClick(sr, rng), 0.12},
        {EventKind::creak, 8.0, tools::chairCreak(sr, 0.45, rng), 0.01},
        {EventKind::breath, 11.0, tools::breath(sr, 0.6, rng), 0.006},
        {EventKind::cough, 14.0, tools::cough(sr, rng), 0.08},
        {EventKind::rumble, 17.0, tools::rumble(sr, 2.0, rng), 0.02},
        {EventKind::click, 21.37, tools::bowClick(sr, rng), 0.1},
        {EventKind::pageTurn, 23.5, tools::pageTurn(sr, 0.9, rng), 0.01},
    };
    for (const auto& p : planted) tools::addScaled(music, static_cast<SampleIndex>(p.at * sr), p.sound, p.gain);

    const auto a = analyse(music.data(), static_cast<SampleIndex>(music.size()), sr);
    for (const auto& e : a.events)
        UNSCOPED_INFO("found " << toString(e.kind) << " " << e.range.start / sr << "-" << e.range.end / sr << " s, " << e.levelDb << " dB");

    int found = 0, named = 0;
    for (const auto& p : planted) {
        const SampleRange truth{static_cast<SampleIndex>(p.at * sr), static_cast<SampleIndex>(p.at * sr) + static_cast<SampleIndex>(p.sound.size())};
        const DetectedEvent* hit = nullptr;
        for (const auto& e : a.events)
            if (e.range.overlaps(truth)) hit = &e;
        UNSCOPED_INFO(toString(p.kind) << " at " << p.at << " s: " << (hit ? toString(hit->kind) : "missed"));
        if (hit) {
            ++found;
            if (hit->kind == p.kind) ++named;
            // Breaths and creaks fade in and out over 50-100 ms; their faint ends may be left out.
            const bool fades = p.kind == EventKind::breath || p.kind == EventKind::creak;
            const auto slack = static_cast<SampleIndex>((fades ? 0.1 : 0.03) * sr);
            CHECK(hit->range.start <= truth.start + slack);
            CHECK(hit->range.end >= truth.end - slack);
        }
    }
    CHECK(found >= 7);
    CHECK(named >= 6);
    CHECK(a.events.size() <= planted.size() + 1);
}

TEST_CASE("Notes that start after a rest aren't clicks", "[analysis][detect]") {
    // Short notes with 50 ms (and, like spiccato, 8 ms) attacks every 0.6 s, after digital silence
    // or room noise.
    for (double attack : {0.05, 0.008})
        for (bool silence : {true, false}) {
            const size_t n = static_cast<size_t>(15.0 * sr);
            std::vector<float> x(n, 0.0f);
            tools::Rng rng(5);
            const auto room = tools::roomNoise(sr, n, rng);
            if (!silence)
                for (size_t i = 0; i < n; ++i) x[i] = static_cast<float>(0.0005 * room[i]);
            const double freqs[] = {392.0, 440.0, 493.9, 523.3, 587.3, 659.3};
            int note = 0;
            for (double t0 = 0.3; t0 + 0.5 < 15.0; t0 += 0.6, ++note) {
                const double f0 = freqs[note % 6], len = 0.4;
                const auto s0 = static_cast<size_t>(t0 * sr);
                for (size_t i = 0; i < static_cast<size_t>(len * sr); ++i) {
                    const double t = static_cast<double>(i) / sr;
                    const double env = std::min({1.0, t / attack, (len - t) / 0.05});
                    double s = 0.0;
                    for (int h = 1; h <= 12; ++h) s += std::sin(2.0 * 3.14159265358979 * h * f0 * t) / h;
                    x[s0 + i] += static_cast<float>(0.1 * env * s);
                }
            }
            const auto a = analyse(x.data(), static_cast<SampleIndex>(n), sr);
            int clicks = 0;
            for (const auto& e : a.events) {
                UNSCOPED_INFO(toString(e.kind) << " at " << e.range.start / sr << " s, " << e.levelDb << " dB");
                clicks += e.kind == EventKind::click ? 1 : 0;
            }
            INFO("attack " << attack * 1000 << " ms, " << (silence ? "digital silence" : "room noise") << " between notes");
            CHECK(clicks == 0);
        }
}

TEST_CASE("Noises under the playing are named for what they are", "[analysis][detect]") {
    // Continuous playing (no rests), with each noise at a level like the ones it has in real
    // recordings relative to the playing around it. Under music, a cough barely lifts the
    // total level and a rumble shares its band with the music's own low end, so they are named
    // by what they add; a click the waveform model misses still shows as a short broadband
    // burst; a creak that crackles on is a creak, not a click.
    auto music = violinPhrase(sr, 24.0, 77, 1000, 0.0);
    tools::Rng nrng(78);
    const auto room = tools::roomNoise(sr, music.size(), nrng);
    for (size_t i = 0; i < music.size(); ++i) music[i] += static_cast<float>(0.0005 * room[i]);

    struct Planted { EventKind kind; double at; std::vector<float> sound; double relDb; };
    tools::Rng rng(79);
    std::vector<Planted> planted = {
        {EventKind::cough, 3.0, tools::cough(sr, rng), -8.0},
        {EventKind::rumble, 6.0, tools::rumble(sr, 1.6, rng), -14.0},
        {EventKind::pageTurn, 10.0, tools::pageTurn(sr, 0.8, rng), -18.0},
        {EventKind::cough, 13.5, tools::cough(sr, rng), -10.0},
        {EventKind::rumble, 16.5, tools::rumble(sr, 1.2, rng), -16.0},
        {EventKind::cough, 20.5, tools::cough(sr, rng), -6.0},
    };
    for (const auto& p : planted) {
        const auto at = static_cast<size_t>(p.at * sr);
        const double local = rmsDb(music, at - static_cast<size_t>(sr), at + p.sound.size() + static_cast<size_t>(sr));
        tools::addScaled(music, static_cast<SampleIndex>(at), p.sound, std::pow(10.0, (local + p.relDb) / 20.0));
    }

    const auto a = analyse(music.data(), static_cast<SampleIndex>(music.size()), sr);
    for (const auto& e : a.events)
        UNSCOPED_INFO("found " << toString(e.kind) << " " << e.range.start / sr << "-" << e.range.end / sr << " s, " << e.levelDb << " dB");
    for (const auto& p : planted) {
        const SampleRange truth{static_cast<SampleIndex>(p.at * sr), static_cast<SampleIndex>(p.at * sr) + static_cast<SampleIndex>(p.sound.size())};
        const DetectedEvent* hit = nullptr;
        for (const auto& e : a.events)
            if (e.range.overlaps(truth)) hit = &e;
        INFO(toString(p.kind) << " at " << p.at << " s: " << (hit ? toString(hit->kind) : "missed"));
        REQUIRE(hit != nullptr);
        CHECK(hit->kind == p.kind);
    }
    CHECK(a.events.size() <= planted.size() + 1);
}

namespace {
/// Fast legato playing as a room records it: the note before rings on under each new one, so
/// windows across a change hold two notes, and every fifth note or so starts with a hard,
/// scratchy accent.
std::vector<float> fastLegato(double sr, double seconds, unsigned seed) {
    tools::Rng rng(seed);
    const auto n = static_cast<size_t>(seconds * sr);
    std::vector<float> out(n, 0.0f);
    const double scale[] = {293.66, 329.63, 369.99, 392.0, 440.0, 493.88, 554.37, 587.33, 659.26, 739.99};
    const double ring = 0.4;
    double t = 0.3;
    while (t < seconds - 0.5) {
        const double dur = 0.11 + 0.12 * rng.uniform();
        const double f0 = scale[static_cast<int>(rng.uniform() * 10)];
        const double scratch = rng.uniform() < 0.2 ? 1.0 : 0.02;
        double phase = 0;
        const auto s0 = static_cast<size_t>(t * sr), s1 = std::min(n, static_cast<size_t>((t + dur + ring) * sr));
        for (size_t i = s0; i < s1; ++i) {
            const double lt = (i - s0) / sr;
            const double env = std::min(1.0, lt / 0.015) * (lt < dur ? 1.0 : std::exp(-(lt - dur) / (ring / 4)));
            const double f = f0 * std::pow(2.0, 15.0 * std::sin(2 * kPi * 5.5 * lt) / 1200.0);
            phase += f / sr;
            double x = 0;
            for (int h = 1; h <= 14 && h * f < 0.45 * sr; ++h) x += std::sin(2 * kPi * h * phase) / std::pow(h, 1.1);
            x += 0.01 * rng.gauss();                                          // bow noise
            if (lt < 0.06) x += scratch * std::exp(-lt / 0.015) * rng.gauss();  // the attack
            out[i] += static_cast<float>(0.08 * env * x);
        }
        t += dur;
    }
    tools::Rng nrng(seed + 1);
    const auto room = tools::roomNoise(sr, n, nrng);
    for (size_t i = 0; i < n; ++i) out[i] += static_cast<float>(0.0005 * room[i]);
    return out;
}
}  // namespace

TEST_CASE("Accents in fast legato playing aren't noises, and a cough among them is still found", "[analysis][detect]") {
    // Real recordings of fast passages showed several "noises" a minute that were the playing
    // itself: hard attacks, and windows holding two notes at a change. Each change is judged
    // against what changes usually bring in the recording, unless a noise lifts most bands at once.
    for (unsigned seed : {92u, 94u}) {
        auto music = fastLegato(sr, 30.0, seed);
        {
            const auto a = analyse(music.data(), static_cast<SampleIndex>(music.size()), sr);
            for (const auto& e : a.events) UNSCOPED_INFO("seed " << seed << ": found " << toString(e.kind) << " at " << e.range.start / sr << " s");
            CHECK(a.events.size() <= 2);
        }

        tools::Rng rng(seed + 2);
        const auto cough = tools::cough(sr, rng);
        const double times[] = {9.0, 21.0};
        for (double at : times) {
            const auto s = static_cast<size_t>(at * sr);
            const double local = rmsDb(music, s - static_cast<size_t>(sr), s + cough.size() + static_cast<size_t>(sr));
            tools::addScaled(music, static_cast<SampleIndex>(s), cough, std::pow(10.0, (local - 10.0) / 20.0));
        }
        const auto a = analyse(music.data(), static_cast<SampleIndex>(music.size()), sr);
        for (const auto& e : a.events) UNSCOPED_INFO("seed " << seed << " with coughs: found " << toString(e.kind) << " at " << e.range.start / sr << " s");
        for (double at : times) {
            const SampleRange truth{static_cast<SampleIndex>(at * sr), static_cast<SampleIndex>(at * sr) + static_cast<SampleIndex>(cough.size())};
            const DetectedEvent* hit = nullptr;
            for (const auto& e : a.events)
                if (e.range.overlaps(truth)) hit = &e;
            INFO("seed " << seed << ", cough at " << at << " s: " << (hit ? toString(hit->kind) : "missed"));
            CHECK(hit != nullptr);
        }
        CHECK(a.events.size() <= 4);
    }
}

namespace {
/// Soft single notes, each followed by a loud three-note chord whose attack crunches (a burst of
/// bow noise across the spectrum as the bow bites into three strings), over faint room noise.
std::vector<float> softNotesAndChords(double sr, double seconds, unsigned seed) {
    tools::Rng rng(seed);
    const auto n = static_cast<size_t>(seconds * sr);
    std::vector<float> out(n, 0.0f);
    const double soft[] = {587.33, 659.26, 739.99, 783.99};
    const double chord[][3] = {{196.0, 293.66, 493.88}, {220.0, 329.63, 554.37}, {293.66, 440.0, 739.99}};
    auto note = [&](double t0, double dur, double f0, double gain, double crunch) {
        double phase = 0, rasp = 0;
        const auto s0 = static_cast<size_t>(t0 * sr), s1 = std::min(n, static_cast<size_t>((t0 + dur) * sr));
        for (size_t i = s0; i < s1; ++i) {
            const double lt = (i - s0) / sr;
            const double env = std::min(1.0, lt / 0.02) * std::min(1.0, (dur - lt) / 0.05);
            const double f = f0 * std::pow(2.0, 14.0 * std::sin(2 * kPi * 5.5 * lt) / 1200.0);
            phase += f / sr;
            double x = 0;
            for (int h = 1; h <= 12 && h * f < 0.45 * sr; ++h) x += std::sin(2 * kPi * h * phase) / std::pow(h, 1.1);
            x += 0.01 * rng.gauss();                                         // bow noise
            rasp += 0.45 * (rng.gauss() - rasp);  // the attack's rasp: little above 6 kHz
            if (lt < 0.15) x += crunch * std::exp(-lt / 0.04) * rasp;
            out[i] += static_cast<float>(gain * env * x);
        }
    };
    double t = 0.3;
    for (int k = 0; t < seconds - 2.0; ++k) {
        note(t, 0.9, soft[k % 4], 0.012, 0.0);
        t += 0.9;
        for (double f0 : chord[k % 3]) note(t, 1.1, f0, 0.07, 0.5);
        t += 1.1;
    }
    tools::Rng nrng(seed + 1);
    const auto room = tools::roomNoise(sr, n, nrng);
    for (size_t i = 0; i < n; ++i) out[i] += static_cast<float>(0.0005 * room[i]);
    return out;
}
}  // namespace

TEST_CASE("The crunch of a loud chord isn't a cough, and a cough over a held chord is", "[analysis][detect]") {
    // A loud chord after a soft note starts with a burst of bow noise across the spectrum, much
    // like a cough; the playing swelling by 12 dB or more to loud notes across it tells it apart.
    auto music = softNotesAndChords(sr, 24.0, 61);
    {
        const auto a = analyse(music.data(), static_cast<SampleIndex>(music.size()), sr);
        for (const auto& e : a.events) UNSCOPED_INFO("found " << toString(e.kind) << " at " << e.range.start / sr << " s");
        CHECK(a.events.size() <= 1);
    }
    tools::Rng rng(62);
    const auto cough = tools::cough(sr, rng);
    const double at = 9.6;  // in the middle of the fifth chord
    const auto s = static_cast<size_t>(at * sr);
    const double local = rmsDb(music, s - static_cast<size_t>(sr / 2), s + cough.size());
    tools::addScaled(music, static_cast<SampleIndex>(s), cough, std::pow(10.0, (local - 8.0) / 20.0));
    const auto a = analyse(music.data(), static_cast<SampleIndex>(music.size()), sr);
    for (const auto& e : a.events) UNSCOPED_INFO("with a cough: found " << toString(e.kind) << " at " << e.range.start / sr << " s");
    const SampleRange truth{static_cast<SampleIndex>(s), static_cast<SampleIndex>(s + cough.size())};
    const DetectedEvent* hit = nullptr;
    for (const auto& e : a.events)
        if (e.range.overlaps(truth)) hit = &e;
    REQUIRE(hit != nullptr);
    CHECK(hit->kind == EventKind::cough);
}

TEST_CASE("A take that fades out to digital silence has no noises in the fade", "[analysis][detect]") {
    // Where the background falls to digital silence, the faintest hiss would rise far above it:
    // the background is never taken below the quietest the band gets anywhere in the take.
    auto music = violinPhrase(sr, 40.0, 71);
    tools::Rng rng(72);
    const auto room = tools::roomNoise(sr, music.size(), rng);
    for (size_t i = 0; i < music.size(); ++i) music[i] += static_cast<float>(0.0005 * room[i]);
    const auto fadeFrom = static_cast<size_t>(36.3 * sr), silentFrom = static_cast<size_t>(37.5 * sr);
    for (size_t i = fadeFrom; i < music.size(); ++i)
        music[i] *= i >= silentFrom ? 0.0f : static_cast<float>(std::pow(1.0 - double(i - fadeFrom) / double(silentFrom - fadeFrom), 3.0));
    // The tail of the room's hiss in the silence, as a fade-out with dither leaves it.
    for (size_t i = silentFrom; i < silentFrom + static_cast<size_t>(0.3 * sr); ++i)
        music[i] += static_cast<float>(3e-6 * room[i]);
    const auto a = analyse(music.data(), static_cast<SampleIndex>(music.size()), sr);
    for (const auto& e : a.events) UNSCOPED_INFO("found " << toString(e.kind) << " at " << e.range.start / sr << " s");
    for (const auto& e : a.events) CHECK(e.range.end < static_cast<SampleIndex>(fadeFrom));
}

TEST_CASE("Breaths under continuous playing are found, and the bow's own noise isn't one", "[analysis][detect]") {
    // A breath 15 dB under the playing barely changes any broad band, but it fills the gaps
    // between the partials; the playing with no breaths in it has nothing to report.
    auto music = violinPhrase(sr, 24.0, 61, 1000, 0.0);
    tools::Rng nrng(62);
    const auto room = tools::roomNoise(sr, music.size(), nrng);
    for (size_t i = 0; i < music.size(); ++i) music[i] += static_cast<float>(0.0005 * room[i]);
    {
        const auto a = analyse(music.data(), static_cast<SampleIndex>(music.size()), sr);
        for (const auto& e : a.events) UNSCOPED_INFO("clean: found " << toString(e.kind) << " at " << e.range.start / sr << " s");
        CHECK(a.events.size() <= 1);
    }

    tools::Rng rng(63);
    const double times[] = {4.0, 11.0, 18.0};
    std::vector<SampleRange> truths;
    for (double at : times) {
        const auto breath = tools::breath(sr, 0.7, rng);
        const auto s = static_cast<size_t>(at * sr);
        const double local = rmsDb(music, s - static_cast<size_t>(sr), s + breath.size() + static_cast<size_t>(sr));
        tools::addScaled(music, static_cast<SampleIndex>(s), breath, std::pow(10.0, (local - 15.0) / 20.0));
        truths.push_back({static_cast<SampleIndex>(s), static_cast<SampleIndex>(s + breath.size())});
    }
    const auto a = analyse(music.data(), static_cast<SampleIndex>(music.size()), sr);
    for (const auto& e : a.events) UNSCOPED_INFO("found " << toString(e.kind) << " " << e.range.start / sr << "-" << e.range.end / sr << " s");
    for (const auto& truth : truths) {
        const DetectedEvent* hit = nullptr;
        for (const auto& e : a.events)
            if (e.range.overlaps(truth)) hit = &e;
        INFO("breath at " << truth.start / sr << " s: " << (hit ? toString(hit->kind) : "missed"));
        REQUIRE(hit != nullptr);
        CHECK(hit->kind == EventKind::breath);
        // The heal box covers most of it.
        const SampleIndex covered = std::min(hit->range.end, truth.end) - std::max(hit->range.start, truth.start);
        CHECK(covered >= truth.length() / 2);
    }
    CHECK(a.events.size() <= truths.size() + 1);
}
