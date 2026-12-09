#include "practicecore/Features.h"

#include <algorithm>
#include <cmath>

#include "Spectral.h"

namespace practicecore {

namespace {

float percentile(std::vector<float> v, double q) {
    if (v.empty()) return -120.0f;
    const size_t k = static_cast<size_t>(std::clamp(q, 0.0, 1.0) * (v.size() - 1));
    std::nth_element(v.begin(), v.begin() + static_cast<long>(k), v.end());
    return v[k];
}

void check(const pitchcore::ProgressCallback& progress, double f) {
    if (progress && !progress(f)) throw pitchcore::Cancelled{};
}

}  // namespace

Features computeFeatures(const float* x, SampleIndex n, double sr, const pitchcore::Analysis& pa, const FeatureSettings& s,
                         const pitchcore::ProgressCallback& progress) {
    Features f;
    f.sampleRate = sr;
    f.hop = std::max(1, static_cast<int>(std::lround(s.hopSeconds * sr)));
    f.numFrames = static_cast<int>(n / f.hop) + 1;
    f.minMidi = s.minMidi;
    f.numPitches = s.maxMidi - s.minMidi + 1;
    const int T = f.numFrames;
    const int P = f.numPitches;
    f.salience.assign(static_cast<size_t>(T) * P, 0.0f);
    f.loudnessDb.assign(static_cast<size_t>(T), -120.0f);
    f.gate.assign(static_cast<size_t>(T), 0.0f);
    f.onset.assign(static_cast<size_t>(T), 0.0f);
    f.f0Cents.assign(static_cast<size_t>(T), std::numeric_limits<float>::quiet_NaN());
    f.secondCents.assign(static_cast<size_t>(T), std::numeric_limits<float>::quiet_NaN());
    f.voiced.assign(static_cast<size_t>(T), 0.0f);

    // ---- STFTs: long window for salience, short window for flux ----
    const int longLen = dsp::nextPow2(static_cast<int>(s.windowSeconds * sr));
    const int shortLen = dsp::nextPow2(static_cast<int>(0.023 * sr));
    const dsp::Fft fftLong(longLen), fftShort(shortLen);
    const auto winLong = dsp::hann(longLen);
    const auto winShort = dsp::hann(shortLen);
    double winSumLong = 0;
    for (double w : winLong) winSumLong += w;
    double winSumShort = 0;
    for (double w : winShort) winSumShort += w;

    // Salience lookup: for each pitch, 3 sub-steps (-33, 0, +33 cents), harmonics.
    struct Tap { int bin; float weight; };
    const int subSteps = 3;
    std::vector<std::vector<Tap>> taps(static_cast<size_t>(P) * subSteps);
    const double nyq = std::min(0.47 * sr, s.maxPartialHz);
    for (int p = 0; p < P; ++p)
        for (int k = 0; k < subSteps; ++k) {
            const double cents = (k - 1) * 33.0;
            const double f0 = 440.0 * std::exp2((s.minMidi + p - 69 + cents / 100.0) / 12.0);
            auto& t = taps[static_cast<size_t>(p * subSteps + k)];
            for (int h = 1; h <= s.harmonics; ++h) {
                const double fh = f0 * h;
                if (fh > nyq) break;
                t.push_back({static_cast<int>(std::lround(fh * longLen / sr)), static_cast<float>(std::pow(0.85, h - 1))});
            }
        }

    std::vector<double> mag, magShort, prevLogShort;
    std::vector<std::complex<double>> scratch;
    std::vector<float> flux(static_cast<size_t>(T), 0.0f);
    const int fluxLo = static_cast<int>(100.0 * shortLen / sr);
    const int fluxHi = std::min(shortLen / 2, static_cast<int>(6000.0 * shortLen / sr));
    std::vector<float> sal(static_cast<size_t>(P));
    for (int t = 0; t < T; ++t) {
        if ((t & 255) == 0) check(progress, 0.9 * t / std::max(1, T));
        const SampleIndex centre = static_cast<SampleIndex>(t) * f.hop;
        // Level (RMS over two hops).
        {
            double e = 0;
            int cnt = 0;
            for (SampleIndex i = centre - f.hop; i < centre + f.hop; ++i)
                if (i >= 0 && i < n) { e += static_cast<double>(x[i]) * x[i]; ++cnt; }
            f.loudnessDb[static_cast<size_t>(t)] = cnt ? static_cast<float>(10.0 * std::log10(e / cnt + 1e-14)) : -140.0f;
        }
        // Salience.
        dsp::magnitudeSpectrum(x, n, centre - longLen / 2, winLong, fftLong, mag, scratch);
        for (auto& m : mag) m = std::sqrt(m / winSumLong);
        const int nb = static_cast<int>(mag.size());
        float best = 0.0f;
        for (int p = 0; p < P; ++p) {
            float v = 0.0f;
            for (int k = 0; k < subSteps; ++k) {
                const auto& tp = taps[static_cast<size_t>(p * subSteps + k)];
                double sum = 0, wsum = 0;
                for (const auto& tap : tp) {
                    const int b = tap.bin;
                    if (b <= 0 || b >= nb - 1) continue;
                    const double m = std::max(mag[static_cast<size_t>(b)], std::max(mag[static_cast<size_t>(b - 1)], mag[static_cast<size_t>(b + 1)]));
                    sum += tap.weight * m;
                    wsum += tap.weight;
                }
                if (wsum > 0) v = std::max(v, static_cast<float>(sum / wsum));
            }
            sal[static_cast<size_t>(p)] = v;
            best = std::max(best, v);
        }
        float* row = f.salience.data() + static_cast<size_t>(t) * P;
        for (int p = 0; p < P; ++p) row[p] = best > 0 ? sal[static_cast<size_t>(p)] / best : 0.0f;
        // Flux.
        dsp::magnitudeSpectrum(x, n, centre - shortLen / 2, winShort, fftShort, magShort, scratch);
        double fl = 0;
        if (prevLogShort.size() == magShort.size()) {
            for (int k = fluxLo; k < fluxHi; ++k) {
                const double l = std::log(1.0 + 1000.0 * magShort[static_cast<size_t>(k)] / winSumShort);
                const double d = l - prevLogShort[static_cast<size_t>(k)];
                if (d > 0) fl += d;
            }
        }
        prevLogShort.resize(magShort.size());
        for (size_t k = 0; k < magShort.size(); ++k) prevLogShort[k] = std::log(1.0 + 1000.0 * magShort[k] / winSumShort);
        flux[static_cast<size_t>(t)] = static_cast<float>(fl);
    }

    // ---- level gate ----
    std::vector<float> levels;
    for (float l : f.loudnessDb)
        if (l > -100.0f) levels.push_back(l);
    const float loud = percentile(levels, 0.95);
    for (int t = 0; t < T; ++t) {
        const float rel = f.loudnessDb[static_cast<size_t>(t)] - loud;
        f.loudnessDb[static_cast<size_t>(t)] = rel;
        const double g = (rel + s.silenceBelowLoudDb) / s.fadeDb;
        f.gate[static_cast<size_t>(t)] = static_cast<float>(std::clamp(g, 0.0, 1.0));
    }

    // ---- pitch track ----
    if (!pa.frames.empty() && pa.hopSize > 0) {
        for (int t = 0; t < T; ++t) {
            const long j = std::lround(static_cast<double>(t) * f.hop / pa.hopSize);
            if (j < 0 || j >= static_cast<long>(pa.frames.size())) continue;
            f.voiced[static_cast<size_t>(t)] = pa.frames[static_cast<size_t>(j)].voicedProb;
            f.f0Cents[static_cast<size_t>(t)] = pa.frameCents(static_cast<size_t>(j));
            if (pa.secondCents.size() == pa.frames.size()) f.secondCents[static_cast<size_t>(t)] = pa.secondCents[static_cast<size_t>(j)];
        }
    }

    // ---- onset strength ----
    // Spectral flux, normalised against its local distribution (+-1 s).
    const int halfWin = std::max(5, static_cast<int>(1.0 / s.hopSeconds));
    std::vector<float> fluxN(static_cast<size_t>(T), 0.0f);
    {
        std::vector<float> buf;
        for (int t = 0; t < T; ++t) {
            if ((t % 4) != 0 && t > 0) {
                // reuse statistics of the nearby frame for speed
            }
            const int a = std::max(0, t - halfWin), b = std::min(T, t + halfWin + 1);
            buf.assign(flux.begin() + a, flux.begin() + b);
            const float med = percentile(buf, 0.5);
            const float hi = percentile(buf, 0.95);
            const float v = (flux[static_cast<size_t>(t)] - med) / std::max(1e-3f, hi - med);
            fluxN[static_cast<size_t>(t)] = std::clamp(v, 0.0f, 1.0f) * f.gate[static_cast<size_t>(t)];
        }
    }
    // Pitch change between the 30 ms before and after.
    std::vector<float> pitchNov(static_cast<size_t>(T), 0.0f);
    {
        auto med = [&](int a, int b) {
            std::vector<float> v;
            for (int i = a; i < b; ++i)
                if (i >= 0 && i < T && f.f0Cents[static_cast<size_t>(i)] == f.f0Cents[static_cast<size_t>(i)])
                    v.push_back(f.f0Cents[static_cast<size_t>(i)]);
            if (v.size() < 2) return std::numeric_limits<float>::quiet_NaN();
            return percentile(v, 0.5);
        };
        for (int t = 1; t < T; ++t) {
            const float before = med(t - 4, t), after = med(t, t + 4);
            if (before != before || after != after) continue;
            const float d = std::abs(after - before) / 100.0f;
            pitchNov[static_cast<size_t>(t)] = std::clamp((d - 0.45f) / 0.35f, 0.0f, 1.0f);
        }
    }
    // Level rise after a dip (bow change on repeated notes).
    std::vector<float> rise(static_cast<size_t>(T), 0.0f);
    for (int t = 0; t < T; ++t) {
        float mn = 1e9f;
        for (int i = std::max(0, t - 5); i <= t; ++i) mn = std::min(mn, f.loudnessDb[static_cast<size_t>(i)]);
        const float after = f.loudnessDb[static_cast<size_t>(std::min(T - 1, t + 2))];
        float before = -1e9f;
        for (int i = std::max(0, t - 12); i <= std::max(0, t - 5); ++i) before = std::max(before, f.loudnessDb[static_cast<size_t>(i)]);
        const float dipDepth = std::min(before - mn, after - mn);
        rise[static_cast<size_t>(t)] = std::clamp((dipDepth - 2.0f) / 4.0f, 0.0f, 1.0f) * f.gate[static_cast<size_t>(std::min(T - 1, t + 2))];
    }
    std::vector<float> raw(static_cast<size_t>(T));
    for (int t = 0; t < T; ++t)
        raw[static_cast<size_t>(t)] = std::max({fluxN[static_cast<size_t>(t)], pitchNov[static_cast<size_t>(t)], 0.8f * rise[static_cast<size_t>(t)]});
    // Keep local maxima sharp.
    for (int t = 0; t < T; ++t) {
        float mx = 0;
        for (int i = std::max(0, t - 3); i <= std::min(T - 1, t + 3); ++i) mx = std::max(mx, raw[static_cast<size_t>(i)]);
        f.onset[static_cast<size_t>(t)] = raw[static_cast<size_t>(t)] >= mx ? raw[static_cast<size_t>(t)] : 0.3f * raw[static_cast<size_t>(t)];
    }
    check(progress, 1.0);
    return f;
}

}  // namespace practicecore
