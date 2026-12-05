#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <complex>
#include <random>

#include "Fft.h"
#include "Sinc.h"
#include "TestSignals.h"

using namespace pitchcore;

TEST_CASE("FFT matches a direct DFT", "[utilities]") {
    const int N = 64;
    detail::Fft fft(N);
    std::mt19937 rng(3);
    std::normal_distribution<double> g;
    std::vector<std::complex<double>> x(N), X(N);
    for (auto& v : x) v = {g(rng), g(rng)};
    X = x;
    fft.forward(X.data());
    for (int k = 0; k < N; ++k) {
        std::complex<double> ref = 0;
        for (int n = 0; n < N; ++n) ref += x[n] * std::polar(1.0, -2 * 3.14159265358979323846 * k * n / N);
        REQUIRE(std::abs(ref - X[k]) < 1e-9);
    }
    fft.inverse(X.data());
    for (int n = 0; n < N; ++n) REQUIRE(std::abs(X[n] - x[n]) < 1e-12);
}

TEST_CASE("Windowed-sinc fractional delay is accurate below 18 kHz", "[utilities]") {
    const double sr = 48000.0;
    const auto& sinc = detail::SincInterpolator::instance();
    for (double hz : {100.0, 1000.0, 5000.0, 12000.0, 18000.0}) {
        const auto x = test::sine(hz, 0.05, sr, 1.0);
        double maxErr = 0.0;
        for (double pos = 200.0; pos < 1800.0; pos += 0.371) {
            const double ref = std::sin(2 * 3.14159265358979323846 * hz * pos / sr);
            maxErr = std::max(maxErr, std::abs(sinc.read(x.data(), static_cast<std::int64_t>(x.size()), pos) - ref));
        }
        INFO("frequency " << hz);
        REQUIRE(maxErr < (hz <= 12000.0 ? 2e-4 : 3e-3));
    }
    // Integer positions are exact copies.
    const auto x = test::sine(440.0, 0.01, sr);
    for (int i = 20; i < 400; ++i) REQUIRE(sinc.read(x.data(), static_cast<std::int64_t>(x.size()), i) == x[i]);
}
