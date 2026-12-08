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
constexpr int kFloorRadius = 4;             // spectral floor: opening over +-4 bins
constexpr double kFloorBiasDb = 8.0;        // how far that floor sits below the mean noise level
constexpr double kHealOverSubtract = 1.5;   // heal subtracts this much of the noise estimate near music
constexpr double kHealOverSubtractAlone = 2.5;  // and this much elsewhere
constexpr double kMusicOverNoise = 3.0;     // notes "near" when their partials average 5 dB over the noise
constexpr int kStats = 4;                    // context statistics per bin and side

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

    std::complex<double>* at(SampleIndex t, int c) {
        return spec.data() + ((static_cast<size_t>(t - first) * static_cast<size_t>(channels) + static_cast<size_t>(c)) * static_cast<size_t>(bins));
    }
    double* powerAt(SampleIndex t) { return power.data() + static_cast<size_t>(t - first) * static_cast<size_t>(bins); }
    bool has(SampleIndex t) const { return t >= first && t < first + count; }
};

}  // namespace

//==============================================================================
struct PreparedRender::Impl {
    explicit Impl(const Analysis& a) : grid(a.sampleRate), fft(grid.fftSize) {}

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
                // Heal frames are judged together with their neighbours (smoothAround).
                ga = std::min(ga, std::max(firstFrame(), ha - 1));
                gb = std::max(gb, std::min(lastFrame(), hb + 1));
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

    /// Power and spectral floor of frame t averaged with its neighbours (weights 1, 2, 1 over the
    /// frames that are there), the power also over +-1 bin: steadier noise estimates.
    void smoothAround(SampleIndex t, const double* power, const std::vector<double>& floor, FrameCache& cache,
                      std::vector<double>& smoothPower, std::vector<double>& smoothFloor) const {
        const int bins = grid.numBins();
        std::vector<double> p(power, power + bins), f(floor), other;
        double w = 2.0;
        for (auto& v : p) v *= 2.0;
        for (auto& v : f) v *= 2.0;
        for (SampleIndex d : {SampleIndex{-1}, SampleIndex{1}}) {
            if (t + d < firstFrame() || t + d > lastFrame() || !cache.has(t + d)) continue;
            const double* q = cache.powerAt(t + d);
            spectralFloor(q, bins, kFloorRadius, other);
            for (int k = 0; k < bins; ++k) {
                p[static_cast<size_t>(k)] += q[k];
                f[static_cast<size_t>(k)] += other[static_cast<size_t>(k)];
            }
            w += 1.0;
        }
        smoothPower.resize(static_cast<size_t>(bins));
        smoothFloor.resize(static_cast<size_t>(bins));
        for (int k = 0; k < bins; ++k) {
            const double a = p[static_cast<size_t>(std::max(0, k - 1))], b = p[static_cast<size_t>(k)], c = p[static_cast<size_t>(std::min(bins - 1, k + 1))];
            smoothPower[static_cast<size_t>(k)] = (0.25 * a + 0.5 * b + 0.25 * c) / w;
            smoothFloor[static_cast<size_t>(k)] = f[static_cast<size_t>(k)] / w;
        }
    }

    /// Multiplies the heal gains of frame t into `gain` (bins), given the frame's mean power.
    ///
    /// Heal keeps the music and takes out what the noise adds:
    ///  * peaks on the harmonic series of the notes being played stay as they are;
    ///  * the broadband floor between them is brought back to the floor of the surroundings
    ///    (the noise raised it);
    ///  * other peaks (a creak's resonances, or a partial the sieve missed) are kept only up to
    ///    what the surroundings had at that frequency.
    void applyRegions(SampleIndex t, const double* power, FrameCache& cache, std::vector<double>& gain,
                      std::map<const SpectralRegion*, std::vector<double>>& stats) const {
        std::vector<double> floor, smoothPower, smoothFloor, riseDb, noise, tonal;
        std::vector<char> peak, harmonic;
        bool analysed = false, frameHasMusic = false;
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

            if (!analysed) {
                spectralFloor(power, grid.numBins(), kFloorRadius, floor);
                frameHasMusic = findMusic(power, floor, grid, peak, harmonic);
                tonalLevel(power, floor, frameHasMusic ? &harmonic : nullptr, tonal);
                smoothAround(t, power, floor, cache, smoothPower, smoothFloor);
                analysed = true;
            }

            auto& st = stats[&r];
            const int nb = r.k1 - r.k0 + 1;
            if (st.empty()) st = contextStats(r, cache);
            const bool hasL = r.numLeft > 0, hasR = static_cast<int>(r.context.size()) > r.numLeft;
            const double u = static_cast<double>(t - r.t0 + 1) / static_cast<double>(r.t1 - r.t0 + 2);
            const double wl = hasL && hasR ? 1.0 - u : hasL ? 1.0 : 0.0;
            auto ctx = [&](int which, size_t i) {  // 0 threshold, 1 typical level, 2 floor, 3 music level (dB)
                return wl * st[static_cast<size_t>(which * nb) + i] + (1.0 - wl) * st[static_cast<size_t>((kStats + which) * nb) + i];
            };
            const double strength = std::clamp(static_cast<double>(h.strength), 0.0, 1.0);
            // Without music on either side (a rest), whatever is in the box is noise.
            const bool protectMusic = st[static_cast<size_t>(kStats * 2 * nb)] > 0.5;


            // The surroundings, per bin: peak threshold, typical level and floor (dB). Where the
            // notes here are louder than around the box, the floor between their partials (bow
            // noise, reverb) is expected to rise with them.
            auto context = [&](int k, double& thrDb, double& tgtDb, double& floorCtxDb) {
                const auto i = static_cast<size_t>(k - r.k0);
                if (hasL || hasR) {
                    thrDb = ctx(0, i);
                    tgtDb = ctx(1, i);
                    floorCtxDb = ctx(2, i);
                    const double musicRise = toDb(tonal[static_cast<size_t>(k)]) - std::max(ctx(3, i), floorCtxDb);
                    if (protectMusic && musicRise > 0.0) {
                        floorCtxDb += musicRise;
                        thrDb += musicRise;
                        tgtDb += musicRise;
                    }
                } else {
                    const double roomDb = toDb(roomBins[static_cast<size_t>(k)]);
                    tgtDb = roomDb;
                    thrDb = roomDb + 6.0;
                    floorCtxDb = roomDb - kFloorBiasDb;
                }
            };

            // What the noise adds, per bin. A noise lifts the spectral floor smoothly across
            // frequency, while a note that starts or changes lifts a few bins: so the rise of
            // the floor over the surroundings' is taken as a low percentile over about a
            // semitone (at least 7 bins), then turned into power over the surroundings' noise.
            riseDb.assign(static_cast<size_t>(nb), 0.0);
            for (int k = r.k0; k <= r.k1; ++k) {
                double thrDb, tgtDb, floorCtxDb;
                context(k, thrDb, tgtDb, floorCtxDb);
                riseDb[static_cast<size_t>(k - r.k0)] = toDb(smoothFloor[static_cast<size_t>(k)]) - floorCtxDb;
            }
            noise.assign(static_cast<size_t>(nb), 0.0);
            {
                std::vector<double> win;
                for (int k = r.k0; k <= r.k1; ++k) {
                    const int half = std::max(3, static_cast<int>(0.03 * k));
                    win.clear();
                    for (int j = std::max(r.k0, k - half); j <= std::min(r.k1, k + half); ++j) win.push_back(riseDb[static_cast<size_t>(j - r.k0)]);
                    const double rise = percentile(win, 0.3);
                    double thrDb, tgtDb, floorCtxDb;
                    context(k, thrDb, tgtDb, floorCtxDb);
                    noise[static_cast<size_t>(k - r.k0)] =
                        smoothstep(0.5, 2.5, rise) * fromDb(floorCtxDb + kFloorBiasDb) * std::max(0.0, fromDb(rise) - 1.0);
                }
            }

            for (int k = r.k0; k <= r.k1; ++k) {
                const auto i = static_cast<size_t>(k - r.k0);
                const bool isMusic = protectMusic && harmonic[static_cast<size_t>(k)];
                double thrDb, tgtDb, floorCtxDb;
                context(k, thrDb, tgtDb, floorCtxDb);
                const double pDb = toDb(power[k]);
                const double ps = std::max(smoothPower[static_cast<size_t>(k)], 1e-30);

                // Do the notes being played dominate the noise around this frequency? (Above the
                // violin's range, or under a loud noise, they don't: there the box is treated as
                // if it were a rest.)
                const double noiseHere = std::max(noise[i], fromDb(floorCtxDb + kFloorBiasDb));
                const bool musicNear = protectMusic && frameHasMusic && tonal[static_cast<size_t>(k)] > kMusicOverNoise * noiseHere;

                // Subtract the noise (more of it where no music is near, to catch its
                // fluctuations), but keep at least the surroundings' own noise when keeping room
                // tone, and most of a partial.
                double g2 = 1.0 - (musicNear ? kHealOverSubtract : kHealOverSubtractAlone) * noise[i] / ps;
                g2 = std::max(g2, h.keepRoomTone ? std::min(1.0, fromDb(floorCtxDb + kFloorBiasDb) / ps) : 1e-3);
                if (isMusic) g2 = std::max(g2, harmonic[static_cast<size_t>(k)] >= 2 ? 0.316 : 0.05);
                double attenDb = -10.0 * std::log10(std::clamp(g2, 1e-3, 1.0));

                if (!isMusic && !musicNear) {
                    // A peak that still rises above what the surroundings had at this frequency
                    // (a creak's resonance): down to them. Not near the notes being played, as a
                    // peak off their series is then most likely music too (another string
                    // ringing, the hall's tail of the last note).
                    const double left = pDb - attenDb;
                    attenDb += smoothstep(-3.0, 3.0, left - thrDb) * std::max(0.0, left - tgtDb);
                }
                if (!h.keepRoomTone && !isMusic) {
                    // Also take the room tone out of what remains.
                    const double after = fromDb(pDb - attenDb);
                    const double rg2 = std::max(1.0 - 1.5 * roomBins[static_cast<size_t>(k)] / std::max(after, 1e-30), 1e-3);
                    attenDb += -10.0 * std::log10(rg2);
                }
                const double s = strength * fw * r.binWeight[i];
                gain[static_cast<size_t>(k)] *= std::pow(10.0, -s * attenDb / 20.0);
            }
        }
    }

    /// Per bin of the region, for the left then the right context: peak threshold, typical level,
    /// floor and music level (dB), each nb values; then whether the surroundings hold music.
    std::vector<double> contextStats(const SpectralRegion& r, FrameCache& cache) const {
        const int nb = r.k1 - r.k0 + 1;
        std::vector<double> out(static_cast<size_t>(kStats * 2 * nb + 1), -200.0);
        std::vector<double> env, lvl, flr, ton;
        std::vector<std::vector<double>> floors(r.context.size()), tonals(r.context.size());
        std::vector<char> peak, harmonic;
        bool music = false;
        for (size_t j = 0; j < r.context.size(); ++j) {
            const double* p = cache.powerAt(r.context[j]);
            spectralFloor(p, grid.numBins(), kFloorRadius, floors[j]);
            const bool m = findMusic(p, floors[j], grid, peak, harmonic);
            music = m || music;
            tonalLevel(p, floors[j], m ? &harmonic : nullptr, tonals[j]);
        }
        out[static_cast<size_t>(kStats * 2 * nb)] = music ? 1.0 : 0.0;
        for (int side = 0; side < 2; ++side) {
            const size_t from = side == 0 ? 0 : static_cast<size_t>(r.numLeft);
            const size_t to = side == 0 ? static_cast<size_t>(r.numLeft) : r.context.size();
            if (to <= from) continue;
            for (int k = r.k0; k <= r.k1; ++k) {
                env.clear();
                lvl.clear();
                flr.clear();
                ton.clear();
                for (size_t j = from; j < to; ++j) {
                    const double* p = cache.powerAt(r.context[j]);
                    double m = 0.0;
                    for (int d = -2; d <= 2; ++d) m = std::max(m, p[std::clamp(k + d, 0, grid.numBins() - 1)]);
                    env.push_back(m);
                    lvl.push_back(p[k]);
                    flr.push_back(floors[j][static_cast<size_t>(k)]);
                    ton.push_back(tonals[j][static_cast<size_t>(k)]);
                }
                const auto i = static_cast<size_t>(k - r.k0);
                const size_t base = static_cast<size_t>(side * kStats * nb);
                out[base + i] = toDb(percentile(env, 0.8)) + 2.0;                                // peak threshold
                out[base + static_cast<size_t>(nb) + i] = toDb(percentile(lvl, 0.5) / 0.6931);   // typical level
                out[base + static_cast<size_t>(2 * nb) + i] = toDb(percentile(flr, 0.5));        // floor
                out[base + static_cast<size_t>(3 * nb) + i] = toDb(percentile(ton, 0.5));        // music level
            }
        }
        return out;
    }

    /// The level of the notes around each bin: power of the strong partials found (`harmonic`,
    /// null when none) above the floor, averaged over about a third of an octave. (Weak ones may
    /// be noise that happens to sit on the series.)
    void tonalLevel(const double* power, const std::vector<double>& floor, const std::vector<char>* harmonic,
                    std::vector<double>& out) const {
        const int bins = grid.numBins();
        out.assign(static_cast<size_t>(bins), 1e-30);
        if (harmonic == nullptr) return;
        std::vector<double> cum(static_cast<size_t>(bins) + 1, 0.0);
        for (int k = 0; k < bins; ++k)
            cum[static_cast<size_t>(k) + 1] = cum[static_cast<size_t>(k)] +
                ((*harmonic)[static_cast<size_t>(k)] >= 2 ? std::max(0.0, power[k] - floor[static_cast<size_t>(k)]) : 0.0);
        for (int k = 0; k < bins; ++k) {
            const int half = std::max(4, static_cast<int>(0.12 * k));
            const int a = std::max(0, k - half), b = std::min(bins - 1, k + half);
            out[static_cast<size_t>(k)] = std::max(1e-30, (cum[static_cast<size_t>(b) + 1] - cum[static_cast<size_t>(a)]) / (b - a + 1));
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
    // Heal frames are judged together with their neighbours (smoothAround), whatever the chunk.
    const SampleIndex na = anyRegion ? std::max(m.firstFrame(), ha - 1) : ha;
    const SampleIndex nb = anyRegion ? std::min(m.lastFrame(), hb + 1) : hb;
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
