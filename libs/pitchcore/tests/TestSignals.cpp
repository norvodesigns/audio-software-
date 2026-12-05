#include "TestSignals.h"

#include <algorithm>
#include <complex>
#include <random>

#include "Fft.h"

namespace pitchcore::test {

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    static Biquad bandpass(double sr, double f, double q) {
        Biquad b;
        const double w0 = 2 * kPi * f / sr, alpha = std::sin(w0) / (2 * q), a0 = 1 + alpha;
        b.b0 = alpha / a0;
        b.b1 = 0;
        b.b2 = -alpha / a0;
        b.a1 = -2 * std::cos(w0) / a0;
        b.a2 = (1 - alpha) / a0;
        return b;
    }
    double process(double x) {
        const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = x; y2 = y1; y1 = y;
        return y;
    }
};

double smooth(double x) {
    x = std::clamp(x, 0.0, 1.0);
    return 0.5 - 0.5 * std::cos(kPi * x);
}

void convolve(std::vector<double>& x, const std::vector<double>& h) {
    const int n = static_cast<int>(x.size() + h.size());
    const int N = detail::Fft::nextPowerOfTwo(n);
    detail::Fft fft(N);
    std::vector<std::complex<double>> a(static_cast<size_t>(N)), b(static_cast<size_t>(N));
    for (size_t i = 0; i < x.size(); ++i) a[i] = x[i];
    for (size_t i = 0; i < h.size(); ++i) b[i] = h[i];
    fft.forward(a.data());
    fft.forward(b.data());
    for (int i = 0; i < N; ++i) a[static_cast<size_t>(i)] *= b[static_cast<size_t>(i)];
    fft.inverse(a.data());
    for (size_t i = 0; i < x.size(); ++i) x[i] = a[i].real();
}

}  // namespace

SynthResult synthViolin(const std::vector<SynthNote>& notes, double totalSeconds, const ViolinSynthOptions& opt) {
    const double sr = opt.sampleRate;
    const size_t N = static_cast<size_t>(totalSeconds * sr);
    SynthResult r;
    r.sampleRate = sr;
    r.truthCents.assign(N, NAN);
    std::vector<double> amp(N, 0.0);
    std::mt19937 rng(opt.seed);
    std::normal_distribution<double> gauss(0.0, 1.0);

    // Pitch and amplitude curves.
    double prevCents = notes.empty() ? 6900.0 : notes.front().cents;
    for (const auto& n : notes) {
        const size_t s0 = static_cast<size_t>(n.start * sr);
        const size_t s1 = std::min(N, static_cast<size_t>((n.start + n.duration) * sr));
        double vibPhase = 0.0;
        double rateWalk = 0.0, depthWalk = 0.0;
        for (size_t i = s0; i < s1; ++i) {
            const double t = (i - s0) / sr;
            if (opt.jitter && (i % 64) == 0) {
                rateWalk = 0.995 * rateWalk + 0.02 * gauss(rng);
                depthWalk = 0.995 * depthWalk + 0.01 * gauss(rng);
            }
            const double rate = n.vibratoRate * (1.0 + std::clamp(rateWalk, -0.06, 0.06));
            vibPhase += 2 * kPi * rate / sr;
            const double depth = n.vibratoDepth * smooth((t - n.vibratoDelay * 0.3) / std::max(1e-6, n.vibratoDelay)) *
                                 (1.0 + std::clamp(depthWalk, -0.15, 0.15));
            double c = n.cents + n.driftCents * t / n.duration + depth * std::sin(vibPhase);
            if (n.glideIn > 0.0 && t < n.glideIn) c = prevCents + (c - prevCents) * smooth(t / n.glideIn);
            r.truthCents[i] = c;
            const double env = smooth(t / n.attack) * smooth((n.duration - t) / n.release);
            amp[i] = std::max(amp[i], n.amplitude * env);
        }
        prevCents = n.cents + n.driftCents;
    }
    // Hold pitch through legato joins (truth stays defined while sound continues).
    for (size_t i = 1; i < N; ++i)
        if (std::isnan(r.truthCents[i]) && amp[i] > 0.0) r.truthCents[i] = r.truthCents[i - 1];

    // Harmonic source (Helmholtz motion ~ sawtooth spectrum).
    std::vector<double> src(N, 0.0);
    std::uniform_real_distribution<double> uni(0.0, 2 * kPi);
    std::vector<std::complex<double>> coef(400);
    for (size_t k = 0; k < coef.size(); ++k) coef[k] = std::polar(1.0 / (k + 1.0), uni(rng));
    double phase = 0.0;
    double lastF = 440.0;
    for (size_t i = 0; i < N; ++i) {
        const double c = r.truthCents[i];
        const double f = std::isnan(c) ? lastF : centsToHz(c);
        lastF = f;
        phase += f / sr;
        phase -= std::floor(phase);
        if (amp[i] <= 0.0) continue;
        const std::complex<double> z = std::polar(1.0, 2 * kPi * phase);
        std::complex<double> zk = z;
        double acc = 0.0;
        const double nyq = 0.45 * sr;
        for (size_t k = 0; k < coef.size(); ++k) {
            const double fk = (k + 1) * f;
            if (fk >= nyq) break;
            const double taper = std::clamp((nyq - fk) / (0.05 * sr), 0.0, 1.0);
            acc += taper * (zk.imag() * coef[k].real() + zk.real() * coef[k].imag());
            zk *= z;
        }
        src[i] = acc * amp[i];
    }
    // Bow noise.
    if (opt.bowNoise > 0.0) {
        Biquad bp = Biquad::bandpass(sr, 3000.0, 0.7);
        for (size_t i = 0; i < N; ++i) src[i] += opt.bowNoise * amp[i] * bp.process(gauss(rng));
    }
    // Body resonances: parallel modes plus a direct path.
    std::vector<double> dry(N);
    if (opt.body) {
        struct Mode { double f, q, g; };
        const Mode modes[] = {{280, 12, 1.0}, {460, 15, 0.8}, {540, 18, 1.2}, {580, 15, 0.9},
                              {1100, 6, 0.5}, {2500, 2.5, 1.2}, {3300, 4, 0.6}};
        std::vector<Biquad> bank;
        for (const auto& m : modes) bank.push_back(Biquad::bandpass(sr, m.f, m.q));
        for (size_t i = 0; i < N; ++i) {
            double y = 0.15 * src[i];
            for (size_t m = 0; m < bank.size(); ++m) y += modes[m].g * bank[m].process(src[i]);
            dry[i] = y;
        }
    } else {
        dry = src;
    }
    double peak = 1e-12;
    for (double v : dry) peak = std::max(peak, std::abs(v));
    const double norm = 0.5 / peak;
    for (double& v : dry) v *= norm;

    const int C = std::max(1, opt.channels);
    for (int ch = 0; ch < C; ++ch) {
        std::vector<double> out(N, 0.0);
        const size_t delay = static_cast<size_t>(ch * opt.stereoDelaySamples);
        for (size_t i = delay; i < N; ++i) out[i] = dry[i - delay];
        if (opt.reverbMix > 0.0) {
            std::mt19937 irRng(opt.seed * 7919u + static_cast<unsigned>(ch) * 104729u);
            std::normal_distribution<double> g(0.0, 1.0);
            const size_t len = static_cast<size_t>(opt.reverbSeconds * sr);
            const size_t pre = static_cast<size_t>(0.015 * sr);
            std::vector<double> ir(pre + len, 0.0);
            double energy = 0.0;
            Biquad damp = Biquad::bandpass(sr, 1500.0, 0.4);
            for (size_t i = 0; i < len; ++i) {
                const double decay = std::exp(-6.9 * i / (opt.reverbSeconds * sr));
                ir[pre + i] = damp.process(g(irRng)) * decay;
                energy += ir[pre + i] * ir[pre + i];
            }
            for (double& v : ir) v /= std::sqrt(energy);
            std::vector<double> wet = out;
            convolve(wet, ir);
            for (size_t i = 0; i < N; ++i) out[i] = (1.0 - opt.reverbMix) * out[i] + opt.reverbMix * wet[i];
        }
        const double noiseAmp = std::pow(10.0, opt.noiseFloorDb / 20.0);
        std::vector<float> f(N);
        for (size_t i = 0; i < N; ++i) f[i] = static_cast<float>(out[i] + noiseAmp * gauss(rng));
        r.channels.push_back(std::move(f));
    }
    return r;
}

std::vector<float> sine(double hz, double seconds, double sr, double amp) {
    std::vector<float> x(static_cast<size_t>(seconds * sr));
    for (size_t i = 0; i < x.size(); ++i) x[i] = static_cast<float>(amp * std::sin(2 * kPi * hz * i / sr));
    return x;
}

std::vector<SynthNote> legatoLine(const std::vector<double>& cents, double noteSeconds, double vibratoRate,
                                  double vibratoDepth, double glide, double startAt) {
    std::vector<SynthNote> v;
    double t = startAt;
    for (size_t i = 0; i < cents.size(); ++i) {
        SynthNote n;
        n.start = t;
        n.duration = noteSeconds;
        n.cents = cents[i];
        n.vibratoRate = vibratoRate;
        n.vibratoDepth = vibratoDepth;
        n.glideIn = i == 0 ? 0.0 : glide;
        n.attack = i == 0 ? 0.02 : 0.002;
        n.release = i + 1 == cents.size() ? 0.04 : 0.002;
        v.push_back(n);
        t += noteSeconds;
    }
    return v;
}

double truthAtFrame(const SynthResult& s, const Analysis& a, std::size_t frame) {
    const SampleIndex c = a.frameCenter(frame);
    if (c < 0 || c >= static_cast<SampleIndex>(s.truthCents.size())) return NAN;
    return s.truthCents[static_cast<size_t>(c)];
}

std::vector<double> trackCents(const Analysis& a) {
    std::vector<double> v(a.frames.size());
    for (size_t t = 0; t < a.frames.size(); ++t) v[t] = a.frameCents(t);
    return v;
}

double median(std::vector<double> v) { return percentile(std::move(v), 0.5); }

double percentile(std::vector<double> v, double p) {
    v.erase(std::remove_if(v.begin(), v.end(), [](double x) { return std::isnan(x); }), v.end());
    if (v.empty()) return NAN;
    std::sort(v.begin(), v.end());
    const double idx = p * (v.size() - 1);
    const size_t i = static_cast<size_t>(idx);
    const double f = idx - i;
    return i + 1 < v.size() ? v[i] * (1 - f) + v[i + 1] * f : v[i];
}

double rms(const float* x, std::size_t n) {
    double s = 0;
    for (size_t i = 0; i < n; ++i) s += static_cast<double>(x[i]) * x[i];
    return std::sqrt(s / std::max<size_t>(1, n));
}

std::vector<double> spectralEnvelopeDb(const std::vector<float>& x, double sr, double maxHz, int bins, int lifter) {
    const int N = 4096;
    detail::Fft fft(N);
    std::vector<double> power(N / 2 + 1, 0.0);
    std::vector<std::complex<double>> buf(N);
    int frames = 0;
    for (size_t s = 0; s + N <= x.size(); s += N / 4) {
        double e = 0;
        for (int i = 0; i < N; ++i) e += static_cast<double>(x[s + i]) * x[s + i];
        if (e < 1e-6) continue;
        for (int i = 0; i < N; ++i) buf[i] = x[s + i] * (0.5 - 0.5 * std::cos(2 * kPi * i / N));
        fft.forward(buf.data());
        for (int k = 0; k <= N / 2; ++k) power[k] += std::norm(buf[k]);
        ++frames;
    }
    for (int k = 0; k < N; ++k) {
        const int kk = k <= N / 2 ? k : N - k;
        buf[k] = std::log(power[kk] / std::max(1, frames) + 1e-12);
    }
    fft.inverse(buf.data());
    for (int q = 0; q < N; ++q) {
        const int qq = q <= N / 2 ? q : N - q;
        if (qq > lifter) buf[q] = 0.0;
    }
    fft.forward(buf.data());
    std::vector<double> env(static_cast<size_t>(bins));
    for (int b = 0; b < bins; ++b) {
        const double hz = maxHz * (b + 0.5) / bins;
        const int k = std::min(N / 2, static_cast<int>(std::lround(hz / sr * N)));
        env[static_cast<size_t>(b)] = buf[k].real() * 10.0 / std::log(10.0);
    }
    return env;
}

}  // namespace pitchcore::test
