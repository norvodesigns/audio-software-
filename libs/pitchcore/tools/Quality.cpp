#include "Quality.h"

#include <algorithm>
#include <cmath>
#include <complex>

#include "Fft.h"
#include "Sinc.h"

namespace pitchcore::quality {
namespace {

constexpr double kPi = 3.14159265358979323846;

/// Average cepstrally smoothed log-power envelope (dB) of x[a, b) on a 50 Hz grid, 300 Hz - 6 kHz.
std::vector<double> envelope(const std::vector<float>& x, SampleIndex a, SampleIndex b, double sr, int lifter) {
    const int N = 2048;
    detail::Fft fft(N);
    std::vector<double> power(N / 2 + 1, 0.0);
    std::vector<std::complex<double>> buf(N);
    int frames = 0;
    for (SampleIndex s = std::max<SampleIndex>(0, a); s + N <= std::min<SampleIndex>(b, static_cast<SampleIndex>(x.size())); s += N / 4) {
        for (int i = 0; i < N; ++i) buf[static_cast<size_t>(i)] = x[static_cast<size_t>(s + i)] * (0.5 - 0.5 * std::cos(2 * kPi * i / N));
        fft.forward(buf.data());
        for (int k = 0; k <= N / 2; ++k) power[static_cast<size_t>(k)] += std::norm(buf[static_cast<size_t>(k)]);
        ++frames;
    }
    std::vector<double> env;
    if (frames == 0) return env;
    for (int k = 0; k < N; ++k) {
        const int kk = k <= N / 2 ? k : N - k;
        buf[static_cast<size_t>(k)] = std::log(power[static_cast<size_t>(kk)] / frames + 1e-12);
    }
    fft.inverse(buf.data());
    for (int q = 0; q < N; ++q) {
        const int qq = q <= N / 2 ? q : N - q;
        if (qq > lifter) buf[static_cast<size_t>(q)] = 0.0;
    }
    fft.forward(buf.data());
    for (double hz = 300.0; hz <= std::min(6000.0, 0.45 * sr); hz += 50.0) {
        const int k = static_cast<int>(std::lround(hz / sr * N));
        env.push_back(buf[static_cast<size_t>(k)].real() * 10.0 / std::log(10.0));
    }
    return env;
}

double frameCents(const Analysis& a, size_t t) { return t < a.frames.size() ? a.frameCents(t) : NAN; }

}  // namespace

NoteFidelity noteFidelity(const Analysis& before, const Analysis& after, SampleIndex start, SampleIndex end,
                          double requestedShift, const std::vector<float>& source, const std::vector<float>& render,
                          double trimSeconds) {
    NoteFidelity r;
    const SampleIndex trim = static_cast<SampleIndex>(trimSeconds * before.sampleRate);
    const SampleIndex a = start + trim, b = end - trim;
    if (b <= a) return r;
    std::vector<double> pa, pb, apA, apB;
    for (size_t t = 0; t < before.frames.size(); ++t) {
        const SampleIndex c = before.frameCenter(t);
        if (c < a || c >= b) continue;
        const double x = frameCents(before, t), y = frameCents(after, t);
        if (std::isnan(x) || std::isnan(y)) continue;
        pa.push_back(x);
        pb.push_back(y);
        apA.push_back(before.frames[t].aperiodicity);
        apB.push_back(after.frames[t].aperiodicity);
    }
    const size_t n = pa.size();
    if (n < 8) return r;
    r.valid = true;
    r.frames = static_cast<int>(n);
    double md = 0.0, ma = 0.0, mb = 0.0;
    for (size_t i = 0; i < n; ++i) {
        md += pb[i] - pa[i];
        ma += pa[i];
        mb += pb[i];
    }
    md /= n;
    ma /= n;
    mb /= n;
    r.shiftError = md - requestedShift;
    double w = 0.0, va = 0.0, vb = 0.0, cab = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double d = pb[i] - pa[i] - md;
        w += d * d;
        va += (pa[i] - ma) * (pa[i] - ma);
        vb += (pb[i] - mb) * (pb[i] - mb);
        cab += (pa[i] - ma) * (pb[i] - mb);
    }
    r.warbleCents = std::sqrt(w / n);
    r.depthRatio = va > 0.0 ? std::sqrt(vb / va) : 1.0;
    r.shapeCorrelation = (va > 0.0 && vb > 0.0) ? cab / std::sqrt(va * vb) : 1.0;
    double sa = 0.0, sb = 0.0;
    for (size_t i = 0; i < n; ++i) {
        sa += apA[i];
        sb += apB[i];
    }
    r.aperiodicityChange = (sb - sa) / n;

    // Timbre: envelopes of the same span, liftered below the note's period so harmonics are smoothed out.
    const double period = before.sampleRate / centsToHz(ma);
    const int lifter = std::max(8, std::min(40, static_cast<int>(0.6 * period)));
    const auto ea = envelope(source, a, b, before.sampleRate, lifter);
    const auto eb = envelope(render, a, b, before.sampleRate, lifter);
    if (!ea.empty() && ea.size() == eb.size()) {
        // Ignore overall level: compare shapes.
        double mean = 0.0;
        for (size_t i = 0; i < ea.size(); ++i) mean += eb[i] - ea[i];
        mean /= static_cast<double>(ea.size());
        double s = 0.0;
        for (size_t i = 0; i < ea.size(); ++i) s += (eb[i] - ea[i] - mean) * (eb[i] - ea[i] - mean);
        r.timbreChangeDb = std::sqrt(s / static_cast<double>(ea.size()));
    }
    return r;
}

Isolation editIsolation(const Analysis& A, const CorrectionCurve& curve, int edited, double requested, double stableCents) {
    Isolation r;
    const int N = static_cast<int>(A.notes.size());
    if (edited < 0 || edited >= N) return r;
    auto framesOf = [&](const Note& n, int& f0, int& f1) {
        f0 = static_cast<int>(std::ceil(static_cast<double>(n.start) / A.hopSize));
        f1 = static_cast<int>(std::ceil(static_cast<double>(n.end) / A.hopSize));
        f0 = std::clamp(f0, 0, static_cast<int>(curve.shiftCents.size()));
        f1 = std::clamp(f1, 0, static_cast<int>(curve.shiftCents.size()));
    };
    for (int k : {edited - 1, edited + 1}) {
        if (k < 0 || k >= N) continue;
        const Note& n = A.notes[static_cast<size_t>(k)];
        int f0, f1;
        framesOf(n, f0, f1);
        int run = 0, longest = 0;
        for (int f = f0; f < f1; ++f) {
            const double s = std::abs(curve.shiftCents[static_cast<size_t>(f)]);
            run = s > 0.5 ? run + 1 : 0;
            longest = std::max(longest, run);
            const double c = A.centerCents[static_cast<size_t>(f)];
            if (!std::isnan(c) && std::abs(c - n.centerCents) <= stableCents) r.neighbourMaxShift = std::max(r.neighbourMaxShift, s);
        }
        r.neighbourBleedMs = std::max(r.neighbourBleedMs, 1000.0 * longest * A.hopSize / A.sampleRate);
    }
    const Note& e = A.notes[static_cast<size_t>(edited)];
    int f0, f1;
    framesOf(e, f0, f1);
    for (int f = f0; f < f1; ++f) {
        const double c = A.centerCents[static_cast<size_t>(f)];
        if (std::isnan(c) || std::abs(c - e.centerCents) > stableCents) continue;
        r.editedMinFraction = std::min(r.editedMinFraction, curve.shiftCents[static_cast<size_t>(f)] / requested);
    }
    return r;
}

double worstHighBandBurstDb(const std::vector<float>& source, const std::vector<float>& render, double sr) {
    // One-pole-pair high-pass (~5 kHz) then 2.5 ms energy frames.
    auto highBand = [&](const std::vector<float>& x) {
        const double rc = 1.0 / (2.0 * kPi * 5000.0), dt = 1.0 / sr, alpha = rc / (rc + dt);
        std::vector<double> y(x.size());
        double py = 0.0, px = 0.0, py2 = 0.0, px2 = 0.0;
        for (size_t i = 0; i < x.size(); ++i) {
            const double y1 = alpha * (py + x[i] - px);
            px = x[i];
            py = y1;
            const double y2 = alpha * (py2 + y1 - px2);
            px2 = y1;
            py2 = y2;
            y[i] = y2;
        }
        return y;
    };
    const auto hs = highBand(source), hr = highBand(render);
    const size_t F = std::max<size_t>(1, static_cast<size_t>(0.0025 * sr));
    std::vector<double> es, er;
    double loud = 0.0;
    for (size_t s = 0; s + F <= hs.size() && s + F <= hr.size(); s += F) {
        double a = 0.0, b = 0.0;
        for (size_t i = s; i < s + F; ++i) {
            a += hs[i] * hs[i];
            b += hr[i] * hr[i];
        }
        es.push_back(a);
        er.push_back(b);
        loud = std::max(loud, a);
    }
    double worst = -100.0;
    for (size_t i = 0; i < es.size(); ++i) {
        if (es[i] < loud * 1e-6 && er[i] < loud * 1e-6) continue;
        worst = std::max(worst, 10.0 * std::log10((er[i] + loud * 1e-9) / (es[i] + loud * 1e-9)));
    }
    return worst;
}

double worstIntroducedJump(const Analysis& before, const Analysis& after, double maxSourceStep) {
    double worst = 0.0;
    const size_t T = std::min(before.frames.size(), after.frames.size());
    // Skip frames near the source's own fast moves (note changes): there a one-frame timing
    // difference of the re-analysis would look like a jump.
    std::vector<char> moving(T, 0);
    for (size_t t = 1; t < T; ++t) {
        const double a0 = frameCents(before, t - 1), a1 = frameCents(before, t);
        if (std::isnan(a0) || std::isnan(a1) || std::abs(a1 - a0) > maxSourceStep)
            for (size_t k = t >= 4 ? t - 4 : 0; k < std::min(T, t + 5); ++k) moving[k] = 1;
    }
    for (size_t t = 1; t < T; ++t) {
        if (moving[t]) continue;
        const double a0 = frameCents(before, t - 1), a1 = frameCents(before, t);
        const double b0 = frameCents(after, t - 1), b1 = frameCents(after, t);
        if (std::isnan(b0) || std::isnan(b1)) continue;
        worst = std::max(worst, std::abs((b1 - a1) - (b0 - a0)));
    }
    return worst;
}

Unchanged unchangedAfterDelay(const std::vector<float>& source, const std::vector<float>& render, SampleIndex start,
                              SampleIndex end, int maxDelay) {
    Unchanged out;
    const auto n = static_cast<SampleIndex>(std::min(source.size(), render.size()));
    start = std::max<SampleIndex>(start, maxDelay + 32);
    end = std::min<SampleIndex>(end, n - maxDelay - 32);
    if (end <= start) return out;
    const auto& sinc = detail::SincInterpolator::instance();
    auto residual = [&](double delay) {
        double e = 0.0;
        for (SampleIndex i = start; i < end; ++i) {
            // render[i] ~ source[i - delay]
            const double d = render[static_cast<size_t>(i)] - sinc.read(source.data(), n, static_cast<double>(i) - delay);
            e += d * d;
        }
        return e;
    };
    double best = 1e300, bestDelay = 0.0;
    for (int lag = -maxDelay; lag <= maxDelay; ++lag) {
        double e = 0.0;
        for (SampleIndex i = start; i < end; ++i) {
            const double d = render[static_cast<size_t>(i)] - source[static_cast<size_t>(i - lag)];
            e += d * d;
        }
        if (e < best) {
            best = e;
            bestDelay = lag;
        }
    }
    const double centre = bestDelay;
    for (double d = centre - 1.0; d <= centre + 1.0; d += 0.02) {
        const double e = residual(d);
        if (e < best) {
            best = e;
            bestDelay = d;
        }
    }
    double ref = 0.0;
    for (SampleIndex i = start; i < end; ++i) ref += static_cast<double>(render[static_cast<size_t>(i)]) * render[static_cast<size_t>(i)];
    out.delaySamples = bestDelay;
    out.residualDb = 10.0 * std::log10((best + 1e-30) / (ref + 1e-30));
    return out;
}

}  // namespace pitchcore::quality
