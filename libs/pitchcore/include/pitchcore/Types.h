// pitchcore: monophonic pitch analysis and correction for classical string recording.
// Core data types shared by analysis, correction and rendering.
#pragma once

#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <string>
#include <vector>

namespace pitchcore {

using SampleIndex = std::int64_t;

/// Progress callback: receives a fraction in [0, 1]. Return false to cancel the operation.
using ProgressCallback = std::function<bool(double fraction)>;

/// Thrown when a ProgressCallback asks to cancel.
struct Cancelled {};

/// Pitch is expressed in absolute cents: 100 per equal-tempered semitone, 6900 == A4 == 440 Hz.
/// This is MIDI note number * 100, independent of the reference pitch chosen for correction.
inline double hzToCents(double hz) { return 6900.0 + 1200.0 * std::log2(hz / 440.0); }
inline double centsToHz(double cents) { return 440.0 * std::exp2((cents - 6900.0) / 1200.0); }

inline constexpr float kNoPitch = std::numeric_limits<float>::quiet_NaN();

/// One analysis frame. Frame i is centred on sample i * hopSize.
struct PitchFrame {
    float f0Hz = 0.0f;          ///< Decoded fundamental frequency, 0 when unvoiced.
    float voicedProb = 0.0f;    ///< Probability that the frame is pitched (0..1).
    float rmsDb = -120.0f;      ///< Frame level in dBFS (mono mix).
    float aperiodicity = 1.0f;  ///< Normalised YIN dip depth at the chosen period (0 = perfectly periodic).

    bool voiced() const { return f0Hz > 0.0f; }
};

/// A detected note. Sample ranges are half-open: [start, end).
struct Note {
    SampleIndex start = 0;
    SampleIndex end = 0;
    double centerCents = 0.0;       ///< Perceived (time-averaged, vibrato-free) pitch.
    double vibratoRateHz = 0.0;     ///< 0 when the note has no measurable vibrato.
    double vibratoDepthCents = 0.0; ///< Half of the peak-to-peak excursion.
    double driftCents = 0.0;        ///< Change of the vibrato-free pitch from note start to end.
    float confidence = 0.0f;        ///< Mean voicing probability over the note.
    bool correctable = true;        ///< False where the signal is not reliably monophonic (e.g. double stops).
    /// Second pitch of a double stop (cents, vibrato-free median), NaN for a single note. The note's
    /// own centre is the pitch the tracker followed (usually the upper note).
    double secondCents = std::numeric_limits<double>::quiet_NaN();

    bool isDoubleStop() const { return secondCents == secondCents; }

    SampleIndex length() const { return end - start; }
};

/// Result of analysing one source (a take or an imported file).
struct Analysis {
    static constexpr int kFormatVersion = 2;  ///< 2 added secondCents (double stops).

    double sampleRate = 48000.0;
    SampleIndex numSamples = 0;
    int hopSize = 240;
    std::vector<PitchFrame> frames;
    /// Vibrato-free pitch per frame in cents (NaN where unvoiced). Used to separate
    /// note centre, drift and vibrato when correcting.
    std::vector<float> centerCents;
    /// Second simultaneously sounding pitch per frame in cents (NaN where monophonic or unvoiced).
    /// Empty for analyses written before double-stop detection.
    std::vector<float> secondCents;
    std::vector<Note> notes;

    SampleIndex frameCenter(std::size_t frame) const { return static_cast<SampleIndex>(frame) * hopSize; }
    double frameTime(std::size_t frame) const { return static_cast<double>(frameCenter(frame)) / sampleRate; }
    /// Pitch of a frame in cents, NaN when unvoiced.
    float frameCents(std::size_t frame) const {
        const float f = frames[frame].f0Hz;
        return f > 0.0f ? static_cast<float>(hzToCents(f)) : kNoPitch;
    }
};

}  // namespace pitchcore
