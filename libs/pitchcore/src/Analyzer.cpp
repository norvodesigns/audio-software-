#include "pitchcore/Analyzer.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "HarmonicRefiner.h"
#include "Polyphony.h"
#include "PitchTracker.h"
#include "Segmenter.h"

namespace pitchcore {

AnalysisSettings AnalysisSettings::violin() { return AnalysisSettings{}; }

AnalysisSettings AnalysisSettings::viola() {
    AnalysisSettings s;
    s.minFrequencyHz = 118.0;  // C3 = 130.8 Hz
    s.maxFrequencyHz = 2400.0;
    s.windowSeconds = 0.027;
    return s;
}

AnalysisSettings AnalysisSettings::cello() {
    AnalysisSettings s;
    s.minFrequencyHz = 58.0;  // C2 = 65.4 Hz
    s.maxFrequencyHz = 1600.0;
    s.windowSeconds = 0.04;
    s.highPassHz = 35.0;
    return s;
}

AnalysisSettings AnalysisSettings::voice() {
    AnalysisSettings s;
    s.minFrequencyHz = 70.0;
    s.maxFrequencyHz = 1500.0;
    s.windowSeconds = 0.035;
    s.maxVibratoExtentCents = 220.0;
    s.highPassHz = 50.0;
    return s;
}

namespace {

// 2nd-order Butterworth high-pass (RBJ), run in double precision.
void highPass(std::vector<float>& x, double sampleRate, double cutoff) {
    if (cutoff <= 0.0 || cutoff >= sampleRate * 0.45) return;
    const double pi = 3.14159265358979323846;
    const double w0 = 2.0 * pi * cutoff / sampleRate;
    const double cw = std::cos(w0), sw = std::sin(w0);
    const double alpha = sw / (2.0 * std::sqrt(0.5));
    const double a0 = 1.0 + alpha;
    const double b0 = (1.0 + cw) / 2.0 / a0, b1 = -(1.0 + cw) / a0, b2 = b0;
    const double a1 = -2.0 * cw / a0, a2 = (1.0 - alpha) / a0;
    double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    for (auto& s : x) {
        const double in = s;
        const double y = b0 * in + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
        x2 = x1; x1 = in; y2 = y1; y1 = y;
        s = static_cast<float>(y);
    }
}

}  // namespace

Analysis analyze(const float* const* channels, int numChannels, SampleIndex numSamples, double sampleRate,
                 const AnalysisSettings& settings, const ProgressCallback& progress) {
    Analysis A;
    A.sampleRate = sampleRate;
    A.numSamples = numSamples;

    detail::YinFrameAnalyzer yin(sampleRate, settings);
    A.hopSize = yin.hopSize();
    if (numSamples <= 0 || numChannels <= 0) return A;

    std::vector<float> mono(static_cast<size_t>(numSamples), 0.0f);
    const float g = 1.0f / static_cast<float>(numChannels);
    for (int ch = 0; ch < numChannels; ++ch)
        for (SampleIndex i = 0; i < numSamples; ++i) mono[static_cast<size_t>(i)] += channels[ch][i] * g;
    highPass(mono, sampleRate, settings.highPassHz);

    const int T = static_cast<int>(numSamples / A.hopSize) + 1;
    std::vector<std::vector<detail::PitchCandidate>> cands(static_cast<size_t>(T));
    A.frames.resize(static_cast<size_t>(T));
    for (int t = 0; t < T; ++t) {
        float aper = 1.0f;
        auto& fr = A.frames[static_cast<size_t>(t)];
        fr.rmsDb = yin.analyze(mono.data(), numSamples, static_cast<SampleIndex>(t) * A.hopSize,
                               cands[static_cast<size_t>(t)], aper);
        fr.aperiodicity = aper;
        if (progress && (t % 1024) == 0 && !progress(0.7 * t / T)) throw Cancelled{};
    }

    // Silence gate relative to the loud level of the source.
    {
        std::vector<float> levels;
        levels.reserve(static_cast<size_t>(T));
        for (const auto& f : A.frames)
            if (f.rmsDb > settings.absoluteSilenceDb) levels.push_back(f.rmsDb);
        double gate = settings.absoluteSilenceDb;
        if (!levels.empty()) {
            const size_t k = static_cast<size_t>(0.95 * static_cast<double>(levels.size() - 1));
            std::nth_element(levels.begin(), levels.begin() + static_cast<long>(k), levels.end());
            gate = std::max(gate, static_cast<double>(levels[k]) - settings.silenceBelowLoudDb);
        }
        for (int t = 0; t < T; ++t) {
            const double level = A.frames[static_cast<size_t>(t)].rmsDb;
            const double w = std::clamp((level - (gate - 6.0)) / 6.0, 0.0, 1.0);
            double sum = 0.0;
            for (auto& c : cands[static_cast<size_t>(t)]) {
                c.prob = static_cast<float>(c.prob * w);
                sum += c.prob;
            }
            A.frames[static_cast<size_t>(t)].voicedProb = static_cast<float>(std::min(1.0, sum));
        }
    }

    detail::PitchHmm hmm(settings.minFrequencyHz, settings.maxFrequencyHz, A.hopSize / sampleRate);
    auto f0 = hmm.decode(cands, progress, 0.7, 0.25);
    for (int t = 0; t < T; ++t) {
        auto& fr = A.frames[static_cast<size_t>(t)];
        fr.f0Hz = f0[static_cast<size_t>(t)];
        if (fr.f0Hz > 0.0f) {
            for (const auto& c : cands[static_cast<size_t>(t)])
                if (c.f0Hz == fr.f0Hz) fr.aperiodicity = c.aperiodicity;
        }
    }
    if (settings.subOctaveCheck)
        detail::fixSubOctaves(mono.data(), numSamples, sampleRate, A.hopSize, settings.maxFrequencyHz, f0);
    if (settings.harmonicRefinement) {
        detail::HarmonicRefiner refiner(sampleRate);
        for (int t = 0; t < T; ++t) {
            float& f = f0[static_cast<size_t>(t)];
            if (f > 0.0f)
                f = static_cast<float>(refiner.refine(mono.data(), numSamples, static_cast<SampleIndex>(t) * A.hopSize, f));
        }
    }
    std::vector<float> secondLevel;
    if (settings.detectDoubleStops)
    {
        std::vector<float> level(static_cast<size_t>(T));
        for (int t = 0; t < T; ++t) level[static_cast<size_t>(t)] = A.frames[static_cast<size_t>(t)].rmsDb;
        detail::detectDoubleStops(mono.data(), numSamples, sampleRate, A.hopSize, settings.minFrequencyHz,
                                  settings.maxFrequencyHz, level, f0, A.secondCents, secondLevel);
    }
    // Each estimate describes the signal around centre + timeOffset(period); resample the pitch
    // (in cents) back onto the frame grid so fast vibrato is not delayed for high notes.
    {
        std::vector<float> aligned(static_cast<size_t>(T), 0.0f);
        const double hop = A.hopSize;
        for (int t = 0; t < T; ++t) {
            const float f = f0[static_cast<size_t>(t)];
            if (f <= 0.0f) continue;
            const auto effTime = [&](int k) { return k * hop + yin.timeOffset(sampleRate / f0[static_cast<size_t>(k)]); };
            const double target = t * hop;
            const double here = effTime(t);
            const int k = here > target ? t - 1 : t + 1;
            if (k < 0 || k >= T || f0[static_cast<size_t>(k)] <= 0.0f) {
                aligned[static_cast<size_t>(t)] = f;
                continue;
            }
            const double there = effTime(k);
            const double ct = hzToCents(f), ck = hzToCents(f0[static_cast<size_t>(k)]);
            if (std::abs(ct - ck) > 100.0 || there == here) {
                aligned[static_cast<size_t>(t)] = f;
                continue;
            }
            const double w = (target - here) / (there - here);
            aligned[static_cast<size_t>(t)] = static_cast<float>(centsToHz(ct + w * (ck - ct)));
        }
        for (int t = 0; t < T; ++t) A.frames[static_cast<size_t>(t)].f0Hz = aligned[static_cast<size_t>(t)];
    }
    if (progress && !progress(0.95)) throw Cancelled{};

    detail::segmentNotes(A, settings);
    if (settings.detectDoubleStops) {
        detail::rejectRingingStrings(A, secondLevel, settings);
        detail::absorbTransitionOverlaps(A, settings);
        detail::refineSecondPitches(mono.data(), numSamples, A, settings);
    }
    if (progress) progress(1.0);
    return A;
}

Analysis analyzeMono(const float* samples, SampleIndex numSamples, double sampleRate,
                     const AnalysisSettings& settings, const ProgressCallback& progress) {
    const float* ch[1] = {samples};
    return analyze(ch, 1, numSamples, sampleRate, settings, progress);
}

void resegment(Analysis& analysis, const AnalysisSettings& settings) { detail::segmentNotes(analysis, settings); }

bool splitNote(Analysis& analysis, std::size_t noteIndex, SampleIndex atSample, const AnalysisSettings& settings) {
    if (noteIndex >= analysis.notes.size()) return false;
    Note& n = analysis.notes[noteIndex];
    if (atSample <= n.start || atSample >= n.end) return false;
    Note second = n;
    second.start = atSample;
    n.end = atSample;
    detail::computeNoteStats(analysis, settings, n);
    detail::computeNoteStats(analysis, settings, second);
    analysis.notes.insert(analysis.notes.begin() + static_cast<long>(noteIndex) + 1, second);
    return true;
}

bool mergeWithNext(Analysis& analysis, std::size_t noteIndex, const AnalysisSettings& settings) {
    if (noteIndex + 1 >= analysis.notes.size()) return false;
    Note& n = analysis.notes[noteIndex];
    n.end = analysis.notes[noteIndex + 1].end;
    analysis.notes.erase(analysis.notes.begin() + static_cast<long>(noteIndex) + 1);
    detail::computeNoteStats(analysis, settings, n);
    return true;
}

}  // namespace pitchcore
