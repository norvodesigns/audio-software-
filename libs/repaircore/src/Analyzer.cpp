#include "repaircore/Analyzer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

#include "Common.h"
#include "Declick.h"
#include "Spectral.h"

namespace repaircore {

using namespace detail;

namespace {

// Bands used to describe a frame's non-tonal (residual) energy.
enum Band { kRumble, kLow, kMid, kHigh, kAir, kNumBands };
constexpr std::array<double, kNumBands + 1> kBandEdgesHz{30.0, 150.0, 600.0, 2000.0, 6000.0, 15000.0};

struct FrameFeatures {
    std::array<double, kNumBands> residualDb{};  // non-tonal energy per band
    std::array<double, kNumBands> tonalBandDb{}; // energy in the notes' clear partials, per band
    double tonalDb = -200.0;                     // energy in spectral peaks (the music)
    double totalDb = -200.0;
    double mainF0 = 0.0;                         // first note found here, 0 where none was
};

/// Per-bin histogram of levels, for percentiles over a whole take in little memory.
class LevelHistograms {
public:
    explicit LevelHistograms(int bins) : counts_(static_cast<size_t>(bins) * kSteps, 0) {}
    void add(int bin, double db) {
        const int s = std::clamp(static_cast<int>(std::floor((db - kMinDb) / kStepDb)), 0, kSteps - 1);
        ++counts_[static_cast<size_t>(bin) * kSteps + static_cast<size_t>(s)];
    }
    std::uint64_t count(int bin) const {
        std::uint64_t total = 0;
        for (int s = 0; s < kSteps; ++s) total += counts_[static_cast<size_t>(bin) * kSteps + static_cast<size_t>(s)];
        return total;
    }
    double percentile(int bin, double fraction) const {
        const std::uint64_t total = count(bin);
        const auto target = static_cast<std::uint64_t>(fraction * static_cast<double>(total));
        std::uint64_t seen = 0;
        for (int s = 0; s < kSteps; ++s) {
            seen += counts_[static_cast<size_t>(bin) * kSteps + static_cast<size_t>(s)];
            if (seen > target) return kMinDb + (s + 0.5) * kStepDb;
        }
        return kMinDb + kSteps * kStepDb;
    }

private:
    static constexpr double kMinDb = -170.0, kStepDb = 0.25;
    static constexpr int kSteps = 760;  // up to +20 dB
    std::vector<std::uint32_t> counts_;
};

/// Running percentile of `values` over +-radius, evaluated every `step` and interpolated.
std::vector<double> runningPercentile(const std::vector<double>& values, int radius, int step, double fraction) {
    const auto n = static_cast<int>(values.size());
    std::vector<double> out(values.size(), 0.0);
    if (n == 0) return out;
    std::vector<int> knots;
    for (int i = 0; i < n; i += step) knots.push_back(i);
    if (knots.back() != n - 1) knots.push_back(n - 1);
    std::vector<double> at(knots.size());
    std::vector<double> window;
    for (size_t j = 0; j < knots.size(); ++j) {
        const int a = std::max(0, knots[j] - radius), b = std::min(n, knots[j] + radius + 1);
        window.assign(values.begin() + a, values.begin() + b);
        at[j] = percentile(window, fraction);
    }
    for (size_t j = 0; j + 1 < knots.size(); ++j)
        for (int i = knots[j]; i <= knots[j + 1]; ++i) {
            const double t = knots[j + 1] == knots[j] ? 0.0 : double(i - knots[j]) / (knots[j + 1] - knots[j]);
            out[static_cast<size_t>(i)] = at[j] + t * (at[j + 1] - at[j]);
        }
    if (knots.size() == 1) out.assign(values.size(), at[0]);
    return out;
}

double dbSum(double a, double b) { return toDb(fromDb(a) + fromDb(b)); }

struct Segment {
    SampleIndex firstFrame = 0, lastFrame = 0;
    std::array<double, kNumBands> meanExcess{};
    std::array<double, kNumBands> peakExcess{};
    std::array<double, kNumBands> addedDb{};     // mean power the noise adds, per band
    SampleIndex coreFrames = 0;                  // frames above the threshold (not the widened tails)
    double peakTotalJump = 0.0;  // how far the whole spectrum rises above its background
    SampleIndex peakFrame = 0;   // where the noise is loudest (power added above 150 Hz)
    SampleIndex loudFrames = 0;  // frames within 6 dB of that peak
    SampleIndex firstLoud = 0, lastLoud = 0;
    SampleIndex broadbandFrames = 0;  // frames lifting most bands far above their background
};

/// Centred moving average over `width` values (fewer at the ends).
std::vector<double> movingAverage(const std::vector<double>& v, int width) {
    const auto n = static_cast<int>(v.size());
    const int half = width / 2;
    std::vector<double> prefix(v.size() + 1, 0.0), out(v.size());
    for (int i = 0; i < n; ++i) prefix[static_cast<size_t>(i + 1)] = prefix[static_cast<size_t>(i)] + v[static_cast<size_t>(i)];
    for (int i = 0; i < n; ++i) {
        const int a = std::max(0, i - half), b = std::min(n, i + half + 1);
        out[static_cast<size_t>(i)] = (prefix[static_cast<size_t>(b)] - prefix[static_cast<size_t>(a)]) / (b - a);
    }
    return out;
}

/// Centred running minimum over `width` values.
std::vector<double> movingMinimum(const std::vector<double>& v, int width) {
    const auto n = static_cast<int>(v.size());
    const int half = width / 2;
    std::vector<double> out(v.size());
    for (int i = 0; i < n; ++i) {
        double m = v[static_cast<size_t>(i)];
        for (int j = std::max(0, i - half); j <= std::min(n - 1, i + half); ++j) m = std::min(m, v[static_cast<size_t>(j)]);
        out[static_cast<size_t>(i)] = m;
    }
    return out;
}

/// Breaths under the playing. A breath is too soft to stand out against the bow noise in broad
/// bands, but it fills the gaps between the notes' partials with an even hiss, and those gaps
/// are deep when the spectrum is fine enough (a window twice the usual length). So: how far the
/// floor between the partials (a low percentile of the bins in each band from 700 Hz to 5.6 kHz)
/// rises above what it usually is around here, held for at least 0.15 s, where whatever raised
/// it added far less below 600 Hz (bow noise, chords and knocks reach down there; a breath
/// barely does).
/// Returns, per analysis frame, that rise in dB (0 or less where it doesn't count).
std::vector<double> hiddenBreathScore(const float* mono, SampleIndex numSamples, const StftGrid& grid, SampleIndex frames) {
    const double sr = grid.sampleRate;
    std::vector<double> score(static_cast<size_t>(frames), 0.0);
    const int n = 2 * grid.fftSize;
    struct Range { double lo, hi; };
    constexpr std::array<Range, 4> bands{{{700.0, 1400.0}, {1400.0, 2800.0}, {2800.0, 5600.0}, {150.0, 600.0}}};
    if (bands[2].hi > 0.45 * sr || frames < 8) return score;

    const RealFft fft(n);
    std::vector<double> window(static_cast<size_t>(n)), buf(static_cast<size_t>(n)), power;
    for (int i = 0; i < n; ++i) window[static_cast<size_t>(i)] = 0.5 - 0.5 * std::cos(2.0 * kPi * i / n);
    std::vector<std::complex<double>> spec(static_cast<size_t>(n / 2 + 1));
    std::array<std::pair<int, int>, 4> bins{};
    for (size_t b = 0; b < bands.size(); ++b)
        bins[b] = {static_cast<int>(std::ceil(bands[b].lo * n / sr)), static_cast<int>(std::ceil(bands[b].hi * n / sr))};

    std::array<std::vector<double>, 4> floorDb;
    for (auto& f : floorDb) f.resize(static_cast<size_t>(frames));
    for (SampleIndex t = 0; t < frames; ++t) {
        const SampleIndex s0 = t * grid.hop - n / 2;
        for (int i = 0; i < n; ++i) {
            const SampleIndex s = s0 + i;
            buf[static_cast<size_t>(i)] = s >= 0 && s < numSamples ? static_cast<double>(mono[s]) * window[static_cast<size_t>(i)] : 0.0;
        }
        fft.forward(buf.data(), spec.data());
        for (size_t b = 0; b < bands.size(); ++b) {
            power.clear();
            for (int k = bins[b].first; k < bins[b].second; ++k) power.push_back(std::norm(spec[static_cast<size_t>(k)]));
            floorDb[b][static_cast<size_t>(t)] = toDb(percentile(power, 0.2));
        }
    }

    const double hopSec = grid.hop / sr;
    auto odd = [](int w) { return std::max(1, w | 1); };
    const int smooth = odd(static_cast<int>(std::lround(0.1 / hopSec)));
    const int hold = odd(static_cast<int>(std::lround(0.15 / hopSec)));
    const int around = std::max(4, static_cast<int>(std::lround(1.86 / hopSec)));
    std::array<std::vector<double>, 4> level, usual;
    for (size_t b = 0; b < bands.size(); ++b) {
        level[b] = movingAverage(floorDb[b], smooth);
        usual[b] = runningPercentile(level[b], around, 4, 0.5);
    }
    std::vector<double> s(static_cast<size_t>(frames));
    for (size_t i = 0; i < s.size(); ++i) {
        double rise = 0.0, addedAbove = 0.0;
        for (size_t b = 0; b < 3; ++b) {
            rise += (level[b][i] - usual[b][i]) / 3.0;
            addedAbove += (fromDb(level[b][i]) - fromDb(usual[b][i])) / (bands[b].hi - bands[b].lo) / 3.0;
        }
        const double addedBelow = (fromDb(level[3][i]) - fromDb(usual[3][i])) / (bands[3].hi - bands[3].lo);
        s[i] = addedBelow >= 0.5 * addedAbove ? std::min(rise, 0.0) : rise;
    }
    score = movingMinimum(s, hold);
    return score;
}

}  // namespace

//==============================================================================
NoiseProfile estimateNoiseProfile(const float* const* channels, int numChannels, SampleIndex numSamples,
                                  double sampleRate) {
    const StftGrid grid(sampleRate);
    const RealFft fft(grid.fftSize);
    const int bins = grid.numBins();
    std::vector<double> sum(static_cast<size_t>(bins), 0.0), scratch;
    std::vector<std::complex<double>> spec(static_cast<size_t>(bins));

    // Frames lying entirely inside the selection; if it is shorter than a frame, the one in the middle.
    SampleIndex first = grid.firstFrameTouching(0), last = grid.lastFrameTouching(numSamples);
    std::vector<SampleIndex> frames;
    for (SampleIndex t = first; t <= last; ++t)
        if (grid.frameStart(t) >= 0 && grid.frameStart(t) + grid.fftSize <= numSamples) frames.push_back(t);
    if (frames.empty()) frames.push_back((numSamples / 2 + grid.hop / 2) / grid.hop);

    for (auto t : frames)
        for (int c = 0; c < numChannels; ++c) {
            analyseFrame(grid, fft, channels[c], 0, numSamples, numSamples, t, scratch, spec.data());
            for (int k = 0; k < bins; ++k) sum[static_cast<size_t>(k)] += binPower(spec[static_cast<size_t>(k)], grid.windowEnergy);
        }
    // A selection shorter than a frame is windowed down: scale it back up.
    double coverage = 1.0;
    if (numSamples < grid.fftSize) {
        double inside = 0.0;
        const SampleIndex s0 = grid.frameStart(frames[0]);
        for (int i = 0; i < grid.fftSize; ++i)
            if (s0 + i >= 0 && s0 + i < numSamples) inside += grid.window[static_cast<size_t>(i)] * grid.window[static_cast<size_t>(i)];
        coverage = std::max(1e-3, inside / grid.windowEnergy);
    }
    const double norm = 1.0 / (static_cast<double>(frames.size()) * std::max(1, numChannels) * coverage);
    for (auto& v : sum) v *= norm;

    // Few frames give a ragged spectrum: smooth across frequency until about 16 values are averaged.
    const auto observations = static_cast<int>(frames.size()) * std::max(1, numChannels);
    if (observations < 16) {
        const int half = (16 / observations + 1) / 2;
        std::vector<double> smooth(sum.size());
        for (int k = 0; k < bins; ++k) {
            double s = 0.0;
            int n = 0;
            for (int j = std::max(1, k - half); j <= std::min(bins - 1, k + half); ++j, ++n) s += sum[static_cast<size_t>(j)];
            smooth[static_cast<size_t>(k)] = n > 0 ? s / n : sum[static_cast<size_t>(k)];
        }
        sum.swap(smooth);
    }
    return profileFromBins(sum, grid);
}

//==============================================================================
Analysis analyse(const float* mono, SampleIndex numSamples, double sampleRate, const AnalysisSettings& settings,
                 const ProgressCallback& progress) {
    Analysis a;
    a.sampleRate = sampleRate;
    a.numSamples = numSamples;
    if (numSamples <= 0 || sampleRate <= 0.0) return a;

    const StftGrid grid(sampleRate);
    const RealFft fft(grid.fftSize);
    const int bins = grid.numBins();
    const SampleIndex frames = grid.numFrames(numSamples);
    const double nyquist = sampleRate / 2.0;

    std::array<int, kNumBands + 1> edge{};
    for (int b = 0; b <= kNumBands; ++b) edge[static_cast<size_t>(b)] = grid.binOf(std::min(kBandEdgesHz[static_cast<size_t>(b)], nyquist * 0.95));

    std::vector<FrameFeatures> features(static_cast<size_t>(frames));
    LevelHistograms hist(bins);
    std::vector<double> scratch, power(static_cast<size_t>(bins)), prev1(static_cast<size_t>(bins), 0.0),
        prev2(static_cast<size_t>(bins), 0.0), eroded(static_cast<size_t>(bins)), opened(static_cast<size_t>(bins));
    std::vector<std::complex<double>> spec(static_cast<size_t>(bins));
    LevelHistograms clearHist(bins);
    std::vector<char> peakBins, harmonicBins, partialMask, prevMask;
    bool prevMusic = false;
    std::vector<double> f0s;

    for (SampleIndex t = 0; t < frames; ++t) {
        if ((t & 255) == 0) checkProgress(progress, 0.6 * static_cast<double>(t) / static_cast<double>(frames));
        analyseFrame(grid, fft, mono, 0, numSamples, numSamples, t, scratch, spec.data());
        for (int k = 0; k < bins; ++k) power[static_cast<size_t>(k)] = binPower(spec[static_cast<size_t>(k)], grid.windowEnergy);

        // Room tone statistics: power smoothed over 3 frames x 3 bins (centred on the previous
        // frame), kept apart for bins clear of the notes' partials.
        if (t >= 2)
            for (int k = 1; k + 1 < bins; ++k) {
                double s = 0.0;
                for (int j = -1; j <= 1; ++j)
                    s += prev2[static_cast<size_t>(k + j)] + prev1[static_cast<size_t>(k + j)] + power[static_cast<size_t>(k + j)];
                const double db = toDb(s / 9.0);
                hist.add(k, db);
                if (!prevMusic || !prevMask[static_cast<size_t>(k)]) clearHist.add(k, db);
            }
        prev2.swap(prev1);
        prev1 = power;

        // Residual: a morphological opening (min then max over +-3 bins) removes spectral peaks
        // narrower than 7 bins, i.e. the partials, and keeps broadband noise.
        constexpr int r = 3;
        for (int k = 0; k < bins; ++k) {
            double m = power[static_cast<size_t>(k)];
            for (int j = std::max(0, k - r); j <= std::min(bins - 1, k + r); ++j) m = std::min(m, power[static_cast<size_t>(j)]);
            eroded[static_cast<size_t>(k)] = m;
        }
        for (int k = 0; k < bins; ++k) {
            double m = eroded[static_cast<size_t>(k)];
            for (int j = std::max(0, k - r); j <= std::min(bins - 1, k + r); ++j) m = std::max(m, eroded[static_cast<size_t>(j)]);
            opened[static_cast<size_t>(k)] = std::min(m, power[static_cast<size_t>(k)]);
        }

        auto& f = features[static_cast<size_t>(t)];
        double total = 0.0, tonal = 0.0;
        for (int k = 1; k < bins; ++k) {
            total += power[static_cast<size_t>(k)];
            tonal += power[static_cast<size_t>(k)] - opened[static_cast<size_t>(k)];
        }
        f.totalDb = toDb(total);
        f.tonalDb = toDb(tonal);

        // Vibrato smears the upper partials wider than the opening removes, so where notes are
        // found the residual is measured between their harmonics only.
        const bool music = findMusic(power.data(), opened, grid, peakBins, harmonicBins, &f0s);
        if (music) markHarmonicBands(f0s, grid, partialMask);
        if (music && !f0s.empty()) f.mainF0 = f0s.front();
        for (int b = 0; b < kNumBands; ++b) {
            double s = 0.0, kept = 0.0;
            int all = 0;
            for (int k = edge[static_cast<size_t>(b)]; k < edge[static_cast<size_t>(b + 1)]; ++k, ++all)
                if (!music || !partialMask[static_cast<size_t>(k)]) {
                    s += opened[static_cast<size_t>(k)];
                    kept += 1.0;
                }
            // Scaled to the whole band; if partials cover it all, use what the opening left.
            if (kept < 2.0) {
                s = 0.0;
                for (int k = edge[static_cast<size_t>(b)]; k < edge[static_cast<size_t>(b + 1)]; ++k) s += opened[static_cast<size_t>(k)];
            } else {
                s *= static_cast<double>(all) / kept;
            }
            f.residualDb[static_cast<size_t>(b)] = toDb(s);
            // The notes' clear partials in the band. Fainter peaks on the series don't count: a
            // loud noise's own random peaks line up with some of them and would hide it.
            double partials = 0.0;
            if (music)
                for (int k = edge[static_cast<size_t>(b)]; k < edge[static_cast<size_t>(b + 1)]; ++k)
                    if (harmonicBins[static_cast<size_t>(k)] == 2) partials += power[static_cast<size_t>(k)] - opened[static_cast<size_t>(k)];
            f.tonalBandDb[static_cast<size_t>(b)] = toDb(partials);
        }
        prevMusic = music;
        if (music) prevMask = partialMask;
    }

    // The rumble band has only a few bins, so it flickers from frame to frame: judge it over
    // about 0.1 s.
    {
        constexpr int half = 5;
        std::vector<double> p(static_cast<size_t>(frames));
        for (SampleIndex t = 0; t < frames; ++t) p[static_cast<size_t>(t)] = fromDb(features[static_cast<size_t>(t)].residualDb[kRumble]);
        for (SampleIndex t = 0; t < frames; ++t) {
            double sum = 0.0;
            int n = 0;
            for (SampleIndex j = std::max<SampleIndex>(0, t - half); j <= std::min(frames - 1, t + half); ++j, ++n) sum += p[static_cast<size_t>(j)];
            features[static_cast<size_t>(t)].residualDb[kRumble] = toDb(sum / std::max(1, n));
        }
    }

    // Room tone: the 5th percentile of the smoothed level, corrected for the bias of a low
    // percentile of a fluctuating noise level (calibrated on white noise).
    {
        constexpr double kPercentileBiasDb = 4.7;
        std::vector<double> floorPower(static_cast<size_t>(bins));
        for (int k = 0; k < bins; ++k) {
            const int kk = std::clamp(k, 1, bins - 2);
            // Where enough frames were clear of partials (about 2 s), use only those.
            const auto& h = clearHist.count(kk) >= 200 ? clearHist : hist;
            floorPower[static_cast<size_t>(k)] = fromDb(h.percentile(kk, 0.05) + kPercentileBiasDb);
        }
        a.roomTone = profileFromBins(floorPower, grid);
    }

    //==========================================================================
    // Event detection. A noise is residual (non-tonal) energy rising well above what is usual
    // here: above its running median, and above the bow noise the music itself makes.
    const double sens = std::clamp(static_cast<double>(settings.sensitivity), 0.0, 1.0);
    const double onDb = 12.0 - 8.0 * sens;  // 8 dB at the default

    const int medianRadius = std::max(4, static_cast<int>(1.5 * sampleRate / grid.hop));
    std::array<std::vector<double>, kNumBands> bg;
    // Note changes: the bow noise of an attack and the spectrum smeared across two notes in one
    // window both lift the residual for a moment, so frames near a change of the main note (or
    // to or from silence) are judged against what changes usually bring in this recording.
    std::vector<char> nearChange(static_cast<size_t>(frames), 0);
    for (SampleIndex t = 1; t < frames; ++t) {
        const double before = features[static_cast<size_t>(t - 1)].mainF0, now = features[static_cast<size_t>(t)].mainF0;
        const bool same = (before <= 0.0 && now <= 0.0) || (before > 0.0 && now > 0.0 && std::abs(std::log2(before / now)) < 0.03);
        if (!same)
            for (SampleIndex j = std::max<SampleIndex>(0, t - 2); j <= std::min(frames - 1, t + 1); ++j) nearChange[static_cast<size_t>(j)] = 1;
    }

    // How loud the residual usually is relative to the music while playing loudly (bow noise):
    // the upper quartile where the notes hold, and nearly the highest that note changes bring.
    // Bright playing (high notes, fast passages) fills the upper bands with more of it than the
    // music's total level says, so it is also judged against the music in the band itself: at
    // least the lower quartile of how it relates there (above the rumble band, where a noise's
    // own low peaks would count as music).
    std::array<double, kNumBands> bowNoiseOffset{}, changeNoiseOffset{}, bandNoiseOffset{}, bandChangeOffset{};
    std::vector<double> tonalLevels(static_cast<size_t>(frames));
    for (SampleIndex t = 0; t < frames; ++t) tonalLevels[static_cast<size_t>(t)] = features[static_cast<size_t>(t)].tonalDb;
    const double loudTonal = [&] { std::vector<double> sorted = tonalLevels; return percentile(sorted, 0.75); }();
    {
        for (int b = 0; b < kNumBands; ++b) {
            std::vector<double> v(static_cast<size_t>(frames));
            for (SampleIndex t = 0; t < frames; ++t) v[static_cast<size_t>(t)] = features[static_cast<size_t>(t)].residualDb[static_cast<size_t>(b)];
            // A low percentile over a few seconds, so that a long noise (a slow page turn, a
            // rumble) doesn't become its own background.
            bg[static_cast<size_t>(b)] = b == kRumble ? runningPercentile(v, 3 * medianRadius, 8, 0.2)
                                                      : runningPercentile(v, medianRadius, 4, 0.5);
            // Nor may it fall below the quietest the band gets anywhere in the take outside
            // digital silence: where the recording fades in or out to silence, the faintest hiss
            // would stand out.
            {
                std::vector<double> sounding;
                for (double level : v)
                    if (level > -150.0) sounding.push_back(level);
                if (!sounding.empty()) {
                    const double quietest = percentile(sounding, 0.05);
                    for (auto& level : bg[static_cast<size_t>(b)]) level = std::max(level, quietest);
                }
            }
            std::vector<double> steady, changing, steadyBand, changingBand;
            for (SampleIndex t = 0; t < frames; ++t)
                if (tonalLevels[static_cast<size_t>(t)] >= loudTonal - 6.0) {
                    const auto i = static_cast<size_t>(t);
                    (nearChange[i] ? changing : steady).push_back(v[i] - tonalLevels[i]);
                    const double partials = features[i].tonalBandDb[static_cast<size_t>(b)];
                    if (partials > -150.0) (nearChange[i] ? changingBand : steadyBand).push_back(v[i] - partials);
                }
            if (steady.empty()) steady = changing;
            if (steadyBand.empty()) steadyBand = changingBand;
            // Too few frames with clear partials in the band to say how the residual relates to them.
            const bool bandKnown = b != kRumble && steadyBand.size() >= 100;
            bowNoiseOffset[static_cast<size_t>(b)] = steady.empty() ? -200.0 : percentile(steady, 0.75);
            changeNoiseOffset[static_cast<size_t>(b)] = changing.empty() ? bowNoiseOffset[static_cast<size_t>(b)]
                                                                         : std::max(bowNoiseOffset[static_cast<size_t>(b)], percentile(changing, 0.9));
            bandNoiseOffset[static_cast<size_t>(b)] = bandKnown ? percentile(steadyBand, 0.25) : -400.0;
            bandChangeOffset[static_cast<size_t>(b)] = bandKnown && !changingBand.empty()
                                                           ? std::max(bandNoiseOffset[static_cast<size_t>(b)], percentile(changingBand, 0.9))
                                                           : bandNoiseOffset[static_cast<size_t>(b)];
        }
    }

    // A noise that lifts most bands far above their background at once (a cough, a knock) is
    // not taken for bow noise, even at a note change.
    std::vector<char> broadband(static_cast<size_t>(frames), 0);
    for (SampleIndex t = 0; t < frames; ++t) {
        int lifted = 0;
        for (int b = kLow; b < kNumBands; ++b)
            if (edge[static_cast<size_t>(b + 1)] > edge[static_cast<size_t>(b)] &&
                features[static_cast<size_t>(t)].residualDb[static_cast<size_t>(b)] - bg[static_cast<size_t>(b)][static_cast<size_t>(t)] >= 9.0)
                ++lifted;
        broadband[static_cast<size_t>(t)] = lifted >= 3;
    }
    // Whether frames near note changes get their allowance: while finding where noises are. Once
    // found, a noise's extent and shape are measured against steady playing.
    bool changeAllowance = true;
    // What playing alone would leave in band b at frame t (dB).
    auto expectedAt = [&](SampleIndex t, int b) {
        const auto i = static_cast<size_t>(t);
        const auto bi = static_cast<size_t>(b);
        const auto& f = features[i];
        const bool change = changeAllowance && nearChange[i] && !broadband[i];
        const double fromTotal = dbSum(bg[bi][i], f.tonalDb + (change ? changeNoiseOffset[bi] : bowNoiseOffset[bi]));
        const double fromBand = f.tonalBandDb[bi] + (change ? bandChangeOffset[bi] : bandNoiseOffset[bi]);
        return std::max(fromTotal, fromBand);
    };
    std::vector<double> totalLevels(static_cast<size_t>(frames));
    for (SampleIndex t = 0; t < frames; ++t) totalLevels[static_cast<size_t>(t)] = features[static_cast<size_t>(t)].totalDb;
    const auto totalBg = runningPercentile(totalLevels, medianRadius, 4, 0.5);

    auto excess = [&](SampleIndex t, int b) {
        return features[static_cast<size_t>(t)].residualDb[static_cast<size_t>(b)] - expectedAt(t, b);
    };

    // What the noise adds in each band (power), over what is expected here.
    auto added = [&](SampleIndex t, int b) {
        return std::max(0.0, fromDb(features[static_cast<size_t>(t)].residualDb[static_cast<size_t>(b)]) - fromDb(expectedAt(t, b)));
    };
    auto anyExcess = [&](SampleIndex t, double db) {
        for (int b = 0; b < kNumBands; ++b)
            if (edge[static_cast<size_t>(b + 1)] > edge[static_cast<size_t>(b)] && excess(t, b) >= db) return true;
        return false;
    };

    // Frames with excess in any band, grouped into segments (gaps of up to 2 frames bridged),
    // then widened while the excess stays within 5 dB of the threshold (the quieter start and
    // tail of the same noise).
    const double offDb = onDb - 5.0;
    const auto maxWiden = static_cast<SampleIndex>(0.3 * sampleRate / grid.hop);
    std::vector<Segment> segments;
    {
        std::vector<std::pair<SampleIndex, SampleIndex>> runs;
        SampleIndex runStart = -1, lastActive = -10;
        for (SampleIndex t = 0; t < frames; ++t) {
            if (anyExcess(t, onDb)) {
                if (runStart < 0) runStart = t;
                lastActive = t;
            } else if (runStart >= 0 && t - lastActive > 2) {
                runs.emplace_back(runStart, lastActive);
                runStart = -1;
            }
        }
        if (runStart >= 0) runs.emplace_back(runStart, lastActive);

        changeAllowance = false;
        struct Widened { SampleIndex first, last, core; };
        std::vector<Widened> widened;
        for (auto [r0, r1] : runs) {
            SampleIndex a0 = r0, a1 = r1;
            for (SampleIndex n = 0; n < maxWiden && a0 - 1 >= 0 && anyExcess(a0 - 1, offDb); ++n) --a0;
            for (SampleIndex n = 0; n < maxWiden && a1 + 1 < frames && anyExcess(a1 + 1, offDb); ++n) ++a1;
            if (!widened.empty() && a0 <= widened.back().last + 3) {
                widened.back().last = std::max(widened.back().last, a1);
                widened.back().core += r1 - r0 + 1;
            } else {
                widened.push_back({a0, a1, r1 - r0 + 1});
            }
        }

        for (const auto& w : widened) {
            const SampleIndex a0 = w.first, a1 = w.last;

            Segment seg;
            seg.firstFrame = a0;
            seg.lastFrame = a1;
            seg.coreFrames = w.core;
            std::array<double, kNumBands> sum{};
            int n = 0;
            for (SampleIndex t = a0; t <= a1; ++t, ++n)
                for (int b = 0; b < kNumBands; ++b) {
                    const double e = excess(t, b);
                    seg.meanExcess[static_cast<size_t>(b)] += e;
                    seg.peakExcess[static_cast<size_t>(b)] = std::max(seg.peakExcess[static_cast<size_t>(b)], e);
                    sum[static_cast<size_t>(b)] += added(t, b);
                }
            for (int b = 0; b < kNumBands; ++b) {
                seg.meanExcess[static_cast<size_t>(b)] /= std::max(1, n);
                seg.addedDb[static_cast<size_t>(b)] = toDb(sum[static_cast<size_t>(b)] / std::max(1, n));
            }
            for (SampleIndex t = a0; t <= a1; ++t) {
                seg.peakTotalJump = std::max(seg.peakTotalJump, totalLevels[static_cast<size_t>(t)] - totalBg[static_cast<size_t>(t)]);
                seg.broadbandFrames += broadband[static_cast<size_t>(t)] ? 1 : 0;
            }
            {
                std::vector<double> noisePower;
                for (SampleIndex t = a0; t <= a1; ++t) {
                    double sumPower = 0.0;
                    for (int b = kLow; b < kNumBands; ++b)
                        if (edge[static_cast<size_t>(b + 1)] > edge[static_cast<size_t>(b)]) sumPower += added(t, b);
                    noisePower.push_back(sumPower);
                }
                const auto peak = std::max_element(noisePower.begin(), noisePower.end());
                seg.peakFrame = a0 + static_cast<SampleIndex>(peak - noisePower.begin());
                seg.firstLoud = seg.lastLoud = seg.peakFrame;
                for (size_t i = 0; i < noisePower.size(); ++i)
                    if (noisePower[i] >= 0.25 * *peak) {
                        ++seg.loudFrames;
                        seg.firstLoud = std::min(seg.firstLoud, a0 + static_cast<SampleIndex>(i));
                        seg.lastLoud = std::max(seg.lastLoud, a0 + static_cast<SampleIndex>(i));
                    }
            }
            segments.push_back(seg);
        }
        changeAllowance = true;
    }
    checkProgress(progress, 0.7);

    const double hopSec = grid.hop / sampleRate;
    auto toEvent = [&](const Segment& s, EventKind kind, double lowHz, double highHz, double excessDb) {
        DetectedEvent e;
        e.kind = kind;
        // Frame t covers t*hop +- fftSize/2; the noise itself sits around the frame centres.
        const SampleIndex margin = static_cast<SampleIndex>(0.02 * sampleRate);
        e.range.start = std::max<SampleIndex>(0, s.firstFrame * grid.hop - grid.hop - margin);
        e.range.end = std::min<SampleIndex>(numSamples, s.lastFrame * grid.hop + grid.hop + margin);
        e.lowHz = static_cast<float>(lowHz);
        e.highHz = static_cast<float>(highHz >= nyquist * 0.95 ? 0.0 : highHz);
        e.levelDb = static_cast<float>(excessDb);
        e.confidence = static_cast<float>(std::clamp(0.35 + (excessDb - onDb) / 16.0, 0.05, 1.0));
        a.events.push_back(e);
    };

    std::vector<DetectedEvent> clicks;
    if (settings.detectClicks) {
        clicks = detectClicks(mono, numSamples, sampleRate, sens, settings.noteOnsets, progress);
        std::sort(clicks.begin(), clicks.end(),
                  [](const DetectedEvent& x, const DetectedEvent& y) { return x.range.start < y.range.start; });
    }

    const bool hasAir = edge[kAir + 1] > edge[kAir];
    // How much an even hiss fills the gaps between the partials (see hiddenBreathScore).
    const auto breathScore = settings.detectBreaths ? hiddenBreathScore(mono, numSamples, grid, frames)
                                                    : std::vector<double>(static_cast<size_t>(frames), 0.0);
    for (const auto& s : segments) {
        // Above the threshold for little more than one window's length: a click (every frame
        // that overlaps it hears it), left to the click detector.
        const double coreSeconds = static_cast<double>(s.coreFrames) * hopSec;
        const double window = grid.fftSize / sampleRate;
        // A click lights up every frame whose window reaches it (and a loud one rises above the
        // threshold even at the window's edges), so a noise around a click has to stand out for
        // a while in frames that don't hear the click.
        const auto pad = static_cast<SampleIndex>(0.01 * sampleRate);
        auto hearsClick = [&](SampleIndex t) {
            const SampleIndex centre = t * grid.hop;
            for (const auto& c : clicks)
                if (c.range.start < centre + grid.fftSize / 2 + pad && c.range.end > centre - grid.fftSize / 2 - pad) return true;
            return false;
        };
        bool hasClick = false;
        int awayFromClicks = 0;
        for (SampleIndex t = s.firstFrame; t <= s.lastFrame; ++t) {
            const bool near = hearsClick(t);
            hasClick = hasClick || near;
            if (!near && anyExcess(t, onDb)) ++awayFromClicks;
        }
        if (coreSeconds < window + 0.03 || (hasClick && awayFromClicks * hopSec < 0.035)) continue;
        const double dur = static_cast<double>(s.lastFrame - s.firstFrame + 1) * hopSec;
        // A short burst across which the playing swells by 12 dB or more, to loud notes straight
        // after (and with notes before it too), is the crunch of a loud chord or note starting:
        // the bow biting into the strings. (One after a rest may still be a cough.)
        if (dur <= 0.4) {
            double before = 0.0, after = 0.0;
            bool notesBefore = true, notesAfter = true;
            for (SampleIndex j = 1; j <= 4; ++j) {
                const auto& prev = features[static_cast<size_t>(std::max<SampleIndex>(0, s.firstFrame - j))];
                const auto& next = features[static_cast<size_t>(std::min<SampleIndex>(frames - 1, s.lastFrame + j))];
                before += prev.tonalDb / 4.0;
                after += next.tonalDb / 4.0;
                notesBefore = notesBefore && prev.mainF0 > 0.0;
                notesAfter = notesAfter && next.mainF0 > 0.0;
            }
            if (notesBefore && notesAfter && after >= loudTonal - 6.0 && after - before >= 12.0) continue;
        }
        const auto& p = s.peakExcess;
        const auto& A = s.addedDb;  // the noise's own spectrum, by band
        const double air = hasAir ? A[kAir] : -200.0;
        const double strongest = *std::max_element(p.begin(), p.end());
        const double loudest = *std::max_element(A.begin(), A.end());

        const double loudFor = static_cast<double>(s.loudFrames) * hopSec;
        double strongestAbove = 0.0;  // the largest rise in any band above the rumble band
        for (int b = kLow; b < kNumBands; ++b)
            if (b != kAir || hasAir) strongestAbove = std::max(strongestAbove, p[static_cast<size_t>(b)]);
        // Whether the notes sound through most of it, and how loudly; and how much of a hiss it
        // leaves between their partials.
        int withNotes = 0;
        double tonalSum = 0.0, fill = -200.0;
        for (SampleIndex t = s.firstFrame; t <= s.lastFrame; ++t) {
            const auto& f = features[static_cast<size_t>(t)];
            withNotes += f.mainF0 > 0.0 ? 1 : 0;
            tonalSum += f.tonalDb;
            fill = std::max(fill, breathScore[static_cast<size_t>(t)]);
        }
        const auto segFrames = static_cast<double>(s.lastFrame - s.firstFrame + 1);
        const bool underNotes = withNotes > segFrames / 2.0;
        const bool duringLoudPlaying = tonalSum / segFrames >= loudTonal - 7.0;

        // A rumble can come with bow noise above it, but it stands out most in the lowest band.
        if (p[kRumble] >= onDb + 8.0 && p[kRumble] >= strongestAbove + 2.0 && dur >= 0.3) {
            if (settings.detectRumble) toEvent(s, EventKind::rumble, 0.0, 200.0, p[kRumble]);
            continue;
        }

        // Rumble: the lowest band is where the noise is loudest, and it rises far more there than
        // anywhere above (the music in the other bands makes what the noise adds there unsure).
        if (A[kRumble] >= loudest - 3.0
            && ((A[kMid] < A[kRumble] - 10.0 && A[kHigh] < A[kRumble] - 10.0) || p[kRumble] >= strongestAbove + 8.0)) {
            // A rumble that barely clears the threshold is the low end of the room or the music.
            if (settings.detectRumble && dur >= 0.3 && p[kRumble] >= onDb + 6.0) toEvent(s, EventKind::rumble, 0.0, 200.0, p[kRumble]);
            continue;
        }
        // Page turn: a broadband rustle reaching well above 6 kHz, with about as much there as
        // anywhere. A long one may lean a little more to the mids.
        if (hasAir && A[kHigh] >= A[kMid] - 8.0 && air >= A[kHigh] - 4.5
            && (air >= loudest - 6.0 || (air >= loudest - 8.0 && dur >= 0.4))) {
            // Down to 100 Hz: paper thumps low too, and heal only takes out what the noise adds
            // (where it isn't masked), so a generous box costs nothing.
            // Unless it is all over within about one window: then it is a click the click
            // detector couldn't pick out of the music (placed where it is loudest).
            if (loudFor <= 0.06 && dur <= 0.35) {
                Segment at = s;
                at.firstFrame = s.firstLoud;
                at.lastFrame = s.lastLoud;
                if (settings.detectClicks) toEvent(at, EventKind::click, 0.0, nyquist, strongest);
                continue;
            }
            // Turning a page takes a while; a shorter rustle of highs is the bow's attack.
            // Paper rustles far above the room up there; the bow's own noise barely does.
            if (settings.detectPageTurns && dur >= 0.35 && p[kAir] >= onDb + 4.0) toEvent(s, EventKind::pageTurn, 100.0, nyquist, strongest);
            continue;
        }
        // Cough: a short burst in the voice's range (strongest from 600 Hz to 6 kHz, with some
        // below), that dies away quickly, without the paper's highs. Under the music it barely
        // lifts the total level, so it is judged by what it adds.
        if (dur <= 0.6 && loudFor <= 0.15 && strongest >= onDb + 4.0 && air < loudest - 6.0
            && std::max(A[kMid], A[kHigh]) >= loudest - 3.0 && A[kLow] >= loudest - 12.0) {
            // A cough lifts most bands at once for a while. Short of that, the burst is the
            // bow's own (an accent, a string crossing).
            const double broadFor = static_cast<double>(s.broadbandFrames) * hopSec;
            // A cough is a burst of breath noise, so it reaches well above 6 kHz too, if more softly.
            const bool reachesHighs = !hasAir || (p[kAir] >= onDb + 3.0 && air >= loudest - 16.0);
            if (settings.detectCoughs && broadFor >= 0.05 && reachesHighs) toEvent(s, EventKind::cough, 100.0, 8000.0, strongest);
            continue;
        }
        // Breath: a soft hiss in the mids and highs, without much below 600 Hz or above 6 kHz.
        if (dur >= 0.15 && std::max(A[kMid], A[kHigh]) >= loudest - 0.01 && A[kHigh] >= A[kMid] - 4.0 && A[kLow] < loudest - 6.0
            && air < loudest - 6.0) {
            // Under the notes, bow noise looks the same in broad bands; a breath also fills the gaps
            // between their partials.
            const bool fills = !underNotes || fill >= onDb - 1.0;
            if (settings.detectBreaths && dur <= 2.0 && fills) toEvent(s, EventKind::breath, 400.0, 6000.0, strongest);
            continue;
        }
        // Creak: low-mid rasp, little above 2 kHz, that goes on for a while and stands out (a
        // short or faint one is the bow digging into a low string). Creaks made of separate
        // knocks are found as trains of clicks.
        if (std::max(A[kLow], A[kMid]) >= loudest - 0.01 && A[kHigh] < loudest - 6.0) {
            // During loud playing that is the bow on the low strings.
            if (settings.detectCreaks && dur >= 0.25 && dur <= 3.0 && strongest >= onDb + 6.0 && !duringLoudPlaying)
                toEvent(s, EventKind::creak, 80.0, 3000.0, strongest);
            continue;
        }
        // Anything else: under the notes only what stands far out (the bow makes all sorts of
        // brief noises a little above the usual).
        if (dur >= 0.06 && strongest >= onDb + (underNotes ? 14.0 : 6.0)) toEvent(s, EventKind::other, 0.0, nyquist, strongest);
    }
    checkProgress(progress, 0.75);

    auto byStart = [](const DetectedEvent& x, const DetectedEvent& y) { return x.range.start < y.range.start; };
    auto absorb = [](DetectedEvent& into, const DetectedEvent& e) {
        into.range.start = std::min(into.range.start, e.range.start);
        into.range.end = std::max(into.range.end, e.range.end);
        into.lowHz = std::min(into.lowHz, e.lowHz);
        into.highHz = into.highHz <= 0.0f || e.highHz <= 0.0f ? 0.0f : std::max(into.highHz, e.highHz);
        into.levelDb = std::max(into.levelDb, e.levelDb);
        into.confidence = std::max(into.confidence, e.confidence);
    };

    // One cough is often two bursts; a page turn or creak can pause for a moment.
    std::sort(a.events.begin(), a.events.end(), byStart);
    {
        std::vector<DetectedEvent> merged;
        const auto maxGap = static_cast<SampleIndex>(0.3 * sampleRate);
        for (const auto& e : a.events) {
            // A noise without a name right next to a named one is part of it (the tail of a
            // cough, say).
            const bool joins = !merged.empty() && e.range.start - merged.back().range.end <= maxGap
                               && (merged.back().kind == e.kind || e.kind == EventKind::other || merged.back().kind == EventKind::other);
            if (joins) {
                if (merged.back().kind == EventKind::other) merged.back().kind = e.kind;
                absorb(merged.back(), e);
            } else {
                merged.push_back(e);
            }
        }
        a.events.swap(merged);
    }

    if (settings.detectClicks) {

        // Clicks a few ms apart are one click.
        std::vector<DetectedEvent> merged;
        for (const auto& c : clicks)
            if (!merged.empty() && c.range.start - merged.back().range.end <= static_cast<SampleIndex>(0.01 * sampleRate))
                absorb(merged.back(), c);
            else
                merged.push_back(c);

        // A rapid train of clicks is a creak (or rattle), not separate clicks, and so is a click
        // that crackles on for 40 ms or more (a bow click is over within about 15 ms).
        const auto trainGap = static_cast<SampleIndex>(0.08 * sampleRate);
        const auto rattle = static_cast<SampleIndex>(0.04 * sampleRate);
        std::vector<DetectedEvent> singles;
        for (size_t i = 0; i < merged.size();) {
            size_t j = i + 1;
            while (j < merged.size() && merged[j].range.start - merged[j - 1].range.end <= trainGap) ++j;
            bool rattles = false;
            for (size_t k = i; k < j; ++k) rattles = rattles || merged[k].range.length() >= rattle;
            if (j - i >= 3 || rattles) {
                DetectedEvent train = merged[i];
                for (size_t k = i + 1; k < j; ++k) absorb(train, merged[k]);
                train.kind = EventKind::creak;
                train.lowHz = 80.0f;
                train.highHz = 0.0f;
                singles.push_back(train);
            } else {
                singles.insert(singles.end(), merged.begin() + static_cast<long>(i), merged.begin() + static_cast<long>(j));
            }
            i = j;
        }

        // A click touching (or within 50 ms of) a longer noise is part of it.
        const auto near = static_cast<SampleIndex>(0.05 * sampleRate);
        for (auto& c : singles) {
            DetectedEvent* host = nullptr;
            for (auto& e : a.events)
                if (c.range.start < e.range.end + near && e.range.start - near < c.range.end) host = &e;
            // (A rattle inside a page turn is its crinkling.)
            const bool inside = host != nullptr && c.range.start >= host->range.start && c.range.end <= host->range.end;
            if (host != nullptr && (c.kind != EventKind::creak || host->kind == EventKind::creak || inside))
                absorb(*host, c);
            else
                a.events.push_back(c);
        }
        std::sort(a.events.begin(), a.events.end(), byStart);
    }

    // Breaths hidden under the playing (see hiddenBreathScore), where nothing else was found.
    if (settings.detectBreaths) {
        const auto& score = breathScore;
        const double threshold = onDb + 1.0;
        const auto maxReach = static_cast<SampleIndex>(0.4 / hopSec);
        for (SampleIndex t = 0; t < frames;) {
            if (score[static_cast<size_t>(t)] <= threshold) { ++t; continue; }
            SampleIndex end = t;
            double peak = 0.0;
            while (end < frames && score[static_cast<size_t>(end)] > threshold) peak = std::max(peak, score[static_cast<size_t>(end++)]);
            // The score holds only where the whole 0.15 s around it rose; the breath's softer start
            // and end reach further.
            Segment s;
            s.firstFrame = t;
            s.lastFrame = end - 1;
            for (SampleIndex n = 0; n < maxReach && s.firstFrame > 0 && score[static_cast<size_t>(s.firstFrame - 1)] > 0.0; ++n) --s.firstFrame;
            for (SampleIndex n = 0; n < maxReach && s.lastFrame + 1 < frames && score[static_cast<size_t>(s.lastFrame + 1)] > 0.0; ++n) ++s.lastFrame;
            const double dur = static_cast<double>(s.lastFrame - s.firstFrame + 1) * hopSec;
            t = end;
            if (dur > 2.5) continue;
            const SampleIndex from = s.firstFrame * grid.hop, to = s.lastFrame * grid.hop;
            bool taken = false;
            for (const auto& e : a.events) taken = taken || (e.range.start < to && e.range.end > from);
            if (!taken) toEvent(s, EventKind::breath, 400.0, 6000.0, peak);
        }
    }
    std::sort(a.events.begin(), a.events.end(), byStart);

    checkProgress(progress, 1.0);
    return a;
}

}  // namespace repaircore
