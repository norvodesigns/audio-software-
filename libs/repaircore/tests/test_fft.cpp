#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

#include <cmath>
#include <complex>
#include <vector>

#include "Fft.h"
#include "Common.h"

using namespace repaircore;
using namespace repaircore::detail;

TEST_CASE("Real FFT matches a direct DFT and inverts exactly", "[fft]") {
    for (int n : {8, 64, 2048}) {
        RealFft fft(n);
        std::vector<double> x(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) x[static_cast<size_t>(i)] = std::sin(0.37 * i) + 0.25 * std::cos(1.9 * i) + (i % 7) * 0.01;
        std::vector<std::complex<double>> X(static_cast<size_t>(fft.numBins()));
        fft.forward(x.data(), X.data());
        double worst = 0;
        for (int k = 0; k < fft.numBins(); ++k) {
            std::complex<double> d;
            for (int i = 0; i < n; ++i) d += x[static_cast<size_t>(i)] * std::polar(1.0, -2.0 * kPi * k * i / n);
            worst = std::max(worst, std::abs(d - X[static_cast<size_t>(k)]));
        }
        CHECK(worst < 1e-9 * n);
        std::vector<double> back(static_cast<size_t>(n));
        fft.inverse(X.data(), back.data());
        double err = 0;
        for (int i = 0; i < n; ++i) err = std::max(err, std::abs(back[static_cast<size_t>(i)] - x[static_cast<size_t>(i)]));
        CHECK(err < 1e-12);
    }
}

TEST_CASE("STFT frame bookkeeping covers every sample", "[fft]") {
    StftGrid g(48000.0);
    CHECK(g.fftSize == 2048);
    CHECK(g.firstFrameTouching(0) == -1);
    CHECK(g.frameStart(-1) + g.fftSize > 0);
    CHECK(g.frameStart(-2) + g.fftSize <= 0);
    for (SampleIndex s : {0, 1, 511, 512, 1000, 99999}) {
        const auto a = g.firstFrameTouching(s), b = g.lastFrameTouching(s + 1);
        CHECK(g.frameStart(a) + g.fftSize > s);
        CHECK(g.frameStart(a - 1) + g.fftSize <= s);
        CHECK(g.frameStart(b) <= s);
        CHECK(g.frameStart(b + 1) > s);
        CHECK(b - a + 1 == 4);  // 75 % overlap: every sample lies in four frames
    }
    StftGrid g96(96000.0);
    CHECK(g96.fftSize == 4096);
}
