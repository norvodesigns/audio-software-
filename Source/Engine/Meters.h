#pragma once

#include <array>
#include <atomic>
#include <cmath>
#include <vector>

#include <juce_audio_basics/juce_audio_basics.h>

namespace fermata
{

/**
    Peak and RMS level of one channel, written by the audio thread and read by the UI.

    Reading never resets anything, so any number of meters can display the same channel.
    The peak decays at a fixed rate (like a hardware meter); the clip flag latches until
    resetClip() is called.
*/
class ChannelMeter
{
public:
    /** Audio thread. blockSeconds = numSamples / sampleRate. */
    void process (const float* samples, int numSamples, double sampleRate) noexcept;

    /** Audio thread: call instead of process() when the channel is silent this block. */
    void processSilence (int numSamples, double sampleRate) noexcept;

    float getPeak() const noexcept      { return peak.load (std::memory_order_relaxed); }   ///< linear, decaying
    float getRms() const noexcept       { return rms.load (std::memory_order_relaxed); }    ///< linear, ~300 ms window
    float getPeakHold() const noexcept  { return peakHold.load (std::memory_order_relaxed); } ///< linear, held 2 s
    bool hasClipped() const noexcept    { return clipped.load (std::memory_order_relaxed); }
    void resetClip() noexcept           { clipped.store (false); }

    static constexpr float clipThreshold = 0.9999f;      ///< ~ -0.001 dBFS
    static constexpr float peakFalloffDbPerSecond = 20.0f;
    static constexpr double rmsTimeConstantSeconds = 0.3;
    static constexpr double peakHoldSeconds = 2.0;

private:
    void update (float blockPeak, double blockMeanSquare, int numSamples, double sampleRate) noexcept;

    std::atomic<float> peak { 0.0f }, rms { 0.0f }, peakHold { 0.0f };
    std::atomic<bool> clipped { false };

    // Audio thread only
    double meanSquare = 0.0;
    float currentPeak = 0.0f, currentHold = 0.0f;
    double holdTimer = 0.0;
};

//==============================================================================
/** Loudness readings to ITU-R BS.1770-4 / EBU R128. Values in LUFS; -inf when there is no signal yet. */
struct LoudnessReadings
{
    float momentary = -INFINITY;      ///< 400 ms window
    float shortTerm = -INFINITY;      ///< 3 s window
    float integrated = -INFINITY;     ///< gated, since last reset
    float loudnessRange = 0.0f;       ///< LRA in LU (EBU Tech 3342), since last reset
    float truePeakDb = -INFINITY;     ///< dBTP, max since last reset (4x oversampled)
    float correlation = 0.0f;         ///< -1 .. +1, ~300 ms window (stereo only)
};

/**
    BS.1770-4 loudness meter for a mono or stereo signal.

    Integrated loudness and loudness range use fixed-size histograms, so memory use is constant
    however long the programme runs. process() is real-time safe after prepare().
    The same class measures offline (export normalisation, tests): just call process() on a
    background thread instead.
*/
class LoudnessMeter
{
public:
    void prepare (double sampleRate, int numChannels);
    void reset();

    /** Audio thread (or offline). */
    void process (const float* const* channels, int numChannels, int numSamples) noexcept;

    /** Thread-safe snapshot of the latest values. */
    LoudnessReadings getReadings() const noexcept;

    /** Request a reset from another thread; it happens at the start of the next process() call. */
    void requestReset() noexcept { resetRequested.store (true); }

private:
    struct Biquad
    {
        double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        double z1 = 0, z2 = 0;
        double process (double x) noexcept
        {
            const double y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
        void clear() noexcept { z1 = z2 = 0; }
    };

    void finishSubBlock() noexcept;
    float truePeakOf (int channel, float sample) noexcept;
    static float energyToLufs (double energy) noexcept;

    double sampleRate = 48000.0;
    int channels = 2;
    std::array<Biquad, 2> preFilter, rlbFilter;

    // 100 ms sub-blocks
    int subBlockLength = 4800;
    int subBlockPos = 0;
    double subBlockEnergy = 0.0;                      // sum over channels of weighted squares
    std::array<double, 30> recentSubBlocks {};        // last 3 s of sub-block mean energies
    int recentCount = 0, recentWrite = 0;

    // Gating histograms: 0.01 LU bins from -70 to +10 LUFS
    static constexpr int histogramBins = 8000;
    static constexpr float histogramMin = -70.0f;
    static constexpr float histogramStep = 0.01f;
    std::vector<juce::uint32> momentaryHistogram, shortTermHistogram;
    std::vector<double> binEnergies; // energy at the centre of each histogram bin
    double momentaryEnergySum = 0.0; juce::uint64 momentaryCount = 0; // blocks above absolute gate

    // True peak: 4x polyphase interpolation, 12 taps per phase
    static constexpr int tpPhases = 4, tpTaps = 12;
    std::array<std::array<float, tpTaps>, tpPhases> tpCoefficients {};
    std::array<std::array<float, tpTaps>, 2> tpHistory {};
    int tpWrite = 0;
    float maxTruePeak = 0.0f;

    // Correlation (exponential averages)
    double corrLR = 0, corrLL = 0, corrRR = 0, corrCoeff = 0.001;

    std::atomic<float> momentaryOut { -INFINITY }, shortTermOut { -INFINITY }, integratedOut { -INFINITY },
                       lraOut { 0.0f }, truePeakOut { -INFINITY }, correlationOut { 0.0f };
    std::atomic<bool> resetRequested { false };
};

} // namespace fermata
