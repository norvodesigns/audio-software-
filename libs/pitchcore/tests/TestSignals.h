// Synthetic, violin-like test material with exact ground truth.
#pragma once

#include <cmath>
#include <vector>

#include "pitchcore/pitchcore.h"

namespace pitchcore::test {

struct SynthNote {
    double start = 0.0;          ///< seconds
    double duration = 0.5;       ///< seconds
    double cents = 6900.0;       ///< centre pitch (absolute cents, 6900 = 440 Hz)
    double vibratoRate = 0.0;    ///< Hz
    double vibratoDepth = 0.0;   ///< cents, half of peak-to-peak
    double vibratoDelay = 0.12;  ///< seconds before vibrato reaches full depth
    double driftCents = 0.0;     ///< linear drift over the note
    double glideIn = 0.0;        ///< seconds of portamento from the previous note's pitch
    double amplitude = 0.5;
    double attack = 0.015;
    double release = 0.03;
};

struct ViolinSynthOptions {
    double sampleRate = 48000.0;
    bool body = true;              ///< violin body resonances (fixed formants)
    double bowNoise = 0.02;        ///< relative level of filtered bow noise
    double reverbMix = 0.0;        ///< 0 = dry, 0.3 = noticeably reverberant hall
    double reverbSeconds = 1.6;    ///< RT60
    double noiseFloorDb = -96.0;   ///< dBFS white noise (interface/preamp hiss)
    int channels = 1;
    int stereoDelaySamples = 0;    ///< inter-microphone delay of the direct sound
    unsigned seed = 1;
    bool jitter = true;            ///< natural irregularity of vibrato rate and depth
};

struct SynthResult {
    double sampleRate = 48000.0;
    std::vector<std::vector<float>> channels;
    std::vector<double> truthCents;  ///< per sample pitch of the dry source, NaN when silent
    std::vector<const float*> ptrs() const {
        std::vector<const float*> p;
        for (const auto& c : channels) p.push_back(c.data());
        return p;
    }
    SampleIndex numSamples() const { return static_cast<SampleIndex>(channels.empty() ? 0 : channels[0].size()); }
};

SynthResult synthViolin(const std::vector<SynthNote>& notes, double totalSeconds, const ViolinSynthOptions& opt = {});

/// Plain sine (mono).
std::vector<float> sine(double hz, double seconds, double sampleRate, double amp = 0.5);

/// Notes played legato one after another (each starting where the previous one ends).
std::vector<SynthNote> legatoLine(const std::vector<double>& cents, double noteSeconds, double vibratoRate,
                                  double vibratoDepth, double glide = 0.03, double startAt = 0.1);

/// Ground-truth pitch at an analysis frame (NaN if silent).
double truthAtFrame(const SynthResult& s, const Analysis& a, std::size_t frame);

/// Measure the pitch track of `audio` with pitchcore itself: returns frame cents (NaN when unvoiced).
std::vector<double> trackCents(const Analysis& a);

/// Simple statistics helpers.
double median(std::vector<double> v);
double percentile(std::vector<double> v, double p);
double rms(const float* x, std::size_t n);

/// Long-term spectral envelope (dB, cepstrally smoothed) of x, sampled at `bins` points up to maxHz.
std::vector<double> spectralEnvelopeDb(const std::vector<float>& x, double sampleRate, double maxHz, int bins,
                                       int lifter = 40);

}  // namespace pitchcore::test
