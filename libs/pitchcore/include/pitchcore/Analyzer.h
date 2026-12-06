#pragma once

#include "pitchcore/Types.h"

namespace pitchcore {

/// Settings for pitch tracking and note segmentation. Use the instrument presets as a starting point.
struct AnalysisSettings {
    // --- Pitch tracking (probabilistic YIN + HMM) ---
    double minFrequencyHz = 170.0;  ///< Lowest expected fundamental (violin open G is 196 Hz).
    double maxFrequencyHz = 3800.0; ///< Highest expected fundamental.
    double hopSeconds = 0.005;      ///< Frame hop. 5 ms resolves fast vibrato comfortably.
    double windowSeconds = 0.0213;  ///< YIN integration window.
    double highPassHz = 60.0;       ///< Rumble / handling-noise filter applied before analysis.
    /// Mean of the Beta prior over YIN thresholds (pYIN uses 0.1 for dry singing). Reverberant string
    /// recordings blend the previous note into the current one, so a more tolerant prior keeps legato
    /// passages voiced; noise is still rejected by the silence gate and the HMM.
    double voicingThresholdMean = 0.18;
    /// Frames quieter than this relative to the loud (95th percentile) level of the source are
    /// treated as silence; protects against tracking hum or noise floor between phrases.
    double silenceBelowLoudDb = 55.0;
    /// Refine each frame's pitch from its upper partials. Reduces the pull of the previous note's
    /// reverb tail on the measured pitch in live acoustics.
    bool harmonicRefinement = true;
    /// Move stretches tracked one or two octaves too low (odd harmonics missing) up to the played note.
    bool subOctaveCheck = true;
    /// Detect double stops (a second note's partials in the spectrum). Their notes carry the second
    /// pitch and are left uncorrected unless the user sets a target.
    bool detectDoubleStops = true;
    double absoluteSilenceDb = -75.0;

    // --- Note segmentation ---
    double minNoteSeconds = 0.045;        ///< Shorter voiced fragments are not reported as notes.
    double maxGapFillSeconds = 0.030;     ///< Unvoiced dropouts shorter than this are bridged.
    /// A new note starts when the vibrato-free pitch moves this far beyond half a semitone away from
    /// the current note's own centre (15 means 65 cents) and settles there. Independent of any
    /// reference pitch, so A=415 or A=430 recordings and out-of-tune notes segment equally well.
    double noteHysteresisCents = 15.0;
    double maxVibratoExtentCents = 115.0; ///< Peak-to-peak excursions wider than this are note changes (e.g. trills).
    double minVibratoRateHz = 3.5;
    double maxVibratoRateHz = 9.5;
    double rearticulationDipDb = 6.0;     ///< Level dip that splits two notes of the same pitch (bow change).
    float minCorrectableConfidence = 0.45f;

    static AnalysisSettings violin();
    static AnalysisSettings viola();
    static AnalysisSettings cello();
    static AnalysisSettings voice();
};

/// Analyse a recording. Multi-channel input is analysed on the mono sum. Buffers are
/// non-interleaved float32; `channels[c][i]` for c < numChannels, i < numSamples.
/// Throws Cancelled if `progress` returns false. Thread-safe (no shared state).
Analysis analyze(const float* const* channels, int numChannels, SampleIndex numSamples, double sampleRate,
                 const AnalysisSettings& settings = AnalysisSettings::violin(),
                 const ProgressCallback& progress = {});

/// Convenience overload for a mono buffer.
Analysis analyzeMono(const float* samples, SampleIndex numSamples, double sampleRate,
                     const AnalysisSettings& settings = AnalysisSettings::violin(),
                     const ProgressCallback& progress = {});

/// Re-run note segmentation on an existing pitch track (e.g. after the user changes segmentation
/// settings) without re-tracking pitch. Replaces analysis.notes and analysis.centerCents.
void resegment(Analysis& analysis, const AnalysisSettings& settings);

/// Split a note at `atSample` (for the pitch editor's split tool). Returns false if either part
/// would be empty. Note statistics are recomputed.
bool splitNote(Analysis& analysis, std::size_t noteIndex, SampleIndex atSample,
               const AnalysisSettings& settings = AnalysisSettings::violin());

/// Merge a note with the one that follows it (for the pitch editor's glue tool).
bool mergeWithNext(Analysis& analysis, std::size_t noteIndex,
                   const AnalysisSettings& settings = AnalysisSettings::violin());

}  // namespace pitchcore
