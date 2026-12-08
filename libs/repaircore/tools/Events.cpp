#include "Events.h"

#include <algorithm>
#include <cmath>

namespace repaircore::tools {

namespace {
constexpr double kPi = 3.14159265358979323846;

/// RBJ biquad.
struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    static Biquad make(int type, double sr, double hz, double q) {
        const double w = 2.0 * kPi * hz / sr, cw = std::cos(w), sw = std::sin(w), alpha = sw / (2.0 * q);
        Biquad f;
        double a0 = 1;
        if (type == 0) {  // low pass
            f.b0 = (1 - cw) / 2; f.b1 = 1 - cw; f.b2 = (1 - cw) / 2; a0 = 1 + alpha; f.a1 = -2 * cw; f.a2 = 1 - alpha;
        } else if (type == 1) {  // high pass
            f.b0 = (1 + cw) / 2; f.b1 = -(1 + cw); f.b2 = (1 + cw) / 2; a0 = 1 + alpha; f.a1 = -2 * cw; f.a2 = 1 - alpha;
        } else {  // band pass (0 dB peak)
            f.b0 = alpha; f.b1 = 0; f.b2 = -alpha; a0 = 1 + alpha; f.a1 = -2 * cw; f.a2 = 1 - alpha;
        }
        f.b0 /= a0; f.b1 /= a0; f.b2 /= a0; f.a1 /= a0; f.a2 /= a0;
        return f;
    }
    double process(double x) {
        const double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

void normaliseRms(std::vector<float>& v) {
    double s = 0;
    for (float x : v) s += double(x) * x;
    const double rms = std::sqrt(s / std::max<size_t>(1, v.size()));
    if (rms > 0) for (auto& x : v) x = static_cast<float>(x / rms);
}

double envelope(double t, double dur, double attack, double release) {
    if (t < 0 || t > dur) return 0.0;
    double e = 1.0;
    if (t < attack) e *= 0.5 - 0.5 * std::cos(kPi * t / attack);
    if (t > dur - release) e *= 0.5 - 0.5 * std::cos(kPi * (dur - t) / release);
    return e;
}
}  // namespace

double Rng::uniform() {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return static_cast<double>(state >> 11) * (1.0 / 9007199254740992.0);
}

double Rng::gauss() {
    const double u1 = std::max(1e-12, uniform()), u2 = uniform();
    return std::sqrt(-2.0 * std::log(u1)) * std::cos(2.0 * kPi * u2);
}

std::vector<float> bowClick(double sr, Rng& rng) {
    const auto n = static_cast<size_t>(0.012 * sr);
    std::vector<float> v(n, 0.0f);
    const double burst = 0.0003 * sr;
    for (size_t i = 0; i < n; ++i) {
        const double t = i / sr;
        double x = i < burst ? rng.gauss() * std::exp(-double(i) / (burst / 3)) : 0.0;
        for (int m = 0; m < 3; ++m) {
            const double f = 600.0 + 1900.0 * ((m + rng.uniform()) / 3.0);
            const double decay = 0.0015 + 0.0025 * rng.uniform();
            x += 0.6 * std::exp(-t / decay) * std::sin(2.0 * kPi * f * t);
        }
        v[i] = static_cast<float>(x);
    }
    float peak = 0;
    for (float x : v) peak = std::max(peak, std::abs(x));
    for (auto& x : v) x /= peak;  // peak 1
    return v;
}

std::vector<float> pageTurn(double sr, double seconds, Rng& rng) {
    const auto n = static_cast<size_t>(seconds * sr);
    std::vector<float> v(n);
    auto hp = Biquad::make(1, sr, 400.0, 0.7), lp = Biquad::make(0, sr, std::min(12000.0, 0.45 * sr), 0.7);
    // Crinkles: short louder bursts at random times on top of the rustle.
    std::vector<double> crinkle(n, 1.0);
    const int count = static_cast<int>(seconds * 30.0);
    for (int c = 0; c < count; ++c) {
        const auto at = static_cast<size_t>(rng.uniform() * n);
        const auto len = static_cast<size_t>((0.002 + 0.004 * rng.uniform()) * sr);
        const double g = std::pow(10.0, (6.0 + 8.0 * rng.uniform()) / 20.0);
        for (size_t i = at; i < std::min(n, at + len); ++i) crinkle[i] = std::max(crinkle[i], g);
    }
    double slow = 0;
    for (size_t i = 0; i < n; ++i) {
        slow = 0.9995 * slow + 0.0005 * rng.gauss() * 40.0;  // slow loudness wander
        const double e = envelope(i / sr, seconds, 0.06, 0.12) * std::pow(10.0, std::clamp(slow, -6.0, 6.0) / 20.0);
        v[i] = static_cast<float>(lp.process(hp.process(rng.gauss())) * e * crinkle[i]);
    }
    normaliseRms(v);
    return v;
}

std::vector<float> chairCreak(double sr, double seconds, Rng& rng) {
    const auto n = static_cast<size_t>(seconds * sr);
    std::vector<float> v(n, 0.0f), pulses(n, 0.0f);
    const double r0 = 40.0 + 80.0 * rng.uniform(), r1 = 60.0 + 140.0 * rng.uniform();
    double phase = 0;
    for (size_t i = 0; i < n; ++i) {
        const double t = i / sr;
        const double rate = r0 + (r1 - r0) * t / seconds;
        phase += rate * (1.0 + 0.15 * rng.gauss()) / sr;
        if (phase >= 1.0) {
            phase -= 1.0;
            pulses[i] = static_cast<float>(0.7 + 0.6 * rng.uniform());
        }
    }
    const double freqs[4] = {250, 520, 900, 1400};
    for (double f0 : freqs) {
        auto bp = Biquad::make(2, sr, f0 * (0.8 + 0.4 * rng.uniform()), 8.0);
        for (size_t i = 0; i < n; ++i) v[i] += static_cast<float>(bp.process(pulses[i]));
    }
    for (size_t i = 0; i < n; ++i) v[i] *= static_cast<float>(envelope(i / sr, seconds, 0.03, 0.08));
    normaliseRms(v);
    return v;
}

std::vector<float> breath(double sr, double seconds, Rng& rng) {
    const auto n = static_cast<size_t>(seconds * sr);
    std::vector<float> v(n);
    auto f1 = Biquad::make(2, sr, 1200.0, 2.5), f2 = Biquad::make(2, sr, 2600.0, 3.0), lp = Biquad::make(0, sr, 5000.0, 0.7);
    for (size_t i = 0; i < n; ++i) {
        const double x = rng.gauss();
        const double y = lp.process(f1.process(x) + 0.7 * f2.process(x) + 0.05 * x);
        const double e = std::sin(kPi * (i / sr) / seconds);
        v[i] = static_cast<float>(y * e * e);
    }
    normaliseRms(v);
    return v;
}

std::vector<float> cough(double sr, Rng& rng) {
    const double burst = 0.16, gap = 0.12;
    const auto n = static_cast<size_t>((2 * burst + gap) * sr);
    std::vector<float> v(n, 0.0f);
    auto f1 = Biquad::make(2, sr, 500.0, 4.0), f2 = Biquad::make(2, sr, 1500.0, 5.0), f3 = Biquad::make(2, sr, 2500.0, 6.0);
    double phase = 0;
    for (size_t i = 0; i < n; ++i) {
        const double t = i / sr;
        const double local = t < burst ? t : t - burst - gap;
        if (local < 0 || local > burst) continue;
        const double e = std::exp(-local / 0.05) * (1.0 - std::exp(-local / 0.004));
        phase += 150.0 / sr;
        const double glottal = phase >= 1.0 ? (phase -= 1.0, 1.0) : 0.0;
        const double x = 3.0 * glottal + 0.6 * rng.gauss();
        v[i] = static_cast<float>(e * (f1.process(x) + 0.8 * f2.process(x) + 0.6 * f3.process(x)));
    }
    normaliseRms(v);
    return v;
}

std::vector<float> rumble(double sr, double seconds, Rng& rng) {
    const auto n = static_cast<size_t>(seconds * sr);
    std::vector<float> v(n);
    auto lp = Biquad::make(0, sr, 80.0, 0.7), lp2 = Biquad::make(0, sr, 80.0, 0.7), hp = Biquad::make(1, sr, 25.0, 0.7);
    for (size_t i = 0; i < n; ++i)
        v[i] = static_cast<float>(hp.process(lp2.process(lp.process(rng.gauss()))) * envelope(i / sr, seconds, 0.3, 0.4));
    normaliseRms(v);
    return v;
}

std::vector<float> roomNoise(double sr, size_t n, Rng& rng) {
    // Pink-ish hiss (Kellet's filter), air-handling rumble and a little mains hum.
    std::vector<float> v(n);
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
    auto lp = Biquad::make(0, sr, 120.0, 0.7);
    for (size_t i = 0; i < n; ++i) {
        const double w = rng.gauss();
        b0 = 0.99886 * b0 + w * 0.0555179; b1 = 0.99332 * b1 + w * 0.0750759; b2 = 0.96900 * b2 + w * 0.1538520;
        b3 = 0.86650 * b3 + w * 0.3104856; b4 = 0.55000 * b4 + w * 0.5329522; b5 = -0.7616 * b5 - w * 0.0168980;
        const double pink = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362) * 0.11;
        b6 = w * 0.115926;
        const double t = i / sr;
        const double hum = 0.02 * std::sin(2 * kPi * 50 * t) + 0.01 * std::sin(2 * kPi * 100 * t) + 0.006 * std::sin(2 * kPi * 150 * t);
        v[i] = static_cast<float>(pink + 1.5 * lp.process(rng.gauss()) + hum);
    }
    normaliseRms(v);
    return v;
}

void addScaled(std::vector<float>& dst, std::int64_t at, const std::vector<float>& ev, double gain) {
    for (size_t i = 0; i < ev.size(); ++i) {
        const auto s = at + static_cast<std::int64_t>(i);
        if (s >= 0 && s < static_cast<std::int64_t>(dst.size())) dst[static_cast<size_t>(s)] += static_cast<float>(gain * ev[i]);
    }
}

}  // namespace repaircore::tools
