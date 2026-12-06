#pragma once

#include <complex>
#include <cstdint>
#include <vector>

#include "Fft.h"
#include "pitchcore/Analyzer.h"

namespace pitchcore::detail {

struct PitchCandidate {
    float f0Hz = 0.0f;
    float prob = 0.0f;
    float aperiodicity = 1.0f;
};

/// Probabilistic YIN (Mauch & Dixon 2014) frame analysis with band-limited sub-sample period refinement.
class YinFrameAnalyzer {
public:
    YinFrameAnalyzer(double sampleRate, const AnalysisSettings& settings);

    int hopSize() const { return hop_; }
    int windowSize() const { return window_; }

    /// Analyse the frame centred on sample `center` of x (length n, zero outside).
    /// Appends candidates (probabilities sum to <= 1), returns frame RMS in dBFS.
    float analyze(const float* x, std::int64_t n, std::int64_t center, std::vector<PitchCandidate>& out,
                  float& minAperiodicity);

    /// The difference function for period P compares two windows whose midpoint lies this many
    /// samples after the nominal frame centre; used to re-centre the track in time.
    double timeOffset(double periodSamples) const;

private:
    double refinePeriod(int tau0) const;
    double differenceAt(double tau) const;

    double betaCdf(double x) const;

    double sampleRate_;
    double betaB_;
    int hop_, window_, minLag_, maxLag_, frameLength_;
    Fft fft_;
    std::vector<std::complex<double>> spectrum_;
    std::vector<double> frame_, energyPrefix_, corr_, diff_, cmnd_;
};

/// Viterbi decoding of the pYIN pitch HMM (pitched + unpitched states over log-frequency bins),
/// using fixed-lag decoding so memory stays bounded for hour-long takes.
class PitchHmm {
public:
    PitchHmm(double minHz, double maxHz, double hopSeconds);

    /// candidates[t] holds the candidates of frame t. Returns decoded f0 per frame (0 = unvoiced).
    std::vector<float> decode(const std::vector<std::vector<PitchCandidate>>& candidates,
                              const ProgressCallback& progress, double progressStart, double progressSpan) const;

private:
    int binOf(double hz) const;
    double minCents_, binCents_;
    int bins_, band_;
};

}  // namespace pitchcore::detail
