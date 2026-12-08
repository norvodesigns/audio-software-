#include "repaircore/Renderer.h"

#include <map>

#include "Common.h"
#include "Declick.h"
#include "Spectral.h"

namespace repaircore {

using namespace detail;

namespace {

constexpr int kContextFrames = 6;   // frames each side that describe a heal region's surroundings
constexpr int kNrRadius = 2;        // noise reduction smooths the level over +-2 frames
constexpr double kMaxClickSeconds = 0.020;
constexpr int kFloorRadius = 4;             // spectral floor for finding partials: opening over +-4 bins

// Heal: the background between the partials is measured as a low percentile of the power over
// each bin's neighbourhood, wide enough (about 260 Hz, or a sixth of an octave) to reach between
// the partials of any note; below the instrument's range only a few bins.
constexpr double kBackgroundFraction = 0.2;
constexpr double kBackgroundBias = 0.22314355131420976;  // that percentile of noise power vs its mean: -ln(0.8)
constexpr double kBackgroundHalfHz = 260.0;
constexpr double kLowestNoteHz = 180.0;
constexpr double kNoiseMarginDb = 3.0;      // a rise of the background smaller than this is the music's own
constexpr double kMaskedDb = -15.0;         // noise this far under the music around it: left alone...
constexpr double kAudibleDb = -8.0;         // ...and from here on, taken out in full
constexpr double kSubtractNearMusic = 1.5;  // over-subtraction where the music dominates
constexpr double kSubtractAlone = 3.5;      // and where the noise does
constexpr double kMinHealGain2 = 0.01;      // heal never takes a bin down more than 20 dB (keeping room tone)
constexpr SampleIndex kHealNeighbours = 2;  // frames each side a heal frame's estimate reads

double smoothstep(double edge0, double edge1, double x) {
    const double t = std::clamp((x - edge0) / (edge1 - edge0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

bool isClickHeal(const HealRegion& h, double sampleRate) {
    return h.mode == HealMode::heal && static_cast<double>(h.range.length()) <= kMaxClickSeconds * sampleRate
           && h.lowHz <= 40.0f && (h.highHz <= 0.0f || h.highHz >= 0.45f * static_cast<float>(sampleRate));
}

struct SpectralRegion {
    HealRegion heal;
    SampleIndex t0 = 0, t1 = 0;           // frames touching the region
    int k0 = 0, k1 = 0;                   // bins with any effect (band plus taper)
    std::vector<double> binWeight;        // k0..k1
    std::vector<double> frameWeight;      // t0..t1: share of the frame inside the region, max 1
    std::vector<SampleIndex> context;     // context frames (left then right)
    int numLeft = 0;
};

/// Spectra of a contiguous run of frames for every channel, plus their mean power.
struct FrameCache {
    SampleIndex first = 0;
    SampleIndex count = 0;
    int bins = 0, channels = 0;
    std::vector<std::complex<double>> spec;  // [frame][channel][bin]
    std::vector<double> power;               // [frame][bin], mean over channels
    std::vector<std::vector<double>> background;  // [frame][bin], computed on first use

    std::complex<double>* at(SampleIndex t, int c) {
        return spec.data() + ((static_cast<size_t>(t - first) * static_cast<size_t>(channels) + static_cast<size_t>(c)) * static_cast<size_t>(bins));
    }
    double* powerAt(SampleIndex t) { return power.data() + static_cast<size_t>(t - first) * static_cast<size_t>(bins); }
    bool has(SampleIndex t) const { return t >= first && t < first + count; }
};

}  // namespace

//==============================================================================
struct PreparedRender::Impl {
    explicit Impl(const Analysis& a) : grid(a.sampleRate), fft(grid.fftSize) {
        const int bins = grid.numBins();
        const int wide = std::max(2, static_cast<int>(std::lround(kBackgroundHalfHz / grid.binHz(1))));
        const int low = grid.binOf(kLowestNoteHz);
        backgroundHalf.resize(static_cast<size_t>(bins));
        bandHalf.resize(static_cast<size_t>(bins));
        for (int k = 0; k < bins; ++k) {
            const int sixth = static_cast<int>(k * (std::pow(2.0, 1.0 / 6.0) - 1.0));
            backgroundHalf[static_cast<size_t>(k)] = k < low ? 2 : std::max(std::min(wide, k - low + 2), sixth);
            bandHalf[static_cast<size_t>(k)] = std::max(4, static_cast<int>(k * (std::pow(2.0, 1.0 / 3.0) - 1.0)));
        }
    }

    StftGrid grid;
    RealFft fft;
    SampleIndex numSamples = 0;
    std::vector<HealRegion> clicks;
    std::vector<SpectralRegion> regions;
    std::vector<double> roomBins;   // room tone, power per bin
    bool nr = false;
    double nrFloor = 1.0, nrAlpha = 2.5;
    std::vector<double> noiseBins;  // noise reduction profile, power per bin
    SampleRange affected;
    std::vector<int> backgroundHalf;  // per bin: half width of the background percentile window
    std::vector<int> bandHalf;        // per bin: half a third of an octave (at least 4 bins)

    SampleIndex firstFrame() const { return grid.firstFrameTouching(0); }
    SampleIndex lastFrame() const { return grid.lastFrameTouching(numSamples); }

    /// Frames whose final gain is needed for output [start, end), and the frames heal gains are
    /// needed for (wider when noise reduction smooths across frames).
    void frameSpans(SampleIndex start, SampleIndex end, SampleIndex& fa, SampleIndex& fb, SampleIndex& ha, SampleIndex& hb) const {
        fa = std::max(firstFrame(), grid.firstFrameTouching(start));
        fb = std::min(lastFrame(), grid.lastFrameTouching(end));
        ha = nr ? std::max(firstFrame(), fa - kNrRadius) : fa;
        hb = nr ? std::min(lastFrame(), fb + kNrRadius) : fb;
    }

    /// Samples the spectral stage reads for output [start, end) (before click context).
    SampleRange spectralSpan(SampleIndex start, SampleIndex end, bool& anySpectral) const {
        SampleIndex fa, fb, ha, hb;
        frameSpans(start, end, fa, fb, ha, hb);
        SampleIndex ga = ha, gb = hb;
        anySpectral = nr;
        for (const auto& r : regions)
            if (r.t0 <= hb && r.t1 >= ha) {
                anySpectral = true;
                // Heal frames are judged together with two neighbours each side.
                ga = std::min(ga, std::max(firstFrame(), ha - kHealNeighbours));
                gb = std::max(gb, std::min(lastFrame(), hb + kHealNeighbours));
                for (auto t : r.context) {
                    ga = std::min(ga, t);
                    gb = std::max(gb, t);
                }
            }
        if (!anySpectral) return {start, end};
        return {grid.frameStart(ga), grid.frameStart(gb) + grid.fftSize};
    }

    SampleRange required(SampleIndex start, SampleIndex end) const {
        bool anySpectral = false;
        auto span = spectralSpan(start, end, anySpectral);
        span.start = std::min(span.start, start);
        span.end = std::max(span.end, end);
        SampleRange req = span;
        for (const auto& c : clicks)
            if (c.range.overlaps(span)) {
                const auto ctx = declickContext(c.range.length());
                req.start = std::min(req.start, c.range.start - ctx);
                req.end = std::max(req.end, c.range.end + ctx);
            }
        req.start = std::clamp<SampleIndex>(req.start, 0, numSamples);
        req.end = std::clamp<SampleIndex>(req.end, 0, numSamples);
        return req;
    }

    bool addRegion(const HealRegion& h) {
        SpectralRegion r;
        r.heal = h;
        const SampleIndex s = std::clamp<SampleIndex>(h.range.start, 0, numSamples);
        const SampleIndex e = std::clamp<SampleIndex>(h.range.end, 0, numSamples);
        if (e <= s) return false;
        r.t0 = std::max(firstFrame(), grid.firstFrameTouching(s));
        r.t1 = std::min(lastFrame(), grid.lastFrameTouching(e));

        const double nyquist = grid.sampleRate / 2.0;
        const double lo = std::max(0.0, static_cast<double>(h.lowHz));
        const double hi = h.highHz <= 0.0f ? nyquist : std::min(nyquist, static_cast<double>(h.highHz));
        const int b0 = grid.binOf(lo), b1 = std::max(b0, grid.binOf(hi));
        r.k0 = std::max(0, b0 - 2);
        r.k1 = std::min(grid.numBins() - 1, b1 + 2);
        for (int k = r.k0; k <= r.k1; ++k) {
            double w = 1.0;
            if (k < b0) w = 1.0 - static_cast<double>(b0 - k) / 3.0;
            if (k > b1) w = 1.0 - static_cast<double>(k - b1) / 3.0;
            r.binWeight.push_back(w);
        }

        // How much of each frame's window lies in the region, relative to the most covered frame:
        // frames that only graze the region (perhaps the next note's attack) are barely touched.
        double maxShare = 0.0;
        for (SampleIndex t = r.t0; t <= r.t1; ++t) {
            const SampleIndex fs = grid.frameStart(t);
            double inside = 0.0;
            for (SampleIndex n = std::max(s, fs); n < std::min(e, fs + grid.fftSize); ++n) {
                const double w = grid.window[static_cast<size_t>(n - fs)];
                inside += w * w;
            }
            r.frameWeight.push_back(inside / grid.windowEnergy);
            maxShare = std::max(maxShare, inside / grid.windowEnergy);
        }
        for (auto& w : r.frameWeight) w = maxShare > 0.0 ? std::min(1.0, w / maxShare) : 0.0;

        for (SampleIndex t = r.t0 - kContextFrames; t < r.t0; ++t)
            if (t >= firstFrame() + 1) r.context.push_back(t);  // frame firstFrame() is mostly silence
        r.numLeft = static_cast<int>(r.context.size());
        for (SampleIndex t = r.t1 + 1; t <= r.t1 + kContextFrames; ++t)
            if (t <= lastFrame() - 1) r.context.push_back(t);
        regions.push_back(std::move(r));
        return true;
    }

    /// The background of frame t: per bin, a low percentile of the power over its neighbourhood
    /// (computed once per frame).
    const std::vector<double>& backgroundOf(SampleIndex t, FrameCache& cache) const {
        const int bins = grid.numBins();
        if (cache.background.empty()) cache.background.resize(static_cast<size_t>(cache.count));
        auto& out = cache.background[static_cast<size_t>(t - cache.first)];
        if (!out.empty()) return out;
        const double* p = cache.powerAt(t);
        out.resize(static_cast<size_t>(bins));
        std::vector<double> win;
        for (int k = 0; k < bins; ++k) {
            const int h = backgroundHalf[static_cast<size_t>(k)];
            win.assign(p + std::max(0, k - h), p + std::min(bins - 1, k + h) + 1);
            out[static_cast<size_t>(k)] = std::max(interpolatedPercentile(win, kBackgroundFraction), 1e-30);
        }
        return out;
    }

    /// Weighted mean over frames t-1, t, t+1 (1, 2, 1) of a per-frame quantity, over the frames
    /// that exist.
    template <typename PerFrame>
    void aroundFrame(SampleIndex t, int bins, PerFrame&& perFrame, std::vector<double>& out) const {
        out.assign(static_cast<size_t>(bins), 0.0);
        double w = 0.0;
        for (SampleIndex d = -1; d <= 1; ++d) {
            if (t + d < firstFrame() || t + d > lastFrame()) continue;
            const double wd = d == 0 ? 2.0 : 1.0;
            perFrame(t + d, wd, out);
            w += wd;
        }
        for (auto& v : out) v /= w;
    }

    /// Per bin of the whole spectrum and each side of the region (median over its context
    /// frames): the background, then the level of the bin itself; then 1 where that side exists,
    /// and 1 if music is played in the surroundings.
    std::vector<double> contextStats(const SpectralRegion& r, FrameCache& cache) const {
        const int bins = grid.numBins();
        std::vector<double> out(static_cast<size_t>(4 * bins + 3), 0.0);
        std::vector<double> vals, lvl, openFloor;
        std::vector<char> peak, harmonic;
        for (auto t : r.context) {
            spectralFloor(cache.powerAt(t), bins, kFloorRadius, openFloor);
            if (findMusic(cache.powerAt(t), openFloor, grid, peak, harmonic)) out[static_cast<size_t>(4 * bins + 2)] = 1.0;
        }
        for (int side = 0; side < 2; ++side) {
            const size_t from = side == 0 ? 0 : static_cast<size_t>(r.numLeft);
            const size_t to = side == 0 ? static_cast<size_t>(r.numLeft) : r.context.size();
            if (to <= from) continue;
            out[static_cast<size_t>(4 * bins + side)] = 1.0;
            for (int k = 0; k < bins; ++k) {
                vals.clear();
                lvl.clear();
                for (size_t j = from; j < to; ++j) {
                    vals.push_back(backgroundOf(r.context[j], cache)[static_cast<size_t>(k)]);
                    lvl.push_back(cache.powerAt(r.context[j])[k]);
                }
                out[static_cast<size_t>(side * bins + k)] = std::max(interpolatedPercentile(vals, 0.5), 1e-30);
                out[static_cast<size_t>((2 + side) * bins + k)] = std::max(interpolatedPercentile(lvl, 0.5), 1e-30);
            }
        }
        return out;
    }

    /// The background expected at frame t without the noise: the surroundings', moving from the
    /// left side's to the right side's across the region (the room tone with no surroundings).
    /// With `perBin`, the level of each bin instead of the background.
    void expectedBackground(const SpectralRegion& r, const std::vector<double>& st, SampleIndex t, std::vector<double>& out,
                            bool perBin = false) const {
        const int bins = grid.numBins();
        const bool hasL = st[static_cast<size_t>(4 * bins)] > 0.5, hasR = st[static_cast<size_t>(4 * bins + 1)] > 0.5;
        const double u = std::clamp(static_cast<double>(t - r.t0 + 1) / static_cast<double>(r.t1 - r.t0 + 2), 0.0, 1.0);
        const size_t base = perBin ? static_cast<size_t>(2 * bins) : 0;
        out.resize(static_cast<size_t>(bins));
        for (int k = 0; k < bins; ++k) {
            const double l = st[base + static_cast<size_t>(k)], rr = st[base + static_cast<size_t>(bins + k)];
            double e;
            if (hasL && hasR) e = std::exp((1.0 - u) * std::log(l) + u * std::log(rr));
            else if (hasL) e = l;
            else if (hasR) e = rr;
            else e = roomBins[static_cast<size_t>(k)] * (perBin ? 1.0 : kBackgroundBias);
            out[static_cast<size_t>(k)] = e;
        }
    }

    /// The noise in frame t before smoothing over time: how far the background (averaged with
    /// the neighbouring frames) rose above the expected one, beyond what the music itself does.
    void rawNoise(const SpectralRegion& r, const std::vector<double>& st, SampleIndex t, FrameCache& cache, std::vector<double>& out) const {
        const int bins = grid.numBins();
        std::vector<double> bg, expected;
        aroundFrame(t, bins, [&](SampleIndex tt, double w, std::vector<double>& acc) {
            const auto& b = backgroundOf(tt, cache);
            for (int k = 0; k < bins; ++k) acc[static_cast<size_t>(k)] += w * b[static_cast<size_t>(k)];
        }, bg);
        expectedBackground(r, st, t, expected);
        out.resize(static_cast<size_t>(bins));
        const double margin = fromDb(kNoiseMarginDb);
        for (int k = 0; k < bins; ++k)
            out[static_cast<size_t>(k)] = std::max(0.0, bg[static_cast<size_t>(k)] - margin * expected[static_cast<size_t>(k)]) / kBackgroundBias;
    }

    /// Mean of v over each bin's third of an octave.
    void bandMean(const double* v, std::vector<double>& out) const {
        const int bins = grid.numBins();
        std::vector<double> cum(static_cast<size_t>(bins) + 1, 0.0);
        for (int k = 0; k < bins; ++k) cum[static_cast<size_t>(k) + 1] = cum[static_cast<size_t>(k)] + v[k];
        out.resize(static_cast<size_t>(bins));
        for (int k = 0; k < bins; ++k) {
            const int h = bandHalf[static_cast<size_t>(k)];
            const int a = std::max(0, k - h), b = std::min(bins - 1, k + h);
            out[static_cast<size_t>(k)] = (cum[static_cast<size_t>(b) + 1] - cum[static_cast<size_t>(a)]) / (b - a + 1);
        }
    }

    /// Multiplies the heal gains of frame t into `gain` (bins).
    ///
    /// Heal takes out what a noise adds to the background between the partials, and leaves the
    /// music alone:
    ///  * the background (a low percentile over each bin's neighbourhood, which lies between the
    ///    partials of whatever is played) is compared with the surroundings' before and after the
    ///    box; what it rose by, beyond a margin, is the noise. A note that starts in the box adds
    ///    partials, not background, so it isn't mistaken for noise;
    ///  * where that noise is well under the music around its frequency it is masked, and left
    ///    alone (taking it out would only risk the music);
    ///  * the rest is subtracted from each bin's power: harder where the noise dominates, gently
    ///    near the music, never below the surroundings' background when keeping room tone.
    void applyRegions(SampleIndex t, const double* power, FrameCache& cache, std::vector<double>& gain,
                      std::map<const SpectralRegion*, std::vector<double>>& stats) const {
        const int bins = grid.numBins();
        std::vector<double> noise, raw, smoothPower, expected, expectedLevel, noiseBand, powerBand, openFloor;
        std::vector<char> peak, harmonic;
        bool smoothed = false, musicFound = false;
        for (const auto& r : regions) {
            if (t < r.t0 || t > r.t1) continue;
            const double fw = r.frameWeight[static_cast<size_t>(t - r.t0)];
            if (fw <= 0.0) continue;
            const auto& h = r.heal;

            if (h.mode == HealMode::reduce) {
                for (int k = r.k0; k <= r.k1; ++k) {
                    const double s = fw * r.binWeight[static_cast<size_t>(k - r.k0)];
                    gain[static_cast<size_t>(k)] *= std::pow(10.0, -static_cast<double>(h.reduceDb) * s / 20.0);
                }
                continue;
            }

            if (!smoothed) {
                // The power around each bin (+-1 bin, +-1 frame): steadier than the bin alone.
                aroundFrame(t, bins, [&](SampleIndex tt, double w, std::vector<double>& acc) {
                    const double* q = cache.powerAt(tt);
                    for (int k = 0; k < bins; ++k) {
                        const double a = q[std::max(0, k - 1)], b = q[k], c = q[std::min(bins - 1, k + 1)];
                        acc[static_cast<size_t>(k)] += w * (0.25 * a + 0.5 * b + 0.25 * c);
                    }
                }, smoothPower);
                bandMean(power, powerBand);
                smoothed = true;
            }

            auto& st = stats[&r];
            if (st.empty()) st = contextStats(r, cache);

            // The noise, smoothed over time (1, 2, 1).
            aroundFrame(t, bins, [&](SampleIndex tt, double w, std::vector<double>& acc) {
                rawNoise(r, st, tt, cache, raw);
                for (int k = 0; k < bins; ++k) acc[static_cast<size_t>(k)] += w * raw[static_cast<size_t>(k)];
            }, noise);
            expectedBackground(r, st, t, expected);

            // In a rest (no music around the box), everything a bin rose by over the surroundings
            // is noise: a creak's resonances too, which hardly lift the background. (Not decided
            // per frame: under a loud noise the notes may not be found.)
            const bool rest = st[static_cast<size_t>(4 * bins + 2)] < 0.5;
            if (rest) {
                expectedBackground(r, st, t, expectedLevel, true);
                const double margin = fromDb(kNoiseMarginDb);
                for (int k = 0; k < bins; ++k)
                    noise[static_cast<size_t>(k)] = std::max(noise[static_cast<size_t>(k)],
                                                             smoothPower[static_cast<size_t>(k)] - margin * expectedLevel[static_cast<size_t>(k)]);
            }

            // Masked where it is far under the music around it.
            bandMean(noise.data(), noiseBand);
            for (int k = 0; k < bins; ++k) {
                const double rel = toDb(noiseBand[static_cast<size_t>(k)]) - toDb(powerBand[static_cast<size_t>(k)]);
                noise[static_cast<size_t>(k)] *= smoothstep(kMaskedDb, kAudibleDb, rel);
            }
            bandMean(noise.data(), noiseBand);

            if (!h.keepRoomTone && !musicFound) {
                spectralFloor(power, bins, kFloorRadius, openFloor);
                findMusic(power, openFloor, grid, peak, harmonic);
                musicFound = true;
            }

            const double strength = std::clamp(static_cast<double>(h.strength), 0.0, 1.0);
            for (int k = r.k0; k <= r.k1; ++k) {
                const auto i = static_cast<size_t>(k - r.k0);
                const auto kk = static_cast<size_t>(k);
                const double ps = std::max(smoothPower[kk], 1e-30);
                const double dominance = toDb(noiseBand[kk]) - toDb(powerBand[kk]);
                const double alpha = kSubtractNearMusic + (kSubtractAlone - kSubtractNearMusic) * smoothstep(-6.0, 0.0, dominance);
                double g2 = 1.0 - alpha * noise[kk] / ps;
                if (h.keepRoomTone) {
                    g2 = std::max(g2, std::min(1.0, expected[kk] / kBackgroundBias / ps));
                    g2 = std::clamp(g2, kMinHealGain2, 1.0);
                } else {
                    g2 = std::clamp(g2, 1e-3, 1.0);
                    if (!harmonic[kk]) {
                        // Also take the room tone out of what remains.
                        const double after = power[k] * g2;
                        g2 *= std::max(1.0 - 1.5 * roomBins[kk] / std::max(after, 1e-30), 1e-3);
                    }
                }
                const double attenDb = -10.0 * std::log10(g2);
                const double s = strength * fw * r.binWeight[i];
                gain[kk] *= std::pow(10.0, -s * attenDb / 20.0);
            }
        }
    }
};

//==============================================================================
PreparedRender::PreparedRender(const Analysis& analysis, const RepairEdit& edit) : impl_(std::make_unique<Impl>(analysis)) {
    auto& m = *impl_;
    m.numSamples = analysis.numSamples;
    m.roomBins = profileToBins(analysis.roomTone, m.grid);
    if (analysis.roomTone.empty()) std::fill(m.roomBins.begin(), m.roomBins.end(), 1e-14);

    SampleRange affected{m.numSamples, 0};
    auto grow = [&](SampleIndex s, SampleIndex e) {
        affected.start = std::min(affected.start, std::max<SampleIndex>(0, s));
        affected.end = std::max(affected.end, std::min(m.numSamples, e));
    };

    for (const auto& h : edit.heals) {
        if (h.range.empty() || h.range.start >= m.numSamples || h.range.end <= 0) continue;
        if (h.mode == HealMode::heal && h.strength <= 0.0f) continue;
        if (h.mode == HealMode::reduce && h.reduceDb <= 0.0f) continue;
        if (isClickHeal(h, analysis.sampleRate)) {
            m.clicks.push_back(h);
            grow(h.range.start, h.range.end);
        } else {
            if (m.addRegion(h))
                grow(m.grid.frameStart(m.regions.back().t0), m.grid.frameStart(m.regions.back().t1) + m.grid.fftSize);
        }
    }

    if (edit.noise.enabled && edit.noise.reduceDb > 0.0f) {
        m.nr = true;
        m.nrFloor = std::pow(10.0, -std::clamp(static_cast<double>(edit.noise.reduceDb), 0.0, 60.0) / 20.0);
        m.nrAlpha = 1.0 + 3.0 * std::clamp(static_cast<double>(edit.noise.sensitivity), 0.0, 1.0);
        m.noiseBins = edit.noise.profile.empty() ? m.roomBins : profileToBins(edit.noise.profile, m.grid);
        grow(0, m.numSamples);
    }
    m.affected = affected.empty() ? SampleRange{} : affected;
}

PreparedRender::~PreparedRender() = default;
PreparedRender::PreparedRender(PreparedRender&&) noexcept = default;
PreparedRender& PreparedRender::operator=(PreparedRender&&) noexcept = default;

bool PreparedRender::isIdentity() const { return impl_->affected.empty(); }
SampleRange PreparedRender::affectedRange() const { return impl_->affected; }

SampleRange PreparedRender::requiredSourceRange(SampleIndex startSample, SampleIndex numSamples) const {
    if (isIdentity()) return {startSample, startSample + numSamples};
    return impl_->required(startSample, startSample + numSamples);
}

void PreparedRender::render(const float* const* source, SampleIndex sourceStart, SampleIndex sourceLength, int numChannels,
                            SampleIndex startSample, SampleIndex numSamples, float* const* dest,
                            const ProgressCallback& progress) const {
    const auto& m = *impl_;
    const SampleIndex start = startSample, end = startSample + numSamples;
    auto src = [&](int c, SampleIndex s) -> float {
        if (s < 0 || s >= m.numSamples || s < sourceStart || s >= sourceStart + sourceLength) return 0.0f;
        return source[c][s - sourceStart];
    };

    if (isIdentity() || end <= m.affected.start || start >= m.affected.end) {
        for (int c = 0; c < numChannels; ++c)
            for (SampleIndex s = start; s < end; ++s) dest[c][s - start] = src(c, s);
        return;
    }

    // 1. The working signal: the source with clicks bridged, over everything the spectral stage reads.
    bool anySpectral = false;
    SampleRange span = m.spectralSpan(start, end, anySpectral);
    span.start = std::min(span.start, start);
    span.end = std::max(span.end, end);
    const SampleIndex spanLen = span.length();
    std::vector<std::vector<float>> work(static_cast<size_t>(numChannels), std::vector<float>(static_cast<size_t>(spanLen)));
    for (int c = 0; c < numChannels; ++c)
        for (SampleIndex s = span.start; s < span.end; ++s) work[static_cast<size_t>(c)][static_cast<size_t>(s - span.start)] = src(c, s);

    std::vector<double> gap;
    for (const auto& h : m.clicks) {
        if (!h.range.overlaps(span)) continue;
        const double strength = std::clamp(static_cast<double>(h.strength), 0.0, 1.0);
        for (int c = 0; c < numChannels; ++c) {
            // Interpolated from the untouched source, so the result never depends on the call.
            interpolateGap(source[c], sourceStart, sourceLength, m.numSamples, h.range.start, h.range.end, gap);
            for (SampleIndex s = std::max(h.range.start, span.start); s < std::min(h.range.end, span.end); ++s) {
                auto& v = work[static_cast<size_t>(c)][static_cast<size_t>(s - span.start)];
                v = static_cast<float>(v + strength * (gap[static_cast<size_t>(s - h.range.start)] - v));
            }
        }
    }
    checkProgress(progress, 0.1);

    auto copyOut = [&]() {
        for (int c = 0; c < numChannels; ++c)
            for (SampleIndex s = start; s < end; ++s) dest[c][s - start] = work[static_cast<size_t>(c)][static_cast<size_t>(s - span.start)];
    };
    if (!anySpectral) {
        copyOut();
        return;
    }

    // 2. Spectra of every frame needed.
    SampleIndex fa, fb, ha, hb;
    m.frameSpans(start, end, fa, fb, ha, hb);
    const int bins = m.grid.numBins();
    SampleIndex ga = ha, gb = hb;
    bool anyRegion = false;
    for (const auto& r : m.regions)
        if (r.t0 <= hb && r.t1 >= ha) {
            anyRegion = true;
            for (auto t : r.context) {
                ga = std::min(ga, t);
                gb = std::max(gb, t);
            }
        }
    // Heal frames are judged together with two neighbours each side, whatever the chunk.
    const SampleIndex na = anyRegion ? std::max(m.firstFrame(), ha - kHealNeighbours) : ha;
    const SampleIndex nb = anyRegion ? std::min(m.lastFrame(), hb + kHealNeighbours) : hb;
    ga = std::min(ga, na);
    gb = std::max(gb, nb);
    // Only frames actually used: [ha, hb] and their neighbours, and the context frames (which
    // may be far apart).
    std::vector<char> needed(static_cast<size_t>(gb - ga + 1), 0);
    for (SampleIndex t = na; t <= nb; ++t) needed[static_cast<size_t>(t - ga)] = 1;
    for (const auto& r : m.regions)
        if (r.t0 <= hb && r.t1 >= ha)
            for (auto t : r.context) needed[static_cast<size_t>(t - ga)] = 1;

    FrameCache cache;
    cache.first = ga;
    cache.count = gb - ga + 1;
    cache.bins = bins;
    cache.channels = numChannels;
    cache.spec.assign(static_cast<size_t>(cache.count) * static_cast<size_t>(numChannels) * static_cast<size_t>(bins), {});
    cache.power.assign(static_cast<size_t>(cache.count) * static_cast<size_t>(bins), 0.0);
    std::vector<double> scratch;
    for (SampleIndex t = ga; t <= gb; ++t) {
        if (!needed[static_cast<size_t>(t - ga)]) continue;
        double* p = cache.powerAt(t);
        for (int c = 0; c < numChannels; ++c) {
            auto* x = cache.at(t, c);
            analyseFrame(m.grid, m.fft, work[static_cast<size_t>(c)].data(), span.start, spanLen, m.numSamples, t, scratch, x);
            for (int k = 0; k < bins; ++k) p[k] += binPower(x[k], m.grid.windowEnergy) / numChannels;
        }
    }
    checkProgress(progress, 0.4);

    // 3. Heal gains for frames [ha, hb].
    std::vector<std::vector<double>> healGain(static_cast<size_t>(hb - ha + 1), std::vector<double>(static_cast<size_t>(bins), 1.0));
    std::map<const SpectralRegion*, std::vector<double>> stats;
    for (SampleIndex t = ha; t <= hb; ++t) m.applyRegions(t, cache.powerAt(t), cache, healGain[static_cast<size_t>(t - ha)], stats);

    // 4. Final gains for frames [fa, fb]: heals, then noise reduction on the healed level.
    std::vector<double> gain(static_cast<size_t>(bins)), nrGain(static_cast<size_t>(bins));
    std::vector<std::complex<double>> diff(static_cast<size_t>(bins));
    std::vector<double> frameOut(static_cast<size_t>(m.grid.fftSize));
    std::vector<std::vector<double>> acc(static_cast<size_t>(numChannels), std::vector<double>(static_cast<size_t>(numSamples), 0.0));
    static constexpr double wt[2 * kNrRadius + 1] = {1.0 / 9, 2.0 / 9, 3.0 / 9, 2.0 / 9, 1.0 / 9};

    for (SampleIndex t = fa; t <= fb; ++t) {
        const auto& hg = healGain[static_cast<size_t>(t - ha)];
        for (int k = 0; k < bins; ++k) gain[static_cast<size_t>(k)] = hg[static_cast<size_t>(k)];

        if (m.nr) {
            for (int k = 0; k < bins; ++k) {
                double s = 0.0;
                for (int d = -kNrRadius; d <= kNrRadius; ++d) {
                    const SampleIndex tt = std::clamp(t + d, ha, hb);
                    const double* p = cache.powerAt(tt);
                    const auto& g = healGain[static_cast<size_t>(tt - ha)];
                    double v = 0.0;
                    for (int j = -1; j <= 1; ++j) {
                        const int kk = std::clamp(k + j, 0, bins - 1);
                        const double gg = g[static_cast<size_t>(kk)];
                        v += (j == 0 ? 0.5 : 0.25) * p[kk] * gg * gg;
                    }
                    s += wt[d + kNrRadius] * v;
                }
                const double noise = std::max(m.noiseBins[static_cast<size_t>(k)], 1e-30);
                const double g2 = 1.0 - m.nrAlpha * noise / std::max(s, 1e-30);
                nrGain[static_cast<size_t>(k)] = std::max(m.nrFloor, std::sqrt(std::max(0.0, g2)));
            }
            // Keep the skirts of partials: a bin keeps the highest gain of its neighbours.
            for (int k = 0; k < bins; ++k) {
                double g = nrGain[static_cast<size_t>(k)];
                if (k > 0) g = std::max(g, nrGain[static_cast<size_t>(k - 1)]);
                if (k + 1 < bins) g = std::max(g, nrGain[static_cast<size_t>(k + 1)]);
                gain[static_cast<size_t>(k)] *= g;
            }
        }

        bool changed = false;
        for (int k = 0; k < bins && !changed; ++k) changed = std::abs(gain[static_cast<size_t>(k)] - 1.0) > 1e-9;
        if (!changed) continue;

        // 5. Overlap-add only the change, so untouched samples stay bit-exact.
        const SampleIndex fs = m.grid.frameStart(t);
        for (int c = 0; c < numChannels; ++c) {
            const auto* x = cache.at(t, c);
            for (int k = 0; k < bins; ++k) diff[static_cast<size_t>(k)] = x[k] * (gain[static_cast<size_t>(k)] - 1.0);
            m.fft.inverse(diff.data(), frameOut.data());
            auto& out = acc[static_cast<size_t>(c)];
            for (int i = 0; i < m.grid.fftSize; ++i) {
                const SampleIndex s = fs + i;
                if (s < start || s >= end) continue;
                out[static_cast<size_t>(s - start)] += 0.5 * m.grid.window[static_cast<size_t>(i)] * frameOut[static_cast<size_t>(i)];
            }
        }
    }
    checkProgress(progress, 0.9);

    for (int c = 0; c < numChannels; ++c)
        for (SampleIndex s = start; s < end; ++s) {
            const double w = work[static_cast<size_t>(c)][static_cast<size_t>(s - span.start)];
            const double d = acc[static_cast<size_t>(c)][static_cast<size_t>(s - start)];
            dest[c][s - start] = d == 0.0 ? static_cast<float>(w) : static_cast<float>(w + d);
        }
    checkProgress(progress, 1.0);
}

//==============================================================================
SampleRange changedRange(const Analysis& analysis, const RepairEdit& before, const RepairEdit& after) {
    auto same = [](const HealRegion& a, const HealRegion& b) {
        return a.id == b.id && a.range.start == b.range.start && a.range.end == b.range.end && a.lowHz == b.lowHz
               && a.highHz == b.highHz && a.mode == b.mode && a.strength == b.strength && a.keepRoomTone == b.keepRoomTone
               && a.reduceDb == b.reduceDb;
    };
    auto sameNoise = [](const NoiseReductionSettings& a, const NoiseReductionSettings& b) {
        const bool aOn = a.enabled && a.reduceDb > 0.0f, bOn = b.enabled && b.reduceDb > 0.0f;
        if (aOn != bOn) return false;
        if (!aOn) return true;
        return a.reduceDb == b.reduceDb && a.sensitivity == b.sensitivity && a.profile.frequencyHz == b.profile.frequencyHz
               && a.profile.levelDb == b.profile.levelDb;
    };
    if (!sameNoise(before.noise, after.noise)) return {0, analysis.numSamples};

    RepairEdit diff;
    for (const auto& h : before.heals)
        if (std::none_of(after.heals.begin(), after.heals.end(), [&](const HealRegion& o) { return same(h, o); })) diff.heals.push_back(h);
    for (const auto& h : after.heals)
        if (std::none_of(before.heals.begin(), before.heals.end(), [&](const HealRegion& o) { return same(h, o); })) diff.heals.push_back(h);
    if (diff.heals.empty()) return {};

    const PreparedRender changed(analysis, diff);
    auto r = changed.affectedRange();
    if (!r.empty() && (before.noise.enabled || after.noise.enabled)) {
        // Noise reduction smooths across neighbouring frames.
        const StftGrid grid(analysis.sampleRate);
        const SampleIndex pad = (kNrRadius + 1) * grid.hop + grid.fftSize;
        r.start = std::max<SampleIndex>(0, r.start - pad);
        r.end = std::min(analysis.numSamples, r.end + pad);
    }
    return r;
}

}  // namespace repaircore
