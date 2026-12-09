#include "pitchcore/Renderer.h"

#include <memory>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

#include "DoubleStop.h"
#include "Segmenter.h"
#include "Sinc.h"

namespace pitchcore {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kSyncRun = 8;           // marks of a zero-correction unvoiced run before a mark is a safe restart point
constexpr double kMinRatio = 0.5;     // render shifts are limited to +/- one octave
constexpr double kMaxRatio = 2.0;

/// Pitch marks and per-sample control derived from the analysis and the correction curve. Depends
/// only on (analysis, curve), never on the audio or the requested range, so every range of a render
/// sees identical marks.
class Plan {
public:
    Plan(const Analysis& a, const CorrectionCurve& c) : A(a), C(c), sr(a.sampleRate), hop(a.hopSize) {
        T = static_cast<int>(A.frames.size());
        buildMarkF0();
        buildMarks();
        buildDoubleStops();
        for (const auto* v : {&C.shiftCents, &C.formantCents})
            for (float x : *v) psolaActive = psolaActive || x != 0.0f;
    }

    /// Pitch-synchronous part has nothing to do (only double stops move, or nothing).
    bool psolaIdentity() const { return !psolaActive; }

    double ratioAt(double t) const {
        const double cents = frameInterp(C.shiftCents, t);
        return std::clamp(std::exp2(cents / 1200.0), kMinRatio, kMaxRatio);
    }
    double betaAt(double t) const {
        const double cents = frameInterp(C.formantCents, t);
        return std::clamp(std::exp2(cents / 1200.0), kMinRatio, kMaxRatio);
    }

    const Analysis& A;
    const CorrectionCurve& C;
    double sr;
    int hop;
    int T = 0;
    std::vector<float> markF0;    // per frame: f0 used for pitch marks (0 = unpitched spacing)
    std::vector<double> marks;    // analysis pitch marks (sample positions)
    std::vector<char> sync;       // mark sits in an unvoiced, uncorrected stretch
    std::vector<char> syncStart;  // safe restart point for range rendering
    double maxSpacing = 0.0;
    std::vector<detail::DoubleStopShifter> doubleStops;  // double stops moved note by note
    SampleIndex doubleStopContext = 0;
    bool psolaActive = false;

    int frameIndex(double t) const { return std::clamp(static_cast<int>(std::floor(t / hop)), 0, std::max(0, T - 1)); }

private:
    double frameInterp(const std::vector<float>& v, double t) const {
        if (v.empty()) return 0.0;
        const double x = t / hop;
        if (x <= 0.0) return v.front();
        const int i = static_cast<int>(std::floor(x));
        if (i >= static_cast<int>(v.size()) - 1) return v.back();
        const double a = x - i;
        const float v0 = v[static_cast<size_t>(i)], v1 = v[static_cast<size_t>(i + 1)];
        if (v0 == v1) return v0;
        return v0 + a * (v1 - v0);
    }

    bool active(int f) const {
        return (f < static_cast<int>(C.shiftCents.size()) && C.shiftCents[static_cast<size_t>(f)] != 0.0f) ||
               (f < static_cast<int>(C.formantCents.size()) && C.formantCents[static_cast<size_t>(f)] != 0.0f);
    }

    void buildDoubleStops() {
        if (C.doubleStopMainCents.empty() && C.doubleStopSecondCents.empty()) return;
        for (size_t i = 0; i < A.notes.size(); ++i) {
            if (!A.notes[i].isDoubleStop()) continue;
            detail::DoubleStopShifter d(A, static_cast<int>(i), C.doubleStopMainCents, C.doubleStopSecondCents);
            if (!d.active()) continue;
            doubleStopContext = std::max(doubleStopContext, d.context());
            doubleStops.push_back(std::move(d));
        }
    }

    void buildMarkF0() {
        markF0.assign(static_cast<size_t>(T), 0.0f);
        // Where correction is active but the frame is unvoiced (release tails, attack ramps), keep
        // marks pitch-synchronous using the nearest voiced pitch.
        std::vector<float> prev(static_cast<size_t>(T), 0.0f), next(static_cast<size_t>(T), 0.0f);
        float last = 0.0f;
        for (int f = 0; f < T; ++f) {
            if (A.frames[static_cast<size_t>(f)].f0Hz > 0.0f) last = A.frames[static_cast<size_t>(f)].f0Hz;
            prev[static_cast<size_t>(f)] = last;
        }
        last = 0.0f;
        for (int f = T - 1; f >= 0; --f) {
            if (A.frames[static_cast<size_t>(f)].f0Hz > 0.0f) last = A.frames[static_cast<size_t>(f)].f0Hz;
            next[static_cast<size_t>(f)] = last;
        }
        for (int f = 0; f < T; ++f) {
            const float f0 = A.frames[static_cast<size_t>(f)].f0Hz;
            if (f0 > 0.0f) markF0[static_cast<size_t>(f)] = f0;
            else if (active(f)) markF0[static_cast<size_t>(f)] = prev[static_cast<size_t>(f)] > 0.0f ? prev[static_cast<size_t>(f)] : next[static_cast<size_t>(f)];
        }
    }

    double periodAt(double t) const {
        const double unvoiced = sr * 0.004;
        if (T == 0) return unvoiced;
        const double x = t / hop;
        const int i = std::clamp(static_cast<int>(std::floor(x)), 0, T - 1);
        const int j = std::min(i + 1, T - 1);
        const float f0a = markF0[static_cast<size_t>(i)], f0b = markF0[static_cast<size_t>(j)];
        double f0;
        if (f0a > 0.0f && f0b > 0.0f) {
            const double a = std::clamp(x - i, 0.0, 1.0);
            f0 = f0a + a * (f0b - f0a);
        } else if (f0a > 0.0f) {
            f0 = f0a;
        } else if (f0b > 0.0f) {
            f0 = f0b;
        } else {
            return unvoiced;
        }
        return sr / f0;
    }

    void buildMarks() {
        const double end = static_cast<double>(A.numSamples) + sr * 0.05;
        marks.clear();
        double m = 0.0;
        marks.push_back(m);
        while (m < end) {
            const double p0 = periodAt(m);
            const double p = periodAt(m + 0.5 * p0);
            m += std::max(2.0, p);
            marks.push_back(m);
        }
        const size_t M = marks.size();
        sync.assign(M, 0);
        syncStart.assign(M, 0);
        for (size_t j = 0; j < M; ++j) {
            const double lo = j > 0 ? marks[j - 1] : marks[j];
            const double hi = j + 1 < M ? marks[j + 1] : marks[j];
            const int f0 = std::max(0, static_cast<int>(std::floor(lo / hop)) - 1);
            const int f1 = std::min(T - 1, static_cast<int>(std::ceil(hi / hop)) + 1);
            bool ok = true;
            for (int f = f0; f <= f1 && ok; ++f)
                if (active(f) || markF0[static_cast<size_t>(f)] > 0.0f) ok = false;
            sync[j] = ok ? 1 : 0;
            if (j > 0) maxSpacing = std::max(maxSpacing, marks[j] - marks[j - 1]);
        }
        int run = 0;
        for (size_t j = 0; j < M; ++j) {
            run = sync[j] ? run + 1 : 0;
            syncStart[j] = run > kSyncRun ? 1 : 0;
        }
    }
};


}  // namespace

namespace {

void copyThrough(const float* const* sourceWindow, SampleIndex srcStart, SampleIndex srcLength, int numChannels,
                 SampleIndex N, SampleIndex startSample, SampleIndex numSamples, float* const* dest) {
    for (int ch = 0; ch < numChannels; ++ch)
        for (SampleIndex i = 0; i < numSamples; ++i) {
            const SampleIndex s = startSample + i - srcStart;
            dest[ch][i] = (startSample + i >= 0 && startSample + i < N && s >= 0 && s < srcLength) ? sourceWindow[ch][s] : 0.0f;
        }
}

/// Shared implementation. `source` holds samples [srcStart, srcStart + srcLength) of the full
/// source; reads outside it (and outside [0, N)) are zero.
void renderImpl(const float* const* sourceWindow, SampleIndex srcStart, SampleIndex srcLength, int numChannels,
                const Analysis& analysis, const CorrectionCurve& curve, const Plan* prepared, SampleIndex startSample,
                SampleIndex numSamples, float* const* dest, const ProgressCallback& progress) {
    if (numSamples <= 0 || numChannels <= 0) return;
    const SampleIndex N = analysis.numSamples;
    if (curve.isIdentity() || analysis.frames.empty()) {
        copyThrough(sourceWindow, srcStart, srcLength, numChannels, N, startSample, numSamples, dest);
        if (progress) progress(1.0);
        return;
    }
    std::unique_ptr<Plan> own;
    if (!prepared) own = std::make_unique<Plan>(analysis, curve);
    const Plan& plan = prepared ? *prepared : *own;

    // Double stops moved note by note: their change is added to the source first (a pass of its
    // own, independent of the requested range), then the pitch-synchronous pass runs on that.
    std::vector<std::vector<float>> modified;
    std::vector<const float*> modifiedPtrs;
    if (!plan.doubleStops.empty()) {
        const SampleIndex ctx = static_cast<SampleIndex>(std::ceil(1.5 * plan.maxSpacing)) + detail::SincInterpolator::kHalfWidth + 4;
        const SampleIndex r0 = std::max<SampleIndex>({srcStart, startSample - ctx, 0});
        const SampleIndex r1 = std::min<SampleIndex>({srcStart + srcLength, startSample + numSamples + ctx, N});
        bool touches = false;
        for (const auto& d : plan.doubleStops) touches = touches || (d.begin() < r1 && d.end() > r0);
        if (touches && r1 > r0) {
            modified.assign(static_cast<size_t>(numChannels), std::vector<float>(static_cast<size_t>(r1 - r0)));
            for (int ch = 0; ch < numChannels; ++ch) {
                std::copy(sourceWindow[ch] + (r0 - srcStart), sourceWindow[ch] + (r1 - srcStart), modified[static_cast<size_t>(ch)].begin());
                modifiedPtrs.push_back(modified[static_cast<size_t>(ch)].data());
            }
            std::vector<float*> outPtrs;
            for (auto& m : modified) outPtrs.push_back(m.data());
            for (const auto& d : plan.doubleStops)
                d.addChange(sourceWindow, srcStart, srcLength, numChannels, r0, r1, outPtrs.data(), r0);
            sourceWindow = modifiedPtrs.data();
            srcStart = r0;
            srcLength = r1 - r0;
        }
    }
    if (plan.psolaIdentity()) {
        copyThrough(sourceWindow, srcStart, srcLength, numChannels, N, startSample, numSamples, dest);
        if (progress) progress(1.0);
        return;
    }
    const SampleIndex winLen = std::min(srcLength, N - srcStart);
    const auto& marks = plan.marks;
    const int M = static_cast<int>(marks.size());
    const SampleIndex outStart = startSample, outEnd = startSample + numSamples;

    // Restart from the latest safe sync mark at or before the requested range.
    int j = 0;
    for (int k = M - 1; k >= 0; --k) {
        if (plan.syncStart[static_cast<size_t>(k)] && marks[static_cast<size_t>(k)] <= static_cast<double>(outStart)) {
            j = k;
            break;
        }
    }
    double ts = marks[static_cast<size_t>(j)];

    std::vector<double> wsum(static_cast<size_t>(numSamples), 0.0);
    for (int ch = 0; ch < numChannels; ++ch) std::fill(dest[ch], dest[ch] + numSamples, 0.0f);

    const auto& sinc = detail::SincInterpolator::instance();
    float taps[detail::SincInterpolator::kTaps];
    const double maxExtent = plan.maxSpacing / kMinRatio + 2.0;
    const double progressSpan = std::max(1.0, static_cast<double>(outEnd) - ts);
    const double progressOrigin = ts;
    double nextProgress = ts;

    while (ts - maxExtent < static_cast<double>(outEnd) && ts < static_cast<double>(N) + maxExtent) {
        // Nearest analysis mark (ts only moves forward).
        while (j + 1 < M && std::abs(marks[static_cast<size_t>(j + 1)] - ts) <= std::abs(marks[static_cast<size_t>(j)] - ts)) ++j;
        if (plan.sync[static_cast<size_t>(j)]) ts = marks[static_cast<size_t>(j)];

        const double r = plan.ratioAt(ts);
        const double beta = plan.betaAt(ts);
        const double mj = marks[static_cast<size_t>(j)];
        const double right = (j + 1 < M ? marks[static_cast<size_t>(j + 1)] : mj + plan.maxSpacing) - mj;
        const double left = j > 0 ? mj - marks[static_cast<size_t>(j - 1)] : right;
        const double L = left / beta, R = right / beta;

        const SampleIndex n0 = std::max<SampleIndex>(static_cast<SampleIndex>(std::floor(ts - L)) + 1, outStart);
        const SampleIndex n1 = std::min<SampleIndex>(static_cast<SampleIndex>(std::ceil(ts + R)) - 1, outEnd - 1);
        if (n0 <= n1) {
            if (beta == 1.0) {
                // Constant fractional offset over the grain: compute the interpolation taps once.
                const double d = ts - mj;  // read position = n - d
                const double fl = std::floor(-d);
                const double frac = -d - fl;
                const SampleIndex offset = static_cast<SampleIndex>(fl);
                sinc.taps(frac, taps);
                const bool exact = frac == 0.0;
                for (SampleIndex n = n0; n <= n1; ++n) {
                    const double u = static_cast<double>(n) - ts;
                    const double w = u < 0.0 ? 0.5 + 0.5 * std::cos(kPi * u / L) : 0.5 + 0.5 * std::cos(kPi * u / R);
                    const SampleIndex src = n + offset;
                    const size_t o = static_cast<size_t>(n - outStart);
                    wsum[o] += w;
                    for (int ch = 0; ch < numChannels; ++ch) {
                        const SampleIndex w0 = src - srcStart;
                        const float x = exact ? ((w0 >= 0 && w0 < winLen) ? sourceWindow[ch][w0] : 0.0f)
                                              : detail::applyTaps(sourceWindow[ch], winLen, w0, taps);
                        dest[ch][o] += static_cast<float>(w * x);
                    }
                }
            } else {
                for (SampleIndex n = n0; n <= n1; ++n) {
                    const double u = static_cast<double>(n) - ts;
                    const double w = u < 0.0 ? 0.5 + 0.5 * std::cos(kPi * u / L) : 0.5 + 0.5 * std::cos(kPi * u / R);
                    const double pos = mj + beta * u;
                    const double fl = std::floor(pos);
                    sinc.taps(pos - fl, taps);
                    const size_t o = static_cast<size_t>(n - outStart);
                    wsum[o] += w;
                    for (int ch = 0; ch < numChannels; ++ch)
                        dest[ch][o] += static_cast<float>(
                            w * detail::applyTaps(sourceWindow[ch], winLen, static_cast<SampleIndex>(fl) - srcStart, taps));
                }
            }
        }

        // Advance by the local analysis period divided by the pitch ratio.
        int k = j;
        while (k > 0 && marks[static_cast<size_t>(k)] > ts) --k;
        while (k + 1 < M && marks[static_cast<size_t>(k + 1)] <= ts) ++k;
        const double spacing = k + 1 < M ? marks[static_cast<size_t>(k + 1)] - marks[static_cast<size_t>(k)] : plan.maxSpacing;
        ts += spacing / r;

        if (progress && ts >= nextProgress) {
            nextProgress = ts + std::max(4096.0, 0.02 * progressSpan);
            if (!progress(std::clamp((ts - progressOrigin) / progressSpan, 0.0, 0.999))) throw Cancelled{};
        }
    }

    for (SampleIndex i = 0; i < numSamples; ++i) {
        const double w = wsum[static_cast<size_t>(i)];
        const SampleIndex s = outStart + i;
        for (int ch = 0; ch < numChannels; ++ch) {
            if (s < 0 || s >= N) dest[ch][i] = 0.0f;
            else if (w > 1e-9) dest[ch][i] = static_cast<float>(dest[ch][i] / w);
        }
    }
    if (progress) progress(1.0);
}

}  // namespace

void render(const float* const* source, int numChannels, const Analysis& analysis, const CorrectionCurve& curve,
            SampleIndex startSample, SampleIndex numSamples, float* const* dest, const ProgressCallback& progress) {
    renderImpl(source, 0, analysis.numSamples, numChannels, analysis, curve, nullptr, startSample, numSamples, dest,
               progress);
}

namespace {
SampleRange requiredRange(const Analysis& analysis, const CorrectionCurve& curve, const Plan* plan,
                          SampleIndex startSample, SampleIndex numSamples) {
    const SampleIndex N = analysis.numSamples;
    SampleRange r;
    if (numSamples <= 0) return r;
    SampleIndex context = 0;
    if (!curve.isIdentity() && !analysis.frames.empty()) {
        // A grain read stays within 1.5 mark spacings of its output position (nearest-mark
        // selection, formant read rates 0.5..2), plus the interpolation taps.
        std::unique_ptr<Plan> own;
        if (!plan) own = std::make_unique<Plan>(analysis, curve);
        const Plan& p = plan ? *plan : *own;
        context = static_cast<SampleIndex>(std::ceil(1.5 * p.maxSpacing)) + detail::SincInterpolator::kHalfWidth + 4;
        // Moved double stops read up to one fit window beyond the samples they change.
        if (!p.doubleStops.empty()) context += p.doubleStopContext;
    }
    r.start = std::clamp<SampleIndex>(startSample - context, 0, N);
    r.end = std::clamp<SampleIndex>(startSample + numSamples + context, 0, N);
    return r;
}
}  // namespace

SampleRange requiredSourceRange(const Analysis& analysis, const CorrectionCurve& curve, SampleIndex startSample,
                                SampleIndex numSamples) {
    return requiredRange(analysis, curve, nullptr, startSample, numSamples);
}

void renderFromWindow(const float* const* source, SampleIndex sourceStart, SampleIndex sourceLength, int numChannels,
                      const Analysis& analysis, const CorrectionCurve& curve, SampleIndex startSample,
                      SampleIndex numSamples, float* const* dest, const ProgressCallback& progress) {
    renderImpl(source, sourceStart, sourceLength, numChannels, analysis, curve, nullptr, startSample, numSamples, dest,
               progress);
}

struct PreparedRender::Impl {
    Impl(const Analysis& a, const CorrectionCurve& c) : analysis(a), curve(c), plan(analysis, curve) {}
    Analysis analysis;
    CorrectionCurve curve;
    Plan plan;
};

PreparedRender::PreparedRender(const Analysis& analysis, const CorrectionCurve& curve)
    : impl_(std::make_unique<Impl>(analysis, curve)) {}
PreparedRender::~PreparedRender() = default;
PreparedRender::PreparedRender(PreparedRender&&) noexcept = default;
PreparedRender& PreparedRender::operator=(PreparedRender&&) noexcept = default;

SampleRange PreparedRender::requiredSourceRange(SampleIndex startSample, SampleIndex numSamples) const {
    return requiredRange(impl_->analysis, impl_->curve, &impl_->plan, startSample, numSamples);
}

void PreparedRender::render(const float* const* source, SampleIndex sourceStart, SampleIndex sourceLength,
                            int numChannels, SampleIndex startSample, SampleIndex numSamples, float* const* dest,
                            const ProgressCallback& progress) const {
    renderImpl(source, sourceStart, sourceLength, numChannels, impl_->analysis, impl_->curve, &impl_->plan, startSample,
               numSamples, dest, progress);
}

void renderAll(const float* const* source, int numChannels, const Analysis& analysis, const PitchEdit& edit,
               float* const* dest, const ProgressCallback& progress) {
    const auto curve = buildCorrectionCurve(analysis, edit);
    render(source, numChannels, analysis, curve, 0, analysis.numSamples, dest, progress);
}

SampleRange changedRange(const Analysis& analysis, const CorrectionCurve& before, const CorrectionCurve& after) {
    const int T = static_cast<int>(analysis.frames.size());
    auto at = [](const std::vector<float>& v, int f) { return f < static_cast<int>(v.size()) ? v[static_cast<size_t>(f)] : 0.0f; };
    int first = -1, last = -1;
    for (int f = 0; f < T; ++f) {
        if (at(before.shiftCents, f) != at(after.shiftCents, f) || at(before.formantCents, f) != at(after.formantCents, f)) {
            if (first < 0) first = f;
            last = f;
        }
    }
    // A double stop moved note by note changes as a whole (its phase tracks run through the note)
    // when either of its shift curves changes anywhere inside it.
    SampleIndex dsStart = std::numeric_limits<SampleIndex>::max(), dsEnd = std::numeric_limits<SampleIndex>::min();
    for (const auto& n : analysis.notes) {
        if (!n.isDoubleStop()) continue;
        const int f0 = std::max(0, static_cast<int>(n.start / analysis.hopSize) - 1);
        const int f1 = std::min(T, static_cast<int>(n.end / analysis.hopSize) + 2);
        bool differs = false;
        for (int f = f0; f < f1 && !differs; ++f)
            differs = at(before.doubleStopMainCents, f) != at(after.doubleStopMainCents, f) ||
                      at(before.doubleStopSecondCents, f) != at(after.doubleStopSecondCents, f);
        if (!differs) continue;
        dsStart = std::min(dsStart, n.start);
        dsEnd = std::max(dsEnd, n.end);
    }
    const bool dsChanged = dsStart < dsEnd;
    if (first < 0 && !dsChanged) return {};
    const double margin = analysis.sampleRate * 0.03;
    const Plan pa(analysis, after), pb(analysis, before);
    SampleRange r;
    r.start = analysis.numSamples;
    r.end = 0;
    if (first >= 0) {
        r.start = std::max<SampleIndex>(0, static_cast<SampleIndex>((first - 1) * static_cast<double>(analysis.hopSize) - margin));
        // After the last change both renders realign at the next restart point of either curve.
        const double lastSample = (last + 1.0) * analysis.hopSize;
        auto nextSync = [&](const Plan& p) {
            for (size_t k = 0; k < p.marks.size(); ++k)
                if (p.syncStart[k] && p.marks[k] > lastSample) return p.marks[k];
            return static_cast<double>(analysis.numSamples);
        };
        const double resync = std::max(nextSync(pa), nextSync(pb));
        r.end = std::min<SampleIndex>(analysis.numSamples, static_cast<SampleIndex>(std::ceil(resync + margin)));
    }
    if (dsChanged) {
        // The pitch-synchronous pass reads the changed source up to 1.5 mark spacings away.
        const double spacing = std::max(pa.maxSpacing, pb.maxSpacing);
        const SampleIndex ctx = static_cast<SampleIndex>(std::ceil(std::max(1.5 * spacing + detail::SincInterpolator::kHalfWidth + 4, margin)));
        r.start = std::min(r.start, std::max<SampleIndex>(0, dsStart - ctx));
        r.end = std::max(r.end, std::min(analysis.numSamples, dsEnd + ctx));
    }
    return r;
}

}  // namespace pitchcore
