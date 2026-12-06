// practicecore: audio features for score alignment.
#pragma once

#include <vector>

#include "pitchcore/Types.h"

namespace practicecore {

using pitchcore::SampleIndex;

struct FeatureSettings {
    double hopSeconds = 0.01;    ///< Alignment frame hop.
    double windowSeconds = 0.085;///< STFT window for pitch salience (resolves semitones at G3).
    int minMidi = 52;            ///< Lowest salience pitch (E3, below the violin's G3).
    int maxMidi = 103;           ///< Highest salience pitch (G7).
    int harmonics = 8;
    double maxPartialHz = 8000.0;
    double silenceBelowLoudDb = 42.0;  ///< Frames this far under the loud level are silence.
    double fadeDb = 12.0;              ///< Gate fades in over this range above the silence level.
};

/// Frame-level features at FeatureSettings::hopSeconds. Frame k is centred on sample k * hop.
struct Features {
    double sampleRate = 48000.0;
    int hop = 480;
    int numFrames = 0;
    int minMidi = 52;
    int numPitches = 0;
    std::vector<float> salience;  ///< numFrames x numPitches, per-frame max-normalised (0..1).
    std::vector<float> loudnessDb;///< Frame level relative to the loud (95th percentile) level.
    std::vector<float> gate;      ///< 0 = silence .. 1 = clearly sounding.
    std::vector<float> onset;     ///< 0..1 onset strength (spectral flux, pitch change, bow-change dips).
    std::vector<float> f0Cents;   ///< From the pitch track, NaN where unvoiced.
    std::vector<float> voiced;    ///< Voicing probability 0..1 from the pitch track.
    std::vector<float> secondCents;///< Second pitch where the pitch track hears a double stop, else NaN.

    const float* salienceAt(int frame) const { return salience.data() + static_cast<size_t>(frame) * numPitches; }
    SampleIndex frameSample(int frame) const { return static_cast<SampleIndex>(frame) * hop; }
    double frameTime(int frame) const { return static_cast<double>(frame) * hop / sampleRate; }
    int frameAt(SampleIndex sample) const { return static_cast<int>((sample + hop / 2) / hop); }
};

/// Compute features from a mono signal and its pitchcore analysis (whose frames supply f0/voicing).
Features computeFeatures(const float* mono, SampleIndex numSamples, double sampleRate, const pitchcore::Analysis& pitch,
                         const FeatureSettings& settings = {}, const pitchcore::ProgressCallback& progress = {});

}  // namespace practicecore
