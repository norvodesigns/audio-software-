#pragma once

#include <cstdint>
#include <vector>

#include "pitchcore/Analyzer.h"

namespace pitchcore::detail {

/// What the spectrum of one frame says beyond the tracked pitch.
struct SecondPitch {
    float cents = kNoPitch;       ///< Second simultaneously sounding pitch, NaN when monophonic.
    float unexplained = 0.0f;     ///< Share of peak power not on the harmonics of the tracked f0.
    float share = 0.0f;           ///< Share of peak power carried by the second note's own partials.
    float secondDb = -200.0f;     ///< Power of the second note's own partials (dB, uncalibrated).
    /// When the tracked f0 was the common subharmonic of two notes: the notes are upper * f0 and
    /// lower * f0 (0 otherwise).
    int upper = 0, lower = 0;
    /// Pitch found for a frame the tracker left unvoiced (two notes, no common period in range).
    float mainHz = 0.0f;
};

/// Finds double stops: a second note whose partials are not harmonics of the tracked f0 (the
/// tracker followed one of the two notes), or a tracked f0 that is the common subharmonic of two
/// notes a fifth or fourth apart (only every 2nd and 3rd, or 3rd and 4th, harmonic present).
/// Reverb tails of earlier notes and bow noise stay well below the thresholds used here.
class PolyphonyDetector {
public:
    PolyphonyDetector(double sampleRate, double minHz, double maxHz);

    /// `f0Hz` should be the tracked pitch averaged over the analysis window around `center`.
    SecondPitch analyse(const float* x, std::int64_t n, std::int64_t center, double f0Hz);

    /// For a loud frame without a tracked pitch: two notes whose partials explain the spectrum.
    SecondPitch analyseUnpitched(const float* x, std::int64_t n, std::int64_t center);

    /// Length of the analysis window in samples.
    int window() const { return window_; }

private:
    struct Peak {
        double hz, power;
    };
    void spectrum(const float* x, std::int64_t n, std::int64_t center);
    void findPeaks();
    /// Power of the peaks that are harmonics of `f` (optionally only those not yet `taken`).
    double harmonicPower(double f, const std::vector<char>* taken, std::vector<char>* mark) const;
    bool isHarmonic(double hz, double f) const;

    double sampleRate_, minHz_, maxHz_;
    int window_, fftSize_;
    std::vector<double> hann_, re_, im_, db_;
    std::vector<Peak> peaks_;
};

/// Per-frame second pitch for a whole analysis (NaN where monophonic or unvoiced). Frames whose
/// tracked f0 turned out to be the common subharmonic of a double stop get the upper note as f0.
/// `secondLevelDb` receives the second note's level relative to the frame level (for
/// rejectRingingStrings).
void detectDoubleStops(const float* x, std::int64_t n, double sampleRate, int hopSize, double minHz, double maxHz,
                       const std::vector<float>& levelDb, std::vector<float>& f0, std::vector<float>& secondCents,
                       std::vector<float>& secondLevelDb);

/// A string left ringing after its note (common in implied polyphony) also sounds a second pitch,
/// but it was not played together with the note, and it fades. Notes whose second pitch falls
/// away quickly, or is a recent note that fades, are treated as single notes again: their
/// frames' second pitch is cleared and the note statistics recomputed. A played double stop keeps
/// both notes going with the bow.
void rejectRingingStrings(Analysis& analysis, const std::vector<float>& secondLevelDb, const AnalysisSettings& settings);

/// In a legato change the old note can still sound while the new one starts; for a moment the
/// spectrum holds both (often tracked as their common subharmonic). A short "double stop" made of
/// exactly the previous and the next note is that overlap, not a note: it is split between them.
void absorbTransitionOverlaps(Analysis& analysis, const AnalysisSettings& settings);

/// Precise second-pitch track inside double-stop notes (for moving the two notes independently):
/// per frame, the pitch near the expected second note whose harmonics (those clear of the main
/// note's) carry the most energy, over a short window, so the second note's own vibrato is
/// followed. Frames where the second note is too weak keep NaN.
void refineSecondPitches(const float* x, std::int64_t n, Analysis& analysis, const AnalysisSettings& settings);

}  // namespace pitchcore::detail
