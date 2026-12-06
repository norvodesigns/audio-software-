#pragma once

#include <atomic>
#include <cmath>

#include <juce_audio_formats/juce_audio_formats.h>

#include "RenderGraph.h"
#include "Session.h"

namespace fermata
{

/** Settings for rendering the mix to a file. */
struct ExportSettings
{
    enum class Format { wav, aiff, flac };

    juce::File file;
    Format format = Format::wav;
    int bitDepth = 24;              ///< 16, 24, or 32 (32 = float, WAV only)
    double sampleRate = 0;          ///< 0 = session rate
    SampleTime start = 0;
    SampleTime end = -1;            ///< -1 = end of the last clip
    bool dither = true;             ///< TPDF dither when reducing to 16 or 24 bits
    float normalizeToTruePeakDb = NAN; ///< e.g. -1.0 to normalise; NaN = no normalisation
};

/** Measurements of an exported file. */
struct ExportReport
{
    SampleTime framesWritten = 0;
    float appliedGainDb = 0.0f;
    LoudnessReadings loudness; ///< of the written audio (before dither)
};

/**
    Renders a RenderGraph to an audio file through the same Mixer as playback, then applies
    optional peak normalisation, sample-rate conversion (r8brain, linear phase) and TPDF dither.
    Runs on any background thread.
*/
juce::Result exportMix (const RenderGraph& graph, const ExportSettings& settings, ExportReport* report = nullptr,
                        std::atomic<float>* progress = nullptr, const std::atomic<bool>* cancel = nullptr);

/**
    Converts any readable audio file into a session source: a WAV at the session's sample rate
    inside `audioFolder`. WAV/AIFF files already at the right rate are copied unchanged;
    everything else is decoded (and resampled if needed) to 32-bit float WAV.
    On success `result` has its file (absolute path), channels, length and rate filled in.
*/
juce::Result importAudioFile (const juce::File& input, const juce::File& audioFolder, double sessionRate,
                              juce::AudioFormatManager& formats, SourceData& result,
                              std::atomic<float>* progress = nullptr, const std::atomic<bool>* cancel = nullptr);

//==============================================================================
/** Quantises to `bits` with optional TPDF dither. Output values are exact multiples of 2^-(bits-1). */
class Quantiser
{
public:
    explicit Quantiser (int bits, bool dither, juce::uint32 seed = 0x9e3779b9u)
        : scale (std::ldexp (1.0, bits - 1)), useDither (dither), state (seed == 0 ? 1u : seed) {}

    float process (float x) noexcept
    {
        double v = static_cast<double> (x) * scale;
        if (useDither)
            v += nextUniform() + nextUniform(); // triangular, +/- 1 LSB
        v = std::nearbyint (v);
        v = juce::jlimit (-scale, scale - 1.0, v);
        return static_cast<float> (v / scale);
    }

private:
    double nextUniform() noexcept // -0.5 .. 0.5
    {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return static_cast<double> (state) / 4294967296.0 - 0.5;
    }

    double scale;
    bool useDither;
    juce::uint32 state;
};

} // namespace fermata
